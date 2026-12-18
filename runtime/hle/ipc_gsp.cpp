// The graphics service "gsp::Gpu": its shared memory, interrupt relay queue, VBlank pair and
// non-transfer commands. Command headers and shared memory layout: 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory) and each command's saved page (see
// docs/reference/SOURCES.md). The GX transfer commands 0 (RequestDMA), 3 (DisplayTransfer) and 4
// (TextureCopy) and the completion queue are not part of this module yet; their GX command ids
// stop by name.
#include <string.h>
#include <sys/mman.h>

#include "../guest/guest.h"
#include "../guest/ranges.h"
#include "handles.h"
#include "ipc.h"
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

// Client 0's interrupt queue, at +0: byte 0 the index of the oldest unread entry, byte 1 the
// count, byte 3 flags (bit 0 skip PDC), the list of interrupt ids at +0xC, 0x34 entries
// (3dbrew "GSP Shared Memory", Interrupt Queue). A new id goes after the unread ones, then the
// relay event is signalled. PDC entries are capped at a count of 0x20; the other interrupts at
// 0x34.
constexpr uint32_t kInterruptList = 0xC, kInterruptEntries = 0x34, kInterruptPdcEntries = 0x20;
constexpr uint8_t kInterruptPdc0 = 2, kInterruptPdc1 = 3, kInterruptP3D = 5;   // 0=PSC0, 1=PSC1,
// 2=PDC0/VBlankTop, 3=PDC1/VBlankBottom, 4=PPF, 5=P3D, 6=DMA

// This title's LINEAR memory region: 0x30000000-0x38000000, because its kernel release is
// 0x0234, at least 0x022c (docs/titles/msr.md sections 4 and 8; 3dbrew "Memory Management",
// https://www.3dbrew.org/wiki/Memory_Management).
constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;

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
  gsp_raise_interrupt(kInterruptP3D);
}

}  // namespace

// Queue a VBlank pair for the game when no guest thread can run (threads.cpp, idle_vblank):
// 3dbrew "GSP Shared Memory" (https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue)
// gives the list ids 2 (PDC0, VBlank top) and 3 (PDC1, VBlank bottom), the max PDC count 0x20,
// flags bit 0 = skip PDC, and that GSP fills the interrupt list then triggers the event from
// RegisterInterruptRelayQueue. Each id is checked before it is written: PDC0 may bring the count
// to 0x20, PDC1 then stops with a full PDC count, and an index past the list stops too. Returns
// the relay event to signal, or nullptr when the game cannot be told (not registered, not
// mapped, or skip-PDC set).
KObject* gsp_vblank(bool* pair) {
  *pair = false;
  if (g_interrupt_event == nullptr || g_shared == nullptr || g_shared->b == 0) return nullptr;
  uint8_t* list = reinterpret_cast<uint8_t*>(g_shared->b);
  if ((list[3] & 1) != 0) return nullptr;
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

// GX transfer completions are queued by gsp_vblank; no completion buffer exists in this module
// yet, so none waits to be queued.
bool gsp_completions_pending() { return false; }

// Whether idle_vblank can queue a VBlank pair: the relay event exists, the shared block is
// mapped, and its flags bit 0 (skip PDC) is clear. No side effect and no queue write.
bool gsp_idle_possible() {
  if (g_interrupt_event == nullptr || g_shared == nullptr || g_shared->b == 0) return false;
  const uint8_t* list = reinterpret_cast<const uint8_t*>(g_shared->b);
  return (list[3] & 1) == 0;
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
    case 0x00130042: {  // RegisterInterruptRelayQueue
                        // (3dbrew "GSPGPU:RegisterInterruptRelayQueue",
                        // https://www.3dbrew.org/wiki/GSPGPU:RegisterInterruptRelayQueue)
      // Word 1 the flags, 2 the translation descriptor 0x0, 3 the KEvent handle. Reply header
      // 0x00130082 (the page): result 0, the GSP module thread index, descriptor 0x0, and the
      // shared memory handle. "The specified KEvent handle is used by the application GSP
      // thread, when the event is triggered by GSP module this application thread can then
      // write GX commands to the shared memory." Only flags 1 and descriptor 0x0 are answered.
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
      cmd[1] = 0;               // result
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
        if ((entry[0] & 0x10000) != 0 || (id != 1 && id != 5))
          hle_stop("TriggerCmdReqQueue GX command 0x%08x", unsigned(entry[0]));
        queue[0] = uint8_t((index + 1) % kQueueEntries);
        queue[1] = uint8_t(queue[1] - 1);
        if (id == 1)
          gx_process_command_list(entry);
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
      cmd[0] = ipc_header(0x8, 1, 0);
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
