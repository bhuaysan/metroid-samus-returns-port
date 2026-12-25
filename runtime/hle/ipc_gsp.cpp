// The graphics service "gsp::Gpu": its shared memory, interrupt relay queue, VBlank pair, GX
// commands and their completion queue. Command headers and shared memory layout: 3dbrew "GSP
// Shared Memory" (https://www.3dbrew.org/wiki/GSP_Shared_Memory) and each command's saved page
// (see docs/reference/SOURCES.md). GX command 2, MemoryFill, fills its 32-bit buffers in guest
// memory; commands 3 and 4 are acknowledged without touching their buffers; command 0,
// RequestDMA, copies its bytes.
#include <string.h>
#include <sys/mman.h>

#include "../guest/guest.h"
#include "../guest/ranges.h"
#include "handles.h"
#include "ipc.h"
#include "state.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// AcquireRight was answered: this process holds the rendering rights.
bool g_right = false;

// RegisterInterruptRelayQueue: the event GSP signals when it writes an interrupt into the shared
// memory, and that shared memory block. GSP keeps one reference to each, as APT does to its
// events. gsp_raise_interrupt signals the event. The block gets its mapped address when the game
// maps it (svc_map_memory_block); g_shared->b is then that address.
KObject* g_interrupt_event = nullptr;
KObject* g_shared = nullptr;

// The shared memory block is 0x1000 bytes: its layout ends at the last of 4 clients' 0x200-byte
// command queues (0x800 + 4 * 0x200); each client also has a 0x40-byte interrupt queue and
// 0x80 bytes of framebuffer info (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, and "GSP Services",
// https://www.3dbrew.org/wiki/GSP_Services: "a maximum of 4 processes can use this service at
// once").
constexpr uint32_t kSharedSize = 0x1000;

// Client 0's GX command queue: at +0x800, a 0x20-byte header, then 15 entries of 8 words
// (3dbrew "GSP Shared Memory", GX Command Queue).
constexpr uint32_t kQueue = 0x800, kQueueEntries = 15;

// Client 0's framebuffer info: the top screen's 0x40 bytes at +0x200, the bottom's at +0x240,
// each a header (byte 0 the entry index, byte 1 the flags) and two entries (3dbrew "GSP Shared
// Memory", Framebuffer Info).
constexpr uint32_t kFbInfo = 0x200;

// Client 0's interrupt queue, at +0: byte 0 the index of the oldest unread entry, byte 1 the
// count, byte 3 flags (bit 0 skip PDC), the list of interrupt ids at +0xC, 0x34 entries
// (3dbrew "GSP Shared Memory", Interrupt Queue). A new id goes after the unread ones, then the
// relay event is signalled. PDC entries are capped at a count of 0x20; the other interrupts at
// 0x34.
constexpr uint32_t kInterruptList = 0xC, kInterruptEntries = 0x34, kInterruptPdcEntries = 0x20;
// 0=PSC0, 1=PSC1; 2=PDC0/VBlankTop, 3=PDC1/VBlankBottom; 4=PPF, 5=P3D, 6=DMA.
constexpr uint8_t kInterruptPsc0 = 0, kInterruptPsc1 = 1, kInterruptPdc0 = 2, kInterruptPdc1 = 3,
                  kInterruptPpf = 4, kInterruptP3D = 5, kInterruptDma = 6;

// This title's LINEAR memory region: 0x30000000-0x38000000, because its kernel release is
// 0x0234, at least 0x022c (docs/titles/msr.md sections 4 and 8; 3dbrew "Memory Management",
// https://www.3dbrew.org/wiki/Memory_Management).
constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;
constexpr uint32_t kVramEnd = kVram + kVramSize;

// The result RegisterInterruptRelayQueue answers. Measured: Azahar (unchanged, Old 3DS mode,
// GDB stub, tools/azahar-svctrace.py) answers this game's only registration (site 0x001e2f0c)
// with result word 0x2A07, not 0. The game (Ghidra, our image): 0x001c9a4c compares the result
// with 0x2a07 and stores the outcome in its GSP state; 0x0017b774 reads it back and only then
// writes the LCD and GPU init registers (WriteHWRegs, WriteHWRegsWithMask) and queues its first
// DisplayTransfer. With result 0 the game never queues a DisplayTransfer (our capture, 300
// frames on the host).
// ASSUMPTION: 0x2A07 is the answer to a process's first registration; it was measured only for
// this game's one registration, and a second one stops here by name; flips if a saved page
// gives 0x2A07 another condition.
constexpr uint32_t kRelayFirstResult = 0x2A07;

// WriteHWRegs and WriteHWRegsWithMask take a register offset relative to 0x1EB00000 (3dbrew
// "GSPGPU:WriteHWRegs", https://www.3dbrew.org/wiki/GSPGPU:WriteHWRegs, "GSPGPU:WriteHWRegs
// WithMask", https://www.3dbrew.org/wiki/GSPGPU:WriteHWRegsWithMask): "The GPU register offset
// must be <0x420000", the size "must be <=0x80 and word-aligned", the offset word-aligned.
// Accepted here are the registers the game writes (measured on the host with a logging stand-in,
// one write of 4 bytes each, before its first frame), by the blocks 3dbrew "GPU/External
// Registers" (https://www.3dbrew.org/wiki/GPU/External_Registers, "Map") names: the framebuffer
// setup of both screens ("PDC0" 0x1EF00400 and "PDC1" 0x1EF00500, 0x100 bytes each), the
// registers listed as written on GPU init (0x1EF00004, 0x1EF00050, 0x1EF00054, 0x1EF01000,
// 0x1EF01080, 0x1EF010C0, 0x1EF010D0), the control words of both Memory Fill units
// (0x1EF0001C, 0x1EF0002C: "bit0: start/busy, bit1: finished"), and 0x1EF00C18 in the Transfer
// Engine block. Every other register stops by name.
// ASSUMPTION: writing these registers changes nothing the port shows: the screens are taken from
// the framebuffer info in the shared memory ("After loading this entry data into GSP state, the
// GSP module then writes this framebuffer state to the LCD registers", 3dbrew "GSP Shared
// Memory"), the GPU init words configure hardware the port does not model, and GX MemoryFill
// runs to its end inside its command, so no fill is busy; flips if the game reads one back
// (ReadHWRegs) or a picture depends on one.
constexpr uint32_t kHwRegsBase = 0x1EB00000;
constexpr uint32_t kFillControl0 = 0x1EF0001C, kFillControl1 = 0x1EF0002C;
bool hw_register_known(uint32_t va) {
  if (va >= 0x1EF00400 && va < 0x1EF00600) return true;   // framebuffer setup, both screens
  switch (va) {
    case 0x1EF00004: case 0x1EF00050: case 0x1EF00054:
    case 0x1EF01000: case 0x1EF01080: case 0x1EF010C0: case 0x1EF010D0:
    case kFillControl0: case kFillControl1:
    case 0x1EF00C18:
      return true;
    default:
      return false;
  }
}

// One WriteHWRegs (mask nullptr) or WriteHWRegsWithMask request: checks the words, then each
// register the request names; nothing is stored (the ASSUMPTION above). A Memory Fill control
// word whose new bit 0 would be set starts a fill ("A memory fill is triggered by setting bit0
// in the control register", GPU/External Registers), which this command does not model: stop.
// The register's old bit 0 is clear, because MemoryFill ends inside its GX command; with a mask
// the new bit 0 is then data & mask.
void write_hw_regs(const char* name, const uint32_t* cmd, bool masked) {
  const uint32_t offset = cmd[1], size = cmd[2], data = cmd[4];
  const uint32_t mask = masked ? cmd[6] : 0;
  if (!g_right) hle_stop("%s without the rendering rights", name);
  if ((offset & 3) != 0 || offset >= 0x420000 || size == 0 || size > 0x80 || (size & 3) != 0 ||
      size > 0x420000 - offset || cmd[3] != ((size << 14) | 2) || !guest_range_ok(data, size) ||
      (masked && (cmd[5] != ((size << 14) | 0x402) || !guest_range_ok(mask, size))))
    hle_stop("%s offset 0x%x size 0x%x descriptors 0x%08x 0x%08x", name, unsigned(offset),
             unsigned(size), unsigned(cmd[3]), unsigned(masked ? cmd[5] : 0));
  for (uint32_t i = 0; i < size; i += 4) {
    const uint32_t va = kHwRegsBase + offset + i;
    uint32_t value, bits = 0xFFFFFFFFu;
    memcpy(&value, reinterpret_cast<const void*>(data + i), 4);
    if (masked) memcpy(&bits, reinterpret_cast<const void*>(mask + i), 4);
    if (!hw_register_known(va)) hle_stop("%s register 0x%08x", name, unsigned(va));
    if ((va == kFillControl0 || va == kFillControl1) && (value & bits & 1) != 0)
      hle_stop("%s register 0x%08x starts a memory fill", name, unsigned(va));
  }
}

// "GSP fills the interrupt list, then triggers the event set with RegisterInterruptRelayQueue"
// (3dbrew "GSP Shared Memory", Interrupt Queue). An index or count of 0x34 or more stops.
void gsp_raise_interrupt(uint8_t id) {
  uint8_t* list = reinterpret_cast<uint8_t*>(g_shared->b);
  if (list[0] >= kInterruptEntries || list[1] >= kInterruptEntries)
    hle_stop("GSP interrupt queue index %u count %u", unsigned(list[0]), unsigned(list[1]));
  list[kInterruptList + (list[0] + list[1]) % kInterruptEntries] = id;
  list[1] = uint8_t(list[1] + 1);
  threads_signal(g_interrupt_event);
}

// The completion interrupts of GX commands, in the order the commands finished. They are queued
// by gsp_vblank when no guest thread can run, before any VBlank; gsp_complete adds one and stops
// at 0x34, the interrupt list's maximum count (3dbrew "GSP Shared Memory", Interrupt Queue).
uint8_t g_done[kInterruptEntries];
uint32_t g_done_count = 0;
void gsp_complete(uint8_t id) {
  if (g_done_count == kInterruptEntries) hle_stop("GSP: 0x34 completion interrupts pending");
  g_done[g_done_count++] = id;
}

// A buffer of a transfer: "Addresses should be aligned to 8 bytes and should be in linear, QTM or
// VRAM memory" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, DisplayTransfer). A VRAM buffer must lie inside
// VRAM, 0x1F000000-0x1F600000 (3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout); nothing here reads or writes it for
// DisplayTransfer or TextureCopy. A linear buffer must lie in this title's LINEAR region
// 0x30000000-0x38000000 and be mapped guest memory (docs/titles/msr.md sections 4 and 8; 3dbrew
// "Memory Management", https://www.3dbrew.org/wiki/Memory_Management). QTM is not modelled:
// false.
bool gx_buffer_ok(uint32_t addr, uint64_t size) {
  if ((addr & 7) != 0) return false;
  if (addr >= kVram && addr < kVramEnd) return size <= kVramEnd - addr;
  return addr >= kLinearBase && addr < kLinearEnd && size <= kLinearEnd - addr &&
         guest_range_ok(addr, uint32_t(size));
}

// GX command 0, RequestDMA: word 1 the source, 2 the destination, 3 the size, 7 "flush source
// (0 = don't flush, 1 = flush)" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, RequestDMA). A DMA is a plain copy, so it is
// done here. "When the destination address is within VRAM, GSP places itself as the destination
// process: this makes it possible to transfer data in VRAM without needing it listed in the
// destination process exheader mappings." "The source buffer must be mapped as readable in the
// source process ... otherwise GSP calls svcBreak." A size of 0 and a flush other than 0 or 1 are
// on no page: they stop. A flush has nothing to flush (our GPU reads nothing from guest memory
// yet). Its end queues DMA, interrupt 6, through gsp_complete.
// ASSUMPTION: only a destination inside VRAM is answered; the page also allows both addresses in
// the process with rendering rights, but this port models only the VRAM destination; flips if the
// game sends a RequestDMA to memory outside VRAM.
void gx_request_dma(const uint32_t* entry) {
  // "Any process must have acquired rendering rights, otherwise the command does nothing."
  if (!g_right) hle_stop("RequestDMA without the rendering rights");
  const uint32_t src = entry[1], dst = entry[2], size = entry[3];
  if (size == 0 || entry[7] > 1 || dst < kVram || dst >= kVramEnd || size > kVramEnd - dst ||
      !guest_range_ok(src, size))
    hle_stop("RequestDMA 0x%08x to 0x%08x size 0x%x flush %u", unsigned(src), unsigned(dst),
             unsigned(size), unsigned(entry[7]));
  // Only the thread that holds the guest lock runs, so no game code sees VRAM writable.
  void* vram = reinterpret_cast<void*>(kVram);
  if (mprotect(vram, kVramSize, PROT_READ | PROT_WRITE) != 0) hle_stop("RequestDMA: mprotect");
  memmove(reinterpret_cast<void*>(dst), reinterpret_cast<const void*>(src), size);
  if (mprotect(vram, kVramSize, PROT_READ) != 0) hle_stop("RequestDMA: mprotect");
  capture_memory(dst, size);   // VRAM's new bytes: the copy, read where it landed
  gsp_complete(kInterruptDma);
}

// GX command 2, MemoryFill: "word 1 Buffer 0 start address, 2 Buffer 0 value, 3 Buffer 0 end
// address, 4 Buffer 1 start address, 5 Buffer 1 value, 6 Buffer 1 end address, 7 Control0 |
// (Control1 << 16)" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, MemoryFill). "Addresses should be aligned to 8
// bytes and must be in linear, QTM or VRAM memory ... The start address for a buffer must be
// below its end address ... If the start address for a buffer is 0, that buffer is skipped;
// otherwise, its relative PSC unit is used for the fill operation." "When issuing a Memory Fill
// command with both buffers set GSP will only dispatch PSC0." The control register has "bit0:
// start/busy, bit1: finished, bit8-9: fill-width (0=16bit, 1=3=24bit, 2=32bit)"; a fill "is
// triggered by setting bit0 in the control register ... Upon completion ... fires interrupt
// PSC0" (3dbrew "GPU/External Registers",
// https://www.3dbrew.org/wiki/GPU/External_Registers, Memory Fill), with PSC0/PSC1 as IRQ
// 28h/29h (gbatek GPU_MEMFILL_CNT and IRQ table, https://problemkaputt.de/gbatek.htm). The
// 32-bit value is written little-endian over [start, end), and VRAM is made writable only around
// the writes, as RequestDMA does.
// ASSUMPTION: MemoryFill requires the rendering rights; the MemoryFill section of "GSP Shared
// Memory" does not say so, while the other GX commands and the PSC interrupt rule ("other
// interrupts are only sent to the process with rendering rights") point that way; flips if a
// saved page or the game shows MemoryFill without AcquireRight.
// ASSUMPTION: linear buffers are accepted as "GSP Shared Memory" says; "GPU/External Registers"
// says addresses must be part of VRAM; the game uses only VRAM; flips if a saved page or the
// game shows linear rejected.
// ASSUMPTION: the start bit in the GSP command's control must be set; "GPU/External Registers"
// says the hardware fill is triggered by bit 0; the other widths are not modelled because the
// pages name them but give no byte packing for 24-bit; flips if a saved page or the game gives
// them.
// ASSUMPTION: 32-bit fill writes the value word little-endian to consecutive addresses (the
// page calls it memset-like); flips if a saved page or a test shows another byte order.
// ASSUMPTION: no active buffer queues no PSC interrupt; the page says a skipped buffer is not
// used and names no interrupt for that case; flips if a saved page shows otherwise.
void gx_memory_fill(const uint32_t* entry) {
  if (!g_right) hle_stop("MemoryFill without the rendering rights");
  struct Buffer { uint32_t start, value, end, control; };
  const Buffer buf[2] = {
    {entry[1], entry[2], entry[3], entry[7] & 0xFFFFu},
    {entry[4], entry[5], entry[6], entry[7] >> 16},
  };
  bool active[2] = {buf[0].start != 0, buf[1].start != 0};
  for (uint32_t i = 0; i < 2; ++i) {
    if (!active[i]) continue;
    const Buffer& b = buf[i];
    if (((b.start | b.end) & 7) != 0 || b.start >= b.end ||
        !gx_buffer_ok(b.start, uint64_t(b.end - b.start)) ||
        (b.control & ~0x0301u) != 0 || (b.control & 0x301u) != 0x201u)
      hle_stop("MemoryFill buffer %u 0x%08x to 0x%08x value 0x%08x control 0x%08x",
               unsigned(i), unsigned(b.start), unsigned(b.end), unsigned(b.value),
               unsigned(b.control));
  }
  bool any_vram = false;
  for (uint32_t i = 0; i < 2; ++i)
    any_vram |= active[i] && buf[i].start >= kVram && buf[i].start < kVramEnd;
  void* vram = reinterpret_cast<void*>(kVram);
  if (any_vram && mprotect(vram, kVramSize, PROT_READ | PROT_WRITE) != 0)
    hle_stop("MemoryFill: mprotect");
  for (uint32_t i = 0; i < 2; ++i) {
    if (!active[i]) continue;
    const Buffer& b = buf[i];
    uint8_t* p = reinterpret_cast<uint8_t*>(b.start);
    const uint32_t len = b.end - b.start;
    for (uint32_t j = 0; j < len; j += 4) {
      p[j] = uint8_t(b.value);
      p[j + 1] = uint8_t(b.value >> 8);
      p[j + 2] = uint8_t(b.value >> 16);
      p[j + 3] = uint8_t(b.value >> 24);
    }
  }
  if (any_vram && mprotect(vram, kVramSize, PROT_READ) != 0)
    hle_stop("MemoryFill: mprotect");
  // Both records describe memory after both writes. A second buffer overlapping
  // the first can leave the first with more than one word.
  const bool overlap = active[0] && active[1] && buf[0].start < buf[1].end && buf[1].start < buf[0].end;
  for (uint32_t i = 0; i < 2; ++i) {
    if (!active[i]) continue;
    const Buffer& b = buf[i];
    if (overlap && i == 0)
      capture_memory(b.start, b.end - b.start);
    else
      capture_fill(b.start, b.end - b.start, b.value);
  }
  if (active[0])
    gsp_complete(kInterruptPsc0);
  else if (active[1])
    gsp_complete(kInterruptPsc1);
}

// GX command 3, DisplayTransfer: word 1 the source, 2 the destination, 3 the source and 4 the
// output dimensions (width in bits 0-15, height in 16-31), 5 the flags (3dbrew "GSP Shared
// Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, DisplayTransfer; 3dbrew "GPU/External
// Registers", https://www.3dbrew.org/wiki/GPU/External_Registers, Transfer Engine). The transfer
// is acknowledged and not done: neither buffer is read or written, it counts as finished at once
// and queues PPF (4) through gsp_complete. Accepted: the documented tiled->linear transfers
// that "Has interrupt", and the tiled->tiled RGBA8 to RGBA8 transfer with the 2x2 downscale
// ("Tiled to tiled"); every other mode or pair of formats stops.
void gx_display_transfer(const uint32_t* entry) {
  // PPF is not PDC: "other interrupts are only sent to the process with rendering rights"
  // (GSP Shared Memory, Interrupt Queue).
  if (!g_right) hle_stop("DisplayTransfer without the rendering rights");
  const uint32_t src = entry[1], dst = entry[2], flags = entry[5];
  const uint32_t in_w = entry[3] & 0xFFFF, in_h = entry[3] >> 16;
  const uint32_t out_w = entry[4] & 0xFFFF, out_h = entry[4] >> 16;
  const uint32_t in_fmt = flags >> 8 & 7, out_fmt = flags >> 12 & 7;
  if ((flags & 0x20) != 0) {   // tiled->tiled
    // "Tiled to tiled" (GPU/External Registers): "Officially this is always used with 2x2
    // downscale", "Output dimensions should not be bigger than input ones", "Width dimensions
    // must be >= 64", "Height dimensions must be >= 32", "Width dimensions are required to be
    // aligned to 64 bytes when doing RGB8/RGBA8 transfers" (read as pixels, as the ASSUMPTION in
    // the tiled->linear branch below says). Accepted: RGBA8 to RGBA8 with the 2x2 downscale,
    // flags exactly 0x02000020, input and output dimensions the same; the width a multiple of
    // 64 pixels and >= 64, the height a multiple of 16 pixels and >= 32 so that the halved
    // output is whole 8x8 tiles, neither above 2048. Every other tiled->tiled form stops.
    // The output is the (w/2) x (h/2) image: gbatek "3DS GPU", GPU_MEMCOPY_DISPLAY_SIZE, "Input
    // size before downscale (the output size is the same, unless downscale was used)", and
    // GPU_MEMCOPY_FLAGS bits 24-25, "Output Downscale (0=No, 1=Height/2, 2=WidthAndHeight/2,
    // 3=Invalid)". So the RGBA8 destination span is (w/2) * (h/2) * 4 bytes.
    if (flags != 0x02000020u || in_w != out_w || in_h != out_h || in_w < 64 ||
        in_w % 64 != 0 || in_h < 32 || in_h % 16 != 0 || in_w > 2048 || in_h > 2048)
      hle_stop("DisplayTransfer %ux%u to %ux%u flags 0x%08x", unsigned(in_w), unsigned(in_h),
               unsigned(out_w), unsigned(out_h), unsigned(flags));
    if (!gx_buffer_ok(src, uint64_t(in_w) * in_h * 4) ||
        !gx_buffer_ok(dst, uint64_t(in_w / 2) * (in_h / 2) * 4))
      hle_stop("DisplayTransfer 0x%08x to 0x%08x", unsigned(src), unsigned(dst));
  } else {
    // Transfer flags: bit 0 flip, bit 2 crop, bits 8-10 and 12-14 the formats, bits 24-25 the
    // downscale (1 2x1, 2 2x2, "3 = invalid"); every other bit is another mode (linear->tiled,
    // TextureCopy, 32x32 blocks) or "Not writable" (GPU/External Registers, Transfer flags).
    // Formats 0-4: RGBA8, RGB8, RGB565, RGB5A1, RGBA4 (Framebuffer color formats). "Has
    // interrupt": RGBA8 to any, RGB8 to RGB8, a 16-bit format to a 16-bit one.
    const bool pair = in_fmt == 0 || (in_fmt == 1 && out_fmt == 1) || (in_fmt >= 2 && out_fmt >= 2);
    // Tiled to linear: "Output dimensions must not be bigger than input ones", "Width
    // dimensions must be >= 64", "Height dimensions must be >= 16"; bit 2 "is required when the
    // output width is less than the input width". With a downscale "input and output dimensions
    // should be the same ... and width/2 must also follow alignment constraints" (GPU/External
    // Registers, Tiled to linear).
    // ASSUMPTION: width alignment is checked in pixels, the stricter reading; the page says
    // "aligned to 16 bytes when doing RGB8 transfers" and "aligned to 8 bytes" otherwise for
    // tiled->linear, and "aligned to 64 bytes when doing RGB8/RGBA8 transfers" for tiled->tiled;
    // flips if the game sends a tiled->linear RGB8 width that is a multiple of 8 pixels but not
    // 16, or a tiled->tiled RGBA8 width that is a multiple of 16 pixels but not 64.
    const uint32_t align = in_fmt == 1 || out_fmt == 1 ? 16 : 8;
    const uint32_t scale = flags >> 24 & 3;
    if (scale == 3 || (scale != 0 && (in_w != out_w || in_h != out_h || in_w / 2 % align != 0)) ||
        (flags & ~0x03007705u) != 0 || in_fmt > 4 || out_fmt > 4 || !pair || out_w > in_w ||
        out_h > in_h || out_w < 64 || out_h < 16 || in_w % align != 0 || out_w % align != 0 ||
        (out_w < in_w && (flags & 4) == 0))
      hle_stop("DisplayTransfer %ux%u to %ux%u flags 0x%08x", unsigned(in_w), unsigned(in_h),
               unsigned(out_w), unsigned(out_h), unsigned(flags));
    static constexpr uint64_t kBytes[5] = {4, 3, 2, 2, 2};   // per pixel, by format
    if (!gx_buffer_ok(src, uint64_t(in_w) * in_h * kBytes[in_fmt]) ||
        !gx_buffer_ok(dst, uint64_t(out_w) * out_h * kBytes[out_fmt]))
      hle_stop("DisplayTransfer 0x%08x to 0x%08x", unsigned(src), unsigned(dst));
  }
  // GSP loads the framebuffer info "once the GPU finishes processing GX commands 3 or 4"
  // (GSP Shared Memory, Framebuffer Info): what it would load now.
  capture_framebuffer_info();
  gsp_complete(kInterruptPpf);
}

// The bytes one side of a TextureCopy spans: `size` bytes in lines of `width` bytes, `gap` bytes
// skipped after each line; "Gaps do not count towards the total size of the transfer" (3dbrew
// "GPU/External Registers", https://www.3dbrew.org/wiki/GPU/External_Registers, TextureCopy), so
// no gap follows the last line.
uint64_t gx_copy_span(uint32_t size, uint32_t width, uint32_t gap) {
  if (gap == 0) return size;
  const uint64_t lines = size / width, rest = size % width, line = uint64_t(width) + gap;
  return rest != 0 ? lines * line + rest : lines * line - gap;
}

// GX command 4, TextureCopy: word 1 the source, 2 the destination, 3 the size, 4 "Line width |
// (gap << 16)", 5 "Same as above, for the destination", 6 the flags (3dbrew "GSP Shared
// Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, TextureCopy). It "sets the Texture
// Copy registers": the size "in bytes" (bits 0-3 unused: gbatek GPU_MEMCOPY_TEX_SIZE,
// https://problemkaputt.de/gbatek.htm), the line widths and gaps "in 16 byte units" (3dbrew
// "GPU/External Registers", Transfer Engine). As DisplayTransfer, the copy is acknowledged here
// and not done: neither buffer is read or written. Its end queues PPF, the transfer engine's
// interrupt ("Ready IRQ ... PPF", gbatek GPU_MEMCOPY_CNT; id 4 in GSP Shared Memory, Interrupt
// Queue), through gsp_complete.
// Flags: bit 3 "TextureCopy mode"; "All bits of the control register are ignored, except ...
// bit 2, which must be set when gaps are used" (GPU/External Registers); "GSP doesn't enforce
// bit3" (GSP Shared Memory, TextureCopy), and without it the engine runs a DisplayTransfer.
// Accepted: bit 3 set and no other bit but 2; with bit 2 clear both gaps 0 (a contiguous copy),
// with it set both widths not 0. "When in contiguous mode the size must be at least 16; when in
// gap mode, the size must be at least 192" (GPU/External Registers, TextureCopy), and the size
// register counts 16-byte units: a smaller size or one not a multiple of 16 stops, as does every
// other combination, a buffer outside linear memory and VRAM, and a source and destination that
// share a byte (no page says what the engine does then).
void gx_texture_copy(const uint32_t* entry) {
  // PPF is not PDC: "other interrupts are only sent to the process with rendering rights"
  // (GSP Shared Memory, Interrupt Queue).
  if (!g_right) hle_stop("TextureCopy without the rendering rights");
  const uint32_t src = entry[1], dst = entry[2], size = entry[3], flags = entry[6];
  const uint32_t in_w = (entry[4] & 0xFFFF) * 16, in_gap = (entry[4] >> 16) * 16;
  const uint32_t out_w = (entry[5] & 0xFFFF) * 16, out_gap = (entry[5] >> 16) * 16;
  const bool gaps = (flags & 4) != 0;
  if ((flags & ~0xCu) != 0 || (flags & 8) == 0 || size % 16 != 0 ||
      (gaps ? in_w == 0 || out_w == 0 || size < 192 : in_gap != 0 || out_gap != 0 || size < 16))
    hle_stop("TextureCopy size 0x%x in 0x%08x out 0x%08x flags 0x%08x", unsigned(size),
             unsigned(entry[4]), unsigned(entry[5]), unsigned(flags));
  const uint64_t in_span = gx_copy_span(size, in_w, in_gap);
  const uint64_t out_span = gx_copy_span(size, out_w, out_gap);
  if (!gx_buffer_ok(src, in_span) || !gx_buffer_ok(dst, out_span) ||
      (src < dst + out_span && dst < src + in_span))
    hle_stop("TextureCopy 0x%08x+0x%llx to 0x%08x+0x%llx", unsigned(src),
             static_cast<unsigned long long>(in_span), unsigned(dst),
             static_cast<unsigned long long>(out_span));
  capture_framebuffer_info();
  gsp_complete(kInterruptPpf);
}

// GX command 5, FlushCacheRegions: up to three buffers, each an address and a size; a size of
// 0 ends the list and the buffers after it are not processed (3dbrew "GSP Shared Memory",
// FlushCacheRegions). "Any process must have acquired rendering rights, otherwise the error
// 0xD8202A06 (GSP_NO_RIGHT) is returned." Our GPU reads nothing from guest memory yet, so there
// is nothing to flush; a buffer outside guest memory stops. No interrupt is raised.
void gx_flush_cache_regions(const uint32_t* entry) {
  if (!g_right) hle_stop("FlushCacheRegions without the rendering rights");
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t addr = entry[1 + 2 * i], size = entry[2 + 2 * i];
    if (size == 0) return;
    if (!guest_range_ok(addr, size))
      hle_stop("FlushCacheRegions buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
    capture_memory(addr, size);   // what the GPU sees there from now on
  }
}

// GX command 1, ProcessCommandList: word 1 the buffer address, 2 its size, 3 "Update gas
// additive blend results" and 7 "Flush buffer" (3dbrew "GSP Shared Memory",
// ProcessCommandList). "Any process must have acquired rendering rights, otherwise the command
// does nothing." "Address and size should be both aligned to 8 bytes", and the list must lie
// in guest memory. This port acknowledges the list without running it and raises P3D (5) at
// once ("5=P3D", Interrupt Queue on the same page).
void gx_process_command_list(const uint32_t* entry) {
  if (!g_right) hle_stop("ProcessCommandList without the rendering rights");
  const uint32_t addr = entry[1], size = entry[2];
  if (((addr | size) & 7) != 0 || size == 0 || !guest_range_ok(addr, size))
    hle_stop("ProcessCommandList buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
  if (entry[3] != 0 || entry[7] > 1)
    hle_stop("ProcessCommandList gas 0x%x flush 0x%x", unsigned(entry[3]), unsigned(entry[7]));
  capture_list(addr, size);
  hid_input_gx_list(reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)), size);   // --gx-hash
  gsp_raise_interrupt(kInterruptP3D);
}

// GSP loads the framebuffer info at each VBlank pair: every screen whose flag (header byte 1
// bit 0) is set is loaded, and then "it sets flag to value 0" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Framebuffer Info Header). The page says GSP
// loads it "once the GPU finishes processing GX commands 3 or 4"; this port loads it at VBlank,
// as measured in Azahar (unchanged, Old 3DS mode, GDB stub): the game sets both flags after its
// frame-0 DisplayTransfer, and at its next GX command both are 0 again, with no interrupt but
// VBlank delivered and no GX command enqueued in between (breakpoints on the game's interrupt
// callbacks 0x001a03ac, 0x001a03b0, 0x001a03a8, 0x001a02dc, 0x001bf208 and on its enqueue
// 0x001ae170). The game needs it: 0x0015982c waits for its VBlank counter to change and then
// again while the flag is set. The capture records the info before the flags are cleared
// (FBLOAD); only the flags change here.
void load_framebuffer_info() {
  uint8_t* info = reinterpret_cast<uint8_t*>(g_shared->b) + kFbInfo;
  if ((info[1] & 1) == 0 && (info[0x41] & 1) == 0) return;
  capture_framebuffer_load();
  for (uint32_t screen = 0; screen < 2; ++screen)
    if ((info[0x40 * screen + 1] & 1) != 0) info[0x40 * screen + 1] = 0;
}

}  // namespace

// Queue pending GX completions or a VBlank pair for the game when no guest thread can run
// (threads.cpp, idle_vblank). 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue) gives the list ids 2 (PDC0,
// VBlank top), 3 (PDC1, VBlank bottom), 4 (PPF), 5 (P3D) and 6 (DMA), the max PDC count 0x20,
// flags bit 0 = skip PDC, and that GSP fills the interrupt list then triggers the event from
// RegisterInterruptRelayQueue. Pending completions come first, in the order the commands
// finished, after the unread entries; "skip PDC" does not hold them back and they count no frame
// (*pair stays false). A full list, count 0x34, stops by name. With none pending, PDC0 then PDC1
// go in the same way and *pair is true; each id is checked before it is written: PDC0 may bring
// the count to 0x20, PDC1 then stops with a full PDC count, and an index past the list stops too.
// Returns the relay event to signal, or nullptr when the game cannot be told (not registered,
// not mapped, or skip-PDC set with no completion pending).
KObject* gsp_vblank(bool* pair) {
  *pair = false;
  if (g_interrupt_event == nullptr || g_shared == nullptr || g_shared->b == 0) return nullptr;
  uint8_t* list = reinterpret_cast<uint8_t*>(g_shared->b);
  if (g_done_count != 0) {
    for (uint32_t i = 0; i < g_done_count; ++i) {
      if (list[0] >= kInterruptEntries || list[1] >= kInterruptEntries)
        hle_stop("GSP interrupt queue index %u count %u", unsigned(list[0]), unsigned(list[1]));
      list[kInterruptList + (list[0] + list[1]) % kInterruptEntries] = g_done[i];
      list[1] = uint8_t(list[1] + 1);
    }
    g_done_count = 0;
    return g_interrupt_event;
  }
  if ((list[3] & 1) != 0) return nullptr;
  load_framebuffer_info();
  const uint8_t ids[2] = {kInterruptPdc0, kInterruptPdc1};
  for (const uint8_t id : ids) {
    if (list[0] >= kInterruptEntries || list[1] >= kInterruptPdcEntries)
      hle_stop("GSP VBlank: interrupt queue index %u count %u", unsigned(list[0]),
               unsigned(list[1]));
    list[kInterruptList + (list[0] + list[1]) % kInterruptEntries] = id;
    list[1] = uint8_t(list[1] + 1);
  }
  *pair = true;
  return g_interrupt_event;
}

// True while GX completions wait for gsp_vblank to queue them.
bool gsp_completions_pending() { return g_done_count != 0; }

// Whether idle_vblank can queue something: the relay event exists, the shared block is mapped,
// and either completions are pending or its flags bit 0 (skip PDC) is clear. No side effect and
// no queue write.
bool gsp_idle_possible() {
  if (g_interrupt_event == nullptr || g_shared == nullptr || g_shared->b == 0) return false;
  const uint8_t* list = reinterpret_cast<const uint8_t*>(g_shared->b);
  return g_done_count != 0 || (list[3] & 1) == 0;
}

// Client 0's framebuffer info: top LCD header at sharedMemBase + 0x200, bottom at +0x240
// (3dbrew "GSP Shared Memory", Framebuffer Info).
const uint8_t* gsp_framebuffer_info() {
  if (g_shared == nullptr || g_shared->b == 0) return nullptr;
  return reinterpret_cast<const uint8_t*>(g_shared->b + 0x200);
}

// ASSUMPTION: this title's ExHeader maps VRAM read-only for the game, so the mapping uses
// PROT_READ and its range is non-writable; no ExHeader dump is available in this tree to
// measure its memory descriptor; flips if the ExHeader grants write access to VRAM.
void gsp_vram_map() {
  if (!guest_range_free(kVram, kVramSize)) hle_stop("VRAM is mapped already");
  void* mapped = mmap(reinterpret_cast<void*>(kVram), kVramSize, PROT_READ,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != kVram) hle_stop("VRAM mmap failed");
  guest_range_add(kVram, kVramSize, false, kMemoryPermissionR, kMemoryStatePrivate);
}

// --- savestates (state.h) --------------------------------------------------------------------
void gsp_state_account() {   // GSP's own references (RegisterInterruptRelayQueue)
  object_account(g_interrupt_event);
  object_account(g_shared);
}

// GX completions pending at a VBlank pair cannot be: gsp_vblank queues them first and raises no
// pair while any is pending. So they are not stored, and a save that finds one is refused.
const char* gsp_state_refusal() {
  return g_done_count != 0 ? "gsp::Gpu: GX completions pending at a VBlank pair" : nullptr;
}

void gsp_state_save(StateGsp* s) {
  *s = StateGsp{};
  s->right = g_right;
  s->interrupt_event = state_index(g_interrupt_event);
  s->shared = state_index(g_shared);
}

const char* gsp_state_check(const StateGsp& s, const StateObject* objects, uint32_t n) {
  if (s.right > 1 ||
      !state_index_ok(s.interrupt_event, objects, n, ObjKind::event) ||
      !state_index_ok(s.shared, objects, n, ObjKind::memory_block) ||
      (s.interrupt_event == kStateNone) != (s.shared == kStateNone))
    return "the gsp::Gpu record is malformed";
  // gsp_vblank and the command queue write the block with no mprotect of their own, so it must
  // be read-write: RegisterInterruptRelayQueue makes it with c 3 and nothing changes that. Mapped,
  // its stored range is then writable (memory_state_made_check: writable == (c == 3)).
  if (s.shared != kStateNone && objects[s.shared].c != 3)
    return "the gsp::Gpu shared block is not read-write (its permission is not 3)";
  // RegisterInterruptRelayQueue makes the block with size kSharedSize and nothing changes that
  // size (its mapped range in the state must be that length, memory_state_made_check).
  if (s.shared != kStateNone && objects[s.shared].a != kSharedSize)
    return "the gsp::Gpu shared block is not 0x1000 bytes";
  return nullptr;
}

void gsp_state_load(const StateGsp& s, KObject* const* objects) {
  g_right = s.right != 0;
  g_interrupt_event = state_object(s.interrupt_event, objects);
  g_shared = state_object(s.shared, objects);
}

void gsp_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00160042: {  // AcquireRight (3dbrew "GSPGPU:AcquireRight",
                        // https://www.3dbrew.org/wiki/GSPGPU:AcquireRight)
      // Word 1 the flag ("normally zero"; non-zero asks for extra hardware initialization
      // that is not modelled), 2 the descriptor 0x0, 3 the process handle. Only the current
      // process exists here. The page: "Only one process can have rendering rights at a time.
      // When another process has those rights, this command blocks until the process with the
      // rights uses GSP:ReleaseRight."
      // ASSUMPTION: the holder's repeated AcquireRight answers success and changes nothing;
      // the page only says another process blocks; flips if a 3DS or a saved page shows the
      // holder's AcquireRight failing.
      if (cmd[1] != 0 || cmd[2] != 0 || cmd[3] != kHandleCurrentProcess)
        hle_stop("AcquireRight flag 0x%x process 0x%08x", unsigned(cmd[1]), unsigned(cmd[3]));
      g_right = true;
      cmd[0] = ipc_header(0x16, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00170000:  // ReleaseRight (3dbrew "GSPGPU:ReleaseRight",
                      // https://www.3dbrew.org/wiki/GSPGPU:ReleaseRight)
      // No request words; the reply is the result. "Releases rights to the GPU. Only one
      // process can have rendering rights at a time." Only rights that are held are released
      // here; releasing without them stops.
      if (!g_right) hle_stop("ReleaseRight without the rendering rights");
      g_right = false;
      cmd[0] = ipc_header(0x17, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00190000:  // SaveVramSysArea (3dbrew "GSPGPU:SaveVramSysArea",
                      // https://www.3dbrew.org/wiki/GSPGPU:SaveVramSysArea)
      // No request words; the reply is the result. "This saves the contents of VRAM. This also
      // DMAs the current framebuffers' data into VRAM." 3dbrew "GSP Services"
      // (https://www.3dbrew.org/wiki/GSP_Services) says saving/restoring VRAM requires bit0 of
      // the process flags to be set; this port gates them on the rendering rights.
      // ASSUMPTION: saving/restoring VRAM is gated by the rendering rights; the GSP Services
      // page names bit0 of the process flags, which this port does not model; flips if a saved
      // page or the game shows SaveVramSysArea succeeding without AcquireRight.
      // ASSUMPTION: there is nothing to save here (no Home Menu or other process writes VRAM),
      // so SaveVramSysArea changes no byte and copies no framebuffer; flips if the game is seen
      // to read data SaveVramSysArea should have stored.
      if (!g_right) hle_stop("SaveVramSysArea without the rendering rights");
      cmd[0] = ipc_header(0x19, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x001A0000:  // RestoreVramSysArea (3dbrew "GSPGPU:RestoreVramSysArea",
                      // https://www.3dbrew.org/wiki/GSPGPU:RestoreVramSysArea)
      // No request words; the reply is the result. "This restores the contents of VRAM. This
      // also restores the LCD hw registers values(primary framebuffer addresses/settings),
      // using the saved state from GSPGPU:SaveVramSysArea. This command can be used multiple
      // times, without needing to use GSPGPU:SaveVramSysArea again. This command seems to do
      // nothing when GSPGPU:SaveVramSysArea wasn't used at all."
      // ASSUMPTION: nothing changed VRAM or the LCD registers since SaveVramSysArea (which
      // stored nothing), so RestoreVramSysArea restores nothing; flips if the game is seen to
      // read VRAM or LCD state another process changed.
      if (!g_right) hle_stop("RestoreVramSysArea without the rendering rights");
      cmd[0] = ipc_header(0x1A, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00180000: {  // ImportDisplayCaptureInfo (3dbrew "GSPGPU:ImportDisplayCaptureInfo",
                        // https://www.3dbrew.org/wiki/GSPGPU:ImportDisplayCaptureInfo)
      // No request words. Reply header 0x00180240 (the page): the result, then the capture
      // info of the top screen (words 2-5) and of the bottom screen (6-9): left framebuffer
      // VA, right VA "(top screen only)", format, stride. "This returns the current framebuffer
      // state. The returned framebuffer addresses are for the new framebuffers (the ones that
      // will be displayed next frame, after VBlank) for the process with GPU rights."
      // 3dbrew "GSP Shared Memory" (https://www.3dbrew.org/wiki/GSP_Shared_Memory,
      // Framebuffer Info) locates client 0's top header at +0x200 and bottom header at +0x240:
      // header byte 0 is the entry index, and the two 7-word entries start at +4, 0x1C bytes
      // apart (word 1 left VA, 2 right VA, 3 stride, 4 format).
      // This port answers only while the rendering rights are held: 3dbrew "GSP Services"
      // (https://www.3dbrew.org/wiki/GSP_Services) lists no GSP rights required, but the
      // capture info is "for the process with GPU rights"; without them it stops by name.
      // ASSUMPTION: the bottom screen's right framebuffer VA word is 0; the page labels right
      // VA "top screen only" and gives no value for the bottom screen; flips if a saved page
      // or the game shows another value.
      if (!g_right) hle_stop("ImportDisplayCaptureInfo without the rendering rights");
      const uint8_t* info = gsp_framebuffer_info();
      if (info == nullptr) hle_stop("ImportDisplayCaptureInfo before the shared memory is mapped");
      capture_framebuffer_info();
      cmd[0] = 0x00180240;      // as on the page
      cmd[1] = 0;               // result
      for (uint32_t screen = 0; screen < 2; ++screen) {
        const uint8_t* header = info + 0x40 * screen;
        if (header[0] > 1) hle_stop("ImportDisplayCaptureInfo entry index %u", unsigned(header[0]));
        uint32_t entry[7];
        memcpy(entry, header + 4 + 0x1C * header[0], sizeof entry);
        uint32_t* out = cmd + 2 + 4 * screen;
        out[0] = entry[1];                         // left framebuffer VA
        out[1] = screen == 0 ? entry[2] : 0;       // right framebuffer VA, top screen only
        out[2] = entry[4];                         // format
        out[3] = entry[3];                         // stride
      }
      return;
    }
    case 0x00010082:  // WriteHWRegs (3dbrew "GSPGPU:WriteHWRegs",
                      // https://www.3dbrew.org/wiki/GSPGPU:WriteHWRegs)
      // Word 1 the register offset from 0x1EB00000, 2 the size, 3 the descriptor of static
      // buffer 0, 4 the data. "This writes the input data to the specified GPU register
      // address." 3dbrew "GSP Services" (https://www.3dbrew.org/wiki/GSP_Services): the GSP
      // rights are required. Reply 0x00010040: the result (also Azahar's reply to each of the
      // game's requests, GDB stub at svc site 0x001c9ce0).
      write_hw_regs("WriteHWRegs", cmd, false);
      cmd[0] = ipc_header(0x1, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00020084:  // WriteHWRegsWithMask (3dbrew "GSPGPU:WriteHWRegsWithMask",
                      // https://www.3dbrew.org/wiki/GSPGPU:WriteHWRegsWithMask)
      // Words 1-4 as WriteHWRegs, 5 the descriptor of static buffer 1, 6 the mask. "GPU
      // register = (register & ~maskword) | (data & maskword)." The rights are required (GSP
      // Services). The page gives the reply header 0x00020080 but lists only the result word;
      // Azahar (unchanged, Old 3DS mode, GDB stub at the game's svc site 0x001c9d90) answers
      // all four of the game's requests with header 0x00020040 and result 0, and the game reads
      // only the result word, so that is the reply here.
      write_hw_regs("WriteHWRegsWithMask", cmd, true);
      cmd[0] = ipc_header(0x2, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00130042: {  // RegisterInterruptRelayQueue
                        // (3dbrew "GSPGPU:RegisterInterruptRelayQueue",
                        // https://www.3dbrew.org/wiki/GSPGPU:RegisterInterruptRelayQueue)
      // Word 1 the flags, 2 the translation descriptor 0x0, 3 the KEvent handle. Reply header
      // 0x00130082 (the page): result 0, the GSP module thread index, descriptor 0x0, and the
      // shared memory handle. "The specified KEvent handle is used by the application GSP
      // thread, when the event is triggered by GSP module this application thread can then
      // write GX commands to the shared memory." Only flags 1 and descriptor 0x0 are answered.
      // The result is kRelayFirstResult (see there), not 0.
      // The block is 0x1000 bytes and read-write: GSP writes its interrupt queue and the
      // application writes the framebuffer info and GX command queue (GSP Shared Memory).
      if (g_interrupt_event != nullptr) hle_stop("RegisterInterruptRelayQueue twice");
      KObject* event = handle_get(cmd[3], ObjKind::event);
      if (cmd[1] != 1 || cmd[2] != 0 || event == nullptr)
        hle_stop("RegisterInterruptRelayQueue flags 0x%x handle 0x%08x", unsigned(cmd[1]),
                 unsigned(cmd[3]));
      object_retain(event);
      g_interrupt_event = event;
      g_shared = object_new(ObjKind::memory_block);
      g_shared->a = kSharedSize;   // a memory block's KObject::a is its size
      g_shared->c = 3;             // read-write: 3 in MapMemoryBlock's permissions
      object_retain(g_shared);
      cmd[0] = ipc_header(0x13, 2, 2);
      cmd[1] = kRelayFirstResult;
      cmd[2] = 0;               // GSP module thread index
      cmd[3] = 0;               // translation descriptor 0x0: one handle, copied
      cmd[4] = handle_open(g_shared);
      return;
    }
    case 0x000C0000: {  // TriggerCmdReqQueue (3dbrew "GSPGPU:TriggerCmdReqQueue",
                        // https://www.3dbrew.org/wiki/GSPGPU:TriggerCmdReqQueue)
      // Runs client 0's GX command queue in shared memory until it is empty (3dbrew "GSP
      // Shared Memory", GX Command Queue): GSP increments the index and decrements the count
      // before handling each command. The header has byte 2 status (0x1 halted, 0x80 error) and
      // byte 3 flags (bit0 halts further processing); both must be 0 here. Each entry's header
      // word has byte 0 the command id, byte 2 bit 0 "stop processing further commands" and
      // byte 3 "fail if GSP is busy" (nothing is busy here; every command ends before the
      // reply).
      if (g_shared == nullptr || g_shared->b == 0)
        hle_stop("TriggerCmdReqQueue before the shared memory is mapped");
      uint8_t* queue = reinterpret_cast<uint8_t*>(g_shared->b + kQueue);
      if (queue[2] != 0 || queue[3] != 0)
        hle_stop("TriggerCmdReqQueue status 0x%x flags 0x%x", unsigned(queue[2]),
                 unsigned(queue[3]));
      while (queue[1] != 0) {
        const uint32_t index = queue[0];
        if (index >= kQueueEntries || queue[1] > kQueueEntries)
          hle_stop("TriggerCmdReqQueue index %u count %u", unsigned(index), unsigned(queue[1]));
        const uint32_t* entry = reinterpret_cast<const uint32_t*>(queue + 0x20 + 0x20 * index);
        const uint32_t id = entry[0] & 0xFF;
        if (id > 5 || (entry[0] & 0x10000) != 0)
          hle_stop("TriggerCmdReqQueue GX command 0x%08x", unsigned(entry[0]));
        queue[0] = uint8_t((index + 1) % kQueueEntries);
        queue[1] = uint8_t(queue[1] - 1);
        capture_gx(entry);
        if (id == 0)
          gx_request_dma(entry);
        else if (id == 1)
          gx_process_command_list(entry);
        else if (id == 2)
          gx_memory_fill(entry);
        else if (id == 3)
          gx_display_transfer(entry);
        else if (id == 4)
          gx_texture_copy(entry);
        else
          gx_flush_cache_regions(entry);
      }
      cmd[0] = ipc_header(0xC, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00080082: {  // FlushDataCache (3dbrew "GSPGPU:FlushDataCache",
                        // https://www.3dbrew.org/wiki/GSPGPU:FlushDataCache)
      // Word 1 the address, 2 the size, 3 "Value zero", 4 the KProcess handle. "This calls
      // svcFlushProcessDataCache with the specified KProcess handle, address, and size. The
      // address must be within the linearmem region, otherwise error 0xE0E02BF5 is returned."
      // No data cache is modelled and the GPU reads nothing from guest memory yet, so a valid
      // flush changes nothing.
      // ASSUMPTION: only the current-process pseudo-handle 0xFFFF8001 is accepted; the page
      // takes a KProcess handle and this port has no other process; flips if the game sends
      // another process handle.
      // ASSUMPTION: the whole buffer must be mapped guest memory inside the LINEAR region;
      // the page names only the address range of the linearmem region; flips if the game
      // flushes a buffer that starts in that region but is not wholly mapped.
      const uint32_t addr = cmd[1], size = cmd[2];
      if (cmd[3] != 0 || cmd[4] != kHandleCurrentProcess || addr < kLinearBase ||
          addr >= kLinearEnd || !guest_range_ok(addr, size))
        hle_stop("FlushDataCache 0x%08x+0x%x process 0x%08x", unsigned(addr), unsigned(size),
                 unsigned(cmd[4]));
      capture_flush(addr, size);    // recorded before the next GX command or at the frame's end
      cmd[0] = ipc_header(0x8, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x001F0082: {  // StoreDataCache (3dbrew "GSPGPU:StoreDataCache",
                        // https://www.3dbrew.org/wiki/GSPGPU:StoreDataCache)
      // Word 1 the address, 2 the size, 3 "Value zero", 4 the KProcess handle. "This calls
      // svcStoreProcessDataCache with the specified KProcess handle, address, and size. The
      // address(+size) must be within LINEAR virtual memory." 3dbrew "GSP Services"
      // (https://www.3dbrew.org/wiki/GSP_Services) lists no GSP rights required for this
      // command, so no AcquireRight is needed. No data cache is modelled and the GPU reads
      // nothing from guest memory yet, so a valid store changes no guest byte.
      // ASSUMPTION: only the current-process pseudo-handle 0xFFFF8001 is accepted; the page
      // takes a KProcess handle and this port has no other process; flips if the game sends
      // another process handle.
      // ASSUMPTION: the whole buffer must be mapped guest memory inside the LINEAR region;
      // the page states only that address(+size) must be within LINEAR virtual memory; flips if
      // the game stores a buffer that starts in that region but is not wholly mapped.
      // ASSUMPTION: the reply header is ipc_header(0x1F, 1, 0); the page gives only "Header
      // code" and the existing no-translate GSP replies such as FlushDataCache follow this
      // form; flips if a saved page or the game shows another header.
      // ASSUMPTION: storing the data cache has no observable effect here; no data cache is
      // modelled and the GPU reads no guest memory yet; flips if a saved page or the game shows
      // an effect.
      const uint32_t addr = cmd[1], size = cmd[2];
      if (cmd[3] != 0 || cmd[4] != kHandleCurrentProcess || addr < kLinearBase ||
          addr >= kLinearEnd || size > kLinearEnd - addr || !guest_range_ok(addr, size))
        hle_stop("StoreDataCache 0x%08x+0x%x process 0x%08x", unsigned(addr), unsigned(size),
                 unsigned(cmd[4]));
      capture_flush(addr, size);    // recorded before the next GX command or at the frame's end
      cmd[0] = ipc_header(0x1F, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x001E0080: {  // SetInternalPriorities (3dbrew "GSPGPU:SetInternalPriorities",
                        // https://www.3dbrew.org/wiki/GSPGPU:SetInternalPriorities)
      // Word 1 the session thread priority, word 2 the command queue priority for this
      // session. The page: "Both values must be < 0x40." GSP has no threads of its own here:
      // every command runs on the calling thread, so valid values change nothing.
      // ASSUMPTION: only the priorities the game sends, 0x19 and 0x1A, are answered; the
      // page allows any value below 0x40 and gives no requirement for other values; flips if
      // the game sends another value or a saved page gives one of these another meaning.
      if (cmd[1] != 0x19 || cmd[2] != 0x1A)
        hle_stop("SetInternalPriorities 0x%x 0x%x", unsigned(cmd[1]), unsigned(cmd[2]));
      cmd[0] = ipc_header(0x1E, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x000B0040:  // SetLcdForceBlack (3dbrew "GSPGPU:SetLcdForceBlack",
                      // https://www.3dbrew.org/wiki/GSPGPU:SetLcdForceBlack)
      // Word 1 is a u8 Black color fill flag in its low byte.
      // ASSUMPTION: the higher bytes of word 1 are leftovers and do not affect the flag; the
      // page gives word 1 as a u8 without defining the other three bytes; flips if a saved
      // page or the game shows they matter.
      // "When the input flag is non-zero, REG_LCDCOLORFILL for both LCDs is enabled with color
      // black, otherwise when this flag is zero this color fill is disabled." Nothing is shown
      // on a screen here, so neither value changes anything. 3dbrew "GSP Services"
      // (https://www.3dbrew.org/wiki/GSP_Services) lists the rights requirement as "Usually
      // not". Reply: header and result.
      cmd[0] = ipc_header(0xB, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00100040:  // SetAxiConfigQoSMode (3dbrew "GSPGPU:SetAxiConfigQoSMode",
                      // https://www.3dbrew.org/wiki/GSPGPU:SetAxiConfigQoSMode)
      // Word 1 is the quality of service: bits 2-0 the tidemark, bits 15-8 the access control
      // (the page). It "is used to program the QoS (Quality of Service)", and its response
      // table is header code and result code. 3dbrew "GSP Services"
      // (https://www.3dbrew.org/wiki/GSP_Services) lists no GSP rights required, so no
      // AcquireRight is needed.
      // ASSUMPTION: the reply header is ipc_header(0x10, 1, 0); the page's response table says
      // "Header code" without its value; flips if a saved page or the game shows another header.
      // ASSUMPTION: bits outside 2-0 and 15-8 must be zero; the page lists only those fields and
      // gives no error or reserved-bit rule; flips if a saved page or the game sends bits in them.
      // ASSUMPTION: programming QoS has no observable effect here; the page says it programs the
      // QoS and names no guest-readable result; flips if the game reads back QoS state.
      if ((cmd[1] & ~0x0000FF07u) != 0)
        hle_stop("SetAxiConfigQoSMode 0x%08x", unsigned(cmd[1]));
      cmd[0] = ipc_header(0x10, 1, 0);
      cmd[1] = 0;               // result
      return;
    default:
      hle_stop("service gsp::Gpu command 0x%08x", unsigned(cmd[0]));
  }
}
