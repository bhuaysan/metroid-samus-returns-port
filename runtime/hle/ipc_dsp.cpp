// The audio service "dsp::DSP": its protocol and pipe commands. Command headers: 3dbrew "DSP
// Services"
// (https://www.3dbrew.org/wiki/DSP_Services); each command's request and reply: its own saved
// page (see docs/reference/SOURCES.md). The DSP's firmware is never run here.
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#include "../guest/ranges.h"
#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// LoadComponent was answered: the component counts as loaded (it is answered once).
bool g_loaded = false;

// RegisterInterruptEvents: the event registered for interrupt 2 (pipes), channel 2 (audio). The
// DSP keeps one reference to it; SetSemaphore signals it.
KObject* g_pipe_event = nullptr;

// GetSemaphoreEventHandle: the event of the DSP semaphore, made by the first request. The DSP
// keeps one reference; the caller gets a handle.
KObject* g_semaphore_event = nullptr;

// DSP memory: 0x80000 bytes at 0x1FF00000, read-write for the application (3dbrew "Memory
// layout", https://www.3dbrew.org/wiki/Memory_layout, and "DSP:LoadComponent",
// https://www.3dbrew.org/wiki/DSP:LoadComponent). Mapped, zero-filled, when LoadComponent
// succeeds.
constexpr uint32_t kDspMemory = 0x1FF00000, kDspMemorySize = 0x80000;

// What a started DSP puts on pipe 2: the number of structures, then the DSP DRAM address of each
// (3dbrew "DSP:ReadPipeIfPossible", https://www.3dbrew.org/wiki/DSP:ReadPipeIfPossible,
// channel 2). 3dbrew "DSP Memory Region"
// (https://www.3dbrew.org/wiki/DSP_Memory_Region) names the 15 structures and their order, but
// says the addresses and the length vary by firmware and gives no addresses.
// ASSUMPTION: this fixed table of 15 addresses is our layout; each address is relative to the
// DSP's first 0x8000-byte area (0x1FF50000 after ConvertProcessAddressFromDspDram), and the game
// adds 0x10000 for the second area; flips if a DSP firmware or the game shows other addresses
// or lengths.
constexpr uint16_t kPipeAnswer[16] = {15,     0x8000, 0x8002, 0x8902, 0x8992, 0x8B12,
                                      0x8B70, 0x93B0, 0x94F0, 0x9EF0, 0xA6D0, 0xA800,
                                      0xACCC, 0xB198, 0xB664, 0xBB30};
uint32_t g_pipe_left = 0;      // bytes of kPipeAnswer not read yet (its tail)
bool g_pipe_written = false;   // WriteProcessPipe's start-up answer was sent
bool g_signal_due = false;     // the next SetSemaphore 0x4000 signals the pipe event
// The DSP is asleep after pipe state 3 and before wake state 2. g_reply: the DSP's reply
// register 0 holds a value not read yet (RecvDataIsReady, RecvData); the only one is the 1 that
// answers the sleep request.
bool g_asleep = false;
bool g_reply = false;
bool g_memory = false;   // DSP memory is mapped (dsp_memory_map): from the first LoadComponent on

void dsp_memory_map() {
  if (!guest_range_free(kDspMemory, kDspMemorySize)) hle_stop("DSP memory is mapped already");
  void* mapped = mmap(reinterpret_cast<void*>(kDspMemory), kDspMemorySize,
                      PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != kDspMemory) hle_stop("DSP memory mmap failed");
  guest_range_add(kDspMemory, kDspMemorySize, true, kMemoryPermissionRW, kMemoryStatePrivate);
  g_memory = true;
}

}  // namespace

// The DSP's audio frame on the virtual clock. An interrupt-2 event "is signalled when data is
// available on the related pipe or when a related event occurs" (3dbrew "DSP:RegisterInterruptEvents",
// https://www.3dbrew.org/wiki/DSP:RegisterInterruptEvents); the DSP works in audio frames ("160
// samples per audio frame", 3dbrew "DSP Memory Region",
// https://www.3dbrew.org/wiki/DSP_Memory_Region), and the application finishes its writes "this
// audio frame" (3dbrew "DSP:GetSemaphoreEventHandle",
// https://www.3dbrew.org/wiki/DSP:GetSemaphoreEventHandle). No pipe data is queued. A DSP not yet
// started by the start-up pipe write runs no frames; the scheduler raises a frame on its grid
// (threads.cpp, idle_audio) with no guest thread running, so the sound thread has finished
// writing its area.
bool dsp_started() { return g_pipe_written && !g_asleep; }

KObject* dsp_audio_frame() {
  if (!g_pipe_written) return nullptr;
  return g_pipe_event;
}

void dsp_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x001100C2: {  // LoadComponent (3dbrew "DSP:LoadComponent",
                        // https://www.3dbrew.org/wiki/DSP:LoadComponent)
      // Word 1 the size, 2 the program mask, 3 the data mask (both "observed 0x00FF", u16: only
      // their low halfwords are compared here), 4 (size << 4) | 0xA, a mapped buffer the DSP
      // reads (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC, Buffer Mapping Translation), 5 the
      // component.
      const uint32_t size = cmd[1], desc = cmd[4], addr = cmd[5];
      if (g_loaded || (g_pipe_written && !g_asleep)) hle_stop("LoadComponent twice");
      if ((cmd[2] & 0xFFFF) != 0xFF || (cmd[3] & 0xFFFF) != 0xFF || size == 0 ||
          size > 0x0FFFFFFF || desc != ((size << 4) | 0xA))
        hle_stop("LoadComponent size 0x%x masks 0x%x 0x%x descriptor 0x%08x", unsigned(size),
                 unsigned(cmd[2] & 0xFFFF), unsigned(cmd[3] & 0xFFFF), unsigned(desc));
      if (!guest_range_ok(addr, size))
        hle_stop("LoadComponent buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
      // The component is RSA-signed DSP firmware; it is not read or run here. "Loaded" = 1: the
      // page gives 0 = not loaded, 1 = loaded.
      g_loaded = true;
      if (!g_asleep) dsp_memory_map();   // a reload after the sleep's unload keeps it mapped
      cmd[0] = ipc_header(0x11, 2, 2);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // component loaded
      cmd[3] = desc;            // the buffer descriptor and address come back (the page)
      cmd[4] = addr;
      return;
    }
    case 0x00120000:  // UnloadComponent (3dbrew "DSP:UnloadComponent",
                      // https://www.3dbrew.org/wiki/DSP:UnloadComponent)
      // No request words; reply word 1 the result. Only unloading a loaded, asleep DSP is
      // answered: the component counts as not loaded and the DSP stays asleep.
      // ASSUMPTION: DSP memory stays mapped and keeps its bytes across UnloadComponent and the
      // next LoadComponent; flips if a saved page or the game shows it unmapped or cleared.
      if (!g_loaded || !g_asleep) hle_stop("UnloadComponent while the DSP is not asleep");
      g_loaded = false;
      cmd[0] = ipc_header(0x12, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00150082: {  // RegisterInterruptEvents (3dbrew "DSP:RegisterInterruptEvents",
                        // https://www.3dbrew.org/wiki/DSP:RegisterInterruptEvents)
      // Word 1 the interrupt, 2 the channel, 3 the descriptor 0x0, 4 the event (0 unregisters).
      // "Interrupts with interupt=2 are related to pipes", channel 2 is AUDIO (3dbrew
      // "DSP:WriteProcessPipe", https://www.3dbrew.org/wiki/DSP:WriteProcessPipe). Handle 0 is
      // "unregister the event that was previous registered" (the page). Every other interrupt or
      // channel stops.
      if (cmd[1] == 2 && cmd[2] == 2 && cmd[3] == 0 && cmd[4] == 0) {
        if (g_pipe_event == nullptr) hle_stop("RegisterInterruptEvents: unregister with none registered");
        object_release(g_pipe_event);
        g_pipe_event = nullptr;
        cmd[0] = ipc_header(0x15, 1, 0);
        cmd[1] = 0;             // result
        return;
      }
      KObject* event = handle_get(cmd[4], ObjKind::event);
      if (cmd[1] != 2 || cmd[2] != 2 || cmd[3] != 0 || event == nullptr)
        hle_stop("RegisterInterruptEvents interrupt %u channel %u handle 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[2]), unsigned(cmd[4]));
      if (g_pipe_event != nullptr) hle_stop("RegisterInterruptEvents twice");
      object_retain(event);
      g_pipe_event = event;
      cmd[0] = ipc_header(0x15, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00160000: {  // GetSemaphoreEventHandle (3dbrew "DSP:GetSemaphoreEventHandle",
                        // https://www.3dbrew.org/wiki/DSP:GetSemaphoreEventHandle)
      // Reply words: result, "Zero" (descriptor 0x0, one handle, copied), event handle.
      // ASSUMPTION: the semaphore event starts clear and is ONESHOT; the page calls it a
      // semaphore event without its reset type; flips if a saved page or the game shows another
      // reset type.
      // ASSUMPTION: the DSP keeps its semaphore event across the sleep's unload and reload and
      // answers a new handle to it; flips if a DSP is seen to make a new one.
      if (g_semaphore_event != nullptr && !g_asleep) hle_stop("GetSemaphoreEventHandle twice");
      if (g_semaphore_event == nullptr) {
        g_semaphore_event = object_new(ObjKind::event);
        g_semaphore_event->a = kResetOneshot;   // clear, ONESHOT
        object_retain(g_semaphore_event);
      }
      cmd[0] = ipc_header(0x16, 1, 2);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // the page's "Zero"
      cmd[3] = handle_open(g_semaphore_event);
      return;
    }
    case 0x00170040: {  // SetSemaphoreMask (3dbrew "DSP:SetSemaphoreMask",
                        // https://www.3dbrew.org/wiki/DSP:SetSemaphoreMask)
      // Word 1 the mask, a halfword (the page says "(halfword)"). No DSP reads the mask here.
      // ASSUMPTION: the mask the game sends is 0x2000; no saved page gives the mask values;
      // flips if the game sends another value or a saved page names the mask.
      if ((cmd[1] & 0xFFFF) != 0x2000)
        hle_stop("SetSemaphoreMask 0x%x", unsigned(cmd[1] & 0xFFFF));
      cmd[0] = ipc_header(0x17, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x000D0082: {  // WriteProcessPipe (3dbrew "DSP:WriteProcessPipe",
                        // https://www.3dbrew.org/wiki/DSP:WriteProcessPipe)
      // Word 1 the channel, 2 the size, 3 (size << 14) | 0x402, 4 the buffer. Channel 2 is
      // AUDIO; the page calls the first halfword "Unknown" and the second "Change DSP state"
      // without giving values.
      // ASSUMPTION: the first halfword is 0 for the start, 3 for sleep and 2 for wake; flips if
      // the game sends another value or a saved page gives other meanings.
      const uint32_t channel = cmd[1], size = cmd[2], desc = cmd[3], addr = cmd[4];
      if (channel != 2 || size != 4 || desc != ((4u << 14) | 0x402))
        hle_stop("WriteProcessPipe channel %u size %u descriptor 0x%08x", unsigned(channel),
                 unsigned(size), unsigned(desc));
      if (!guest_range_ok(addr, 4)) hle_stop("WriteProcessPipe buffer 0x%08x", unsigned(addr));
      uint16_t first;
      memcpy(&first, reinterpret_cast<const void*>(addr), 2);   // may be unaligned
      // The sleep puts a started DSP to sleep, signals its pipe event once and leaves 1 in reply
      // register 0 for RecvDataIsReady and RecvData. The wake is answered only while asleep and
      // after that reply was read; it clears the sleep and re-queues the pipe-2 answer for the
      // next SetSemaphore.
      // ASSUMPTION: a DSP answers a sleep request with 1 in reply register 0, readable at once;
      // flips if a DSP is seen to answer later or with another value.
      // ASSUMPTION: a sleeping DSP answers its wake-up as it answers its start (the same
      // structure addresses on pipe 2, the pipe event at the next SetSemaphore 0x4000) and keeps
      // its memory; flips if a DSP is seen to answer a wake-up otherwise.
      if (first == 3 && g_pipe_written && !g_asleep && !g_reply) {
        if (g_pipe_event == nullptr) hle_stop("WriteProcessPipe sleep with no pipe event registered");
        g_asleep = true;
        g_reply = true;
        threads_signal(g_pipe_event);
      } else if (first == 2 && g_asleep && !g_reply) {
        g_asleep = false;
        g_pipe_left = sizeof kPipeAnswer;
        g_signal_due = true;
      } else {
        if (first != 0) hle_stop("WriteProcessPipe first halfword 0x%x", unsigned(first));
        if (!g_loaded) hle_stop("WriteProcessPipe before LoadComponent");
        if (g_pipe_written) hle_stop("WriteProcessPipe twice");
        g_pipe_written = true;
        g_pipe_left = sizeof kPipeAnswer;
        g_signal_due = true;
      }
      cmd[0] = ipc_header(0xD, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00070040: {  // SetSemaphore (3dbrew "DSP:SetSemaphore",
                        // https://www.3dbrew.org/wiki/DSP:SetSemaphore)
      // Word 1 the semaphore value, a u16 (the page). The first one after the start or a wake
      // needs a registered pipe event, signals it and clears the due flag; later ones signal
      // nothing.
      // The semaphore value is 0x4000: 3dbrew "DSP:WriteProcessPipe" Usage Notes
      // (https://www.3dbrew.org/wiki/DSP:WriteProcessPipe) says to call DSP:SetSemaphore with an
      // argument of 0x4000, then wait on the interrupt event.
      // ASSUMPTION: the game sends 0x4000; flips if the game sends another value.
      if ((cmd[1] & 0xFFFF) != 0x4000) hle_stop("SetSemaphore 0x%x", unsigned(cmd[1] & 0xFFFF));
      if (g_signal_due) {
        if (g_pipe_event == nullptr) hle_stop("SetSemaphore with no pipe event registered");
        g_signal_due = false;
        threads_signal(g_pipe_event);
      }
      cmd[0] = ipc_header(0x7, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x001000C0: {  // ReadPipeIfPossible (3dbrew "DSP:ReadPipeIfPossible",
                        // https://www.3dbrew.org/wiki/DSP:ReadPipeIfPossible)
      // Word 1 the channel, 2 the peer (0 = from DSP), 3 the size, a u16. At +0x100 the static
      // buffer descriptor (size << 14) | 2 and its address. Channel 2 returns the structure
      // addresses in the DSP Memory Region; what is queued is copied, at most the size.
      const uint32_t* buffer = cmd + 0x100 / 4;
      const uint32_t size = cmd[3] & 0xFFFF, addr = buffer[1];
      if (cmd[1] != 2 || cmd[2] != 0 || buffer[0] != ((size << 14) | 2))
        hle_stop("ReadPipeIfPossible channel %u peer %u size 0x%x descriptor 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[2]), unsigned(size), unsigned(buffer[0]));
      if (!guest_range_ok(addr, size))
        hle_stop("ReadPipeIfPossible buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
      if (!guest_range_writable(addr, size))   // the copy below would fault
        hle_stop("ReadPipeIfPossible buffer 0x%08x+0x%x: read-only memory", unsigned(addr),
                 unsigned(size));
      const uint32_t n = size < g_pipe_left ? size : g_pipe_left;
      const uint8_t* queued = reinterpret_cast<const uint8_t*>(kPipeAnswer);
      memcpy(reinterpret_cast<void*>(addr), queued + (sizeof kPipeAnswer - g_pipe_left), n);
      g_pipe_left -= n;
      cmd[0] = ipc_header(0x10, 2, 2);
      cmd[1] = 0;               // result
      cmd[2] = n;               // the actual read size
      cmd[3] = (n << 14) | 2;   // the static buffer descriptor and address (3dbrew "IPC")
      cmd[4] = addr;
      return;
    }
    case 0x00130082:    // FlushDataCache (3dbrew "DSP:FlushDataCache",
                        // https://www.3dbrew.org/wiki/DSP:FlushDataCache)
    case 0x00140082: {  // InvalidateDCache (3dbrew "DSP:InvalidateDCache",
                        // https://www.3dbrew.org/wiki/DSP:InvalidateDCache)
      // Word 1 the address, 2 the size, 3 "Value zero", 4 the KProcess handle; reply word 1 the
      // result. They call svcFlushProcessDataCache / svcInvalidateProcessDataCache on that
      // process. No data cache is modelled: the DSP here reads guest memory as it is, so there
      // is nothing to flush or invalidate. The pages require Flush's address to be within the
      // application GSP heap and Invalidate's within that heap or the DSP region.
      // This title's kernel release is 0x0234, so its LINEAR memory is 0x30000000-0x38000000
      // (docs/titles/msr.md sections 4 and 8; 3dbrew "Memory Management",
      // https://www.3dbrew.org/wiki/Memory_Management).
      // ASSUMPTION: every caller discards the result of either call, so any accepted range of
      // guest memory is answered 0 (Flush only in the linear heap, Invalidate anywhere in guest
      // memory); flips if a caller that reads the result is found.
      const bool flush = cmd[0] == 0x00130082;
      const uint32_t addr = cmd[1], size = cmd[2];
      constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;
      // guest_range_ok holds only inside one region we mapped, and the linear heap ends at
      // kLinearEnd, so a buffer that starts in it also ends in it.
      if (cmd[3] != 0 || cmd[4] != kHandleCurrentProcess || size == 0 ||
          !guest_range_ok(addr, size) || (flush && (addr < kLinearBase || addr >= kLinearEnd)))
        hle_stop("DSP %s 0x%08x+0x%x word 3 0x%x process 0x%08x",
                 flush ? "FlushDataCache" : "InvalidateDCache", unsigned(addr), unsigned(size),
                 unsigned(cmd[3]), unsigned(cmd[4]));
      cmd[0] = ipc_header(flush ? 0x13 : 0x14, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x000C0040: {  // ConvertProcessAddressFromDspDram
                        // (3dbrew "DSP:ConvertProcessAddressFromDspDram",
                        // https://www.3dbrew.org/wiki/DSP:ConvertProcessAddressFromDspDram)
      // Word 1 a DSP address; reply word 2 "Typically (inaddr<<1)+0x1FF40000". Only the two
      // 0x8000-byte areas of 3dbrew "DSP Memory Region" are answered: DSP 0x8000-0xBFFF
      // (0x1FF50000) and 0x18000-0x1BFFF (0x1FF70000).
      const uint32_t a = cmd[1];
      if (!g_loaded || !((a >= 0x8000 && a < 0xC000) || (a >= 0x18000 && a < 0x1C000)))
        hle_stop("ConvertProcessAddressFromDspDram 0x%08x", unsigned(a));
      cmd[0] = ipc_header(0xC, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = (a << 1) + 0x1FF40000;
      return;
    }
    case 0x00020040:  // RecvDataIsReady (3dbrew "DSP:RecvDataIsReady",
                      // https://www.3dbrew.org/wiki/DSP:RecvDataIsReady)
      // Word 1 the register number; reply word 2 "Reply Register Update Flag (0 = not ready,
      // 1 = ready)". Only register 0 and only while a sleep reply is pending.
      if (cmd[1] != 0) hle_stop("RecvDataIsReady register %u", unsigned(cmd[1]));
      if (!g_reply) hle_stop("RecvDataIsReady with no reply of the DSP to come");
      cmd[0] = ipc_header(2, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // ready
      return;
    case 0x00010040:  // RecvData (3dbrew "DSP:RecvData",
                      // https://www.3dbrew.org/wiki/DSP:RecvData)
      // Word 1 the register number; reply word 2 "u16, Register value". Only register 0 and only
      // while a sleep reply is pending; reading it clears the reply.
      if (cmd[1] != 0 || !g_reply) hle_stop("RecvData register %u", unsigned(cmd[1]));
      g_reply = false;
      cmd[0] = ipc_header(1, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // the sleep's answer
      return;
    case 0x001F0000:  // GetHeadphoneStatus (3dbrew "DSP:GetHeadphoneStatus",
                      // https://www.3dbrew.org/wiki/DSP:GetHeadphoneStatus)
      // Reply word 2, u8: 0 = not inserted, non-zero = inserted (the page).
      // ASSUMPTION: headphones are not modelled, so the DSP answers 0 (not inserted) for every
      // request; flips if a replay or a saved page shows the game needs another answer.
      cmd[0] = ipc_header(0x1F, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // not inserted
      return;
    default:
      hle_stop("service dsp::DSP command 0x%08x", unsigned(cmd[0]));
  }
}
