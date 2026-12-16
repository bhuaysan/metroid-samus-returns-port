// Declarations of every service-call handler, so that svc.cpp can build its table from
// svc_list.inc and a handler can live in any .cpp file of this directory.
// This header is internal to runtime/hle: add a line here whenever you add a handler.
#ifndef RUNTIME_HLE_SVC_HANDLERS_H
#define RUNTIME_HLE_SVC_HANDLERS_H

#include "../guest/guest.h"

// A handler stops the process with this when the game asks for something that has no
// implementation: an unknown operation, an unknown service, a full table. It prints
//   guest: STOP <what>
// and exits with code 3. Never return a made-up success instead.
[[noreturn]] void hle_stop(const char* format, ...) __attribute__((format(printf, 1, 2)));

void svc_exit_process(GuestCpu* cpu);          // 0x03
void svc_output_debug_string(GuestCpu* cpu);   // 0x3D

#endif  // RUNTIME_HLE_SVC_HANDLERS_H
