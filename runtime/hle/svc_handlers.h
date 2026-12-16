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
void svc_control_memory(GuestCpu* cpu);         // 0x01, svc_memory.cpp
void svc_map_memory_block(GuestCpu* cpu);       // 0x1F, svc_memory.cpp
void svc_close_handle(GuestCpu* cpu);           // 0x23, handles.cpp
void svc_get_process_id(GuestCpu* cpu);         // 0x35, svc_reslimit.cpp
void svc_get_resource_limit(GuestCpu* cpu);     // 0x38, svc_reslimit.cpp
void svc_get_resource_limit_current_values(GuestCpu* cpu);  // 0x3A, svc_reslimit.cpp

#endif  // RUNTIME_HLE_SVC_HANDLERS_H
