// svc 0x38 GetResourceLimit and 0x3A GetResourceLimitCurrentValues, and 0x35 GetProcessId.
// The arguments and their order are those of 3dbrew "SVC" (https://www.3dbrew.org/wiki/SVC); the
// registers follow from 3dbrew "Kernel ABI" (https://www.3dbrew.org/wiki/Kernel_ABI): inputs from
// r0 on in that order, outputs in consecutive registers after the result in r0.
#include "handles.h"

#include "svc_handlers.h"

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
