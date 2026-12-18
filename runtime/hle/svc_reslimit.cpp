// svc 0x2B GetProcessInfo, 0x35 GetProcessId, 0x37 GetThreadId, 0x38 GetResourceLimit and
// 0x3A GetResourceLimitCurrentValues.
// The arguments and their order are those of 3dbrew "SVC" (https://www.3dbrew.org/wiki/SVC); the
// registers follow from 3dbrew "Kernel ABI" (https://www.3dbrew.org/wiki/Kernel_ABI): inputs from
// r0 on in that order, outputs in consecutive registers after the result in r0. GetThreadId has
// no Kernel ABI row; its registers are the game site's (docs/titles/msr.md, section 10).
#include "handles.h"

#include "svc_handlers.h"
#include "threads.h"

// svc 0x2B GetProcessInfo. In: r0 unused, r1 process handle, r2 ProcessInfoType.
// Out: r0 result, r1 value low word, r2 value high word. Only the current process alias and
// type 20 are implemented; any other handle or type stops by name.
void svc_get_process_info(GuestCpu* cpu) {
  if (cpu->r[1] != kHandleCurrentProcess) {
    hle_stop("GetProcessInfo handle 0x%08x", unsigned(cpu->r[1]));
  }
  if (cpu->r[2] != 20) {
    hle_stop("GetProcessInfo type %u", unsigned(cpu->r[2]));
  }
  // Type 20 returns 0x20000000 - <LINEAR virtual-memory base> in the low word (3dbrew "SVC",
  // section GetProcessInfo). This title asks for kernel release 0x0234, so its LINEAR base is
  // 0x30000000 (3dbrew "Memory Management"; docs/titles/msr.md, sections 4 and 8), giving the
  // offset 0x20000000 - 0x30000000 = 0xF0000000.
  // ASSUMPTION: the 32-bit offset is zero-extended to the 64-bit output, so the high word is 0;
  // flips if a saved page or device observation shows otherwise.
  cpu->r[0] = kResultSuccess;
  cpu->r[1] = 0xF0000000u;
  cpu->r[2] = 0;
}

// svc 0x35 GetProcessId. In: r1 process handle. Out: r0 result, r1 the process ID.
// Only the current process is accepted; any other handle stops by name.
// ASSUMPTION: the ID's value changes nothing the game does; flips if a caller compares it or
// passes it to a service that answers by it.
void svc_get_process_id(GuestCpu* cpu) {
  if (cpu->r[1] != kHandleCurrentProcess) {
    hle_stop("GetProcessId for process handle 0x%08x", unsigned(cpu->r[1]));
  }
  constexpr uint32_t kProcessIdSelf = 0x28;   // the ASSUMPTION above: any ID would do
  cpu->r[1] = kProcessIdSelf;
  cpu->r[0] = kResultSuccess;
}

// svc 0x37 GetThreadId. In: r1 thread handle (an open KThread handle or 0xFFFF8000). Out: r0
// result, r1 the thread ID. 3dbrew "SVC" lists GetThreadId(u32* threadId, Handle thread), but
// the saved Kernel ABI page has no 0x37 row; the game's only site saves r0 itself, passes the
// thread handle in r1 and stores the returned r1 into the saved r0 (docs/titles/msr.md, section
// 10). r0 is not read as a handle and no memory is written through it.
// ASSUMPTION: the game only stores and passes the thread ID; any stable unique non-zero value works; flips if a saved page gives its format or the game compares it.
void svc_get_thread_id(GuestCpu* cpu) {
  const uint32_t handle = cpu->r[1];
  KObject* thread = handle == kHandleCurrentThread ? thread_current() : handle_get(handle, ObjKind::thread);
  if (thread == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  cpu->r[1] = thread->a;
  cpu->r[0] = kResultSuccess;
}

// svc 0x38 GetResourceLimit. In: r1 process handle. Out: r0 result, r1 handle.
void svc_get_resource_limit(GuestCpu* cpu) {
  if (cpu->r[1] != kHandleCurrentProcess) {
    hle_stop("GetResourceLimit for process handle 0x%08x", unsigned(cpu->r[1]));
  }
  cpu->r[1] = handle_open(object_new(ObjKind::resource_limit));
  cpu->r[0] = kResultSuccess;
}

// svc 0x3A GetResourceLimitCurrentValues.
// In: r0 pointer to `count` 64-bit outputs, r1 resource-limit handle,
//     r2 pointer to `count` 32-bit limit names, r3 count. Out: r0 result.
void svc_get_resource_limit_current_values(GuestCpu* cpu) {
  KObject* limit = handle_get(cpu->r[1], ObjKind::resource_limit);
  if (limit == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  const uint32_t count = cpu->r[3];
  if (count == 0 || count > 16) {
    hle_stop("GetResourceLimitCurrentValues count %u", unsigned(count));
  }
  // The exact error code for a bad pointer is not on the saved SVC page; any value with bit 31
  // set is a failure. Nothing is written.
  if (!guest_range_ok(cpu->r[2], 4 * count) || !guest_range_ok(cpu->r[0], 8 * count)) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  // A write into read-only memory would fault in the handler; stop by name instead.
  if (!guest_range_writable(cpu->r[0], 8 * count))
    hle_stop("GetResourceLimitCurrentValues values at 0x%08x: read-only memory", unsigned(cpu->r[0]));
  const uint32_t* names = reinterpret_cast<const uint32_t*>(cpu->r[2]);
  uint64_t* values = reinterpret_cast<uint64_t*>(cpu->r[0]);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t name = names[i];
    // ASSUMPTION: limit name 1 is the committed-memory count; flips if the game asks for another
    // resource name.
    if (name != 1) {
      hle_stop("GetResourceLimitCurrentValues name %u", unsigned(name));
    }
    values[i] = guest_commit_total();
  }
  cpu->r[0] = kResultSuccess;
}
