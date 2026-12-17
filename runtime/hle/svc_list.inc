// The 3DS kernel's service calls, by number.
//
//   SVC(number, Name, handler)   implemented: `void handler(GuestCpu* cpu)` exists
//   SVC_TODO(number, Name)       known name, no handler yet: the process stops and says so
//
// The names below are the 3dbrew SVC table: https://www.3dbrew.org/wiki/SVC (checked
// 2026-12-16 against the saved page listed in docs/reference/SOURCES.md).
SVC(0x01, ControlMemory, svc_control_memory)  // partial: commit and free, heap and linear; other actions stop
SVC(0x02, QueryMemory, svc_query_memory)  // done: mapped ranges, FREE elsewhere
SVC(0x03, ExitProcess, svc_exit_process)  // done
SVC_TODO(0x04, GetProcessAffinityMask)
SVC_TODO(0x05, SetProcessAffinityMask)
SVC_TODO(0x06, GetProcessIdealProcessor)
SVC_TODO(0x07, SetProcessIdealProcessor)
SVC(0x08, CreateThread, svc_create_thread)  // partial: processor -2, 0 and 1, priorities 0x18-0x3F, at most 16 threads; other shapes stop
SVC(0x09, ExitThread, svc_exit_thread)  // partial: a thread that holds a mutex stops; its object goes with the last handle
SVC(0x0A, SleepThread, svc_sleep_thread)  // partial: on the virtual clock; a time of 0 or less yields (ASSUMPTION in threads.cpp)
SVC_TODO(0x0B, GetThreadPriority)
SVC_TODO(0x0C, SetThreadPriority)
SVC_TODO(0x0D, GetThreadAffinityMask)
SVC_TODO(0x0E, SetThreadAffinityMask)
SVC_TODO(0x0F, GetThreadIdealProcessor)
SVC_TODO(0x10, SetThreadIdealProcessor)
SVC_TODO(0x11, GetCurrentProcessorNumber)
SVC_TODO(0x12, Run)
SVC(0x13, CreateMutex, svc_create_mutex)  // partial: initially unlocked only (r1 == 0); other values stop; r0 result, r1 handle out; game site and 3dbrew "SVC" in docs/titles/msr.md section 11
SVC(0x14, ReleaseMutex, svc_release_mutex)  // partial: one lock of the caller's (ASSUMPTION in svc_sync.cpp); the last wakes a waiter; a mutex not held stops
SVC_TODO(0x15, CreateSemaphore)
SVC_TODO(0x16, ReleaseSemaphore)
SVC(0x17, CreateEvent, svc_create_event)  // partial: ONESHOT and STICKY; PULSE stops (3dbrew "SVC" leaves it unknown for events)
SVC(0x18, SignalEvent, svc_signal_event)  // done
SVC(0x19, ClearEvent, svc_clear_event)  // done
SVC_TODO(0x1A, CreateTimer)
SVC_TODO(0x1B, SetTimer)
SVC_TODO(0x1C, CancelTimer)
SVC_TODO(0x1D, ClearTimer)
SVC_TODO(0x1E, CreateMemoryBlock)
SVC(0x1F, MapMemoryBlock, svc_map_memory_block)  // partial: mapped once, page-aligned in the shared-block area; other shapes stop
SVC_TODO(0x20, UnmapMemoryBlock)
SVC(0x21, CreateAddressArbiter, svc_create_address_arbiter)  // done
SVC(0x22, ArbitrateAddress, svc_arbitrate_address)  // partial: types 0, 1 and 2; the timeout types and an address outside guest memory stop
SVC(0x23, CloseHandle, svc_close_handle)  // partial: closing the last handle of a thread that has not exited stops
SVC(0x24, WaitSynchronization1, svc_wait_synchronization1)  // partial: events, threads, semaphores, mutexes, current-thread alias, timeouts on the virtual clock; current process and other kinds stop; game site and 3dbrew "Kernel ABI" row 0x24 in docs/titles/msr.md section 10
SVC(0x25, WaitSynchronizationN, svc_wait_synchronization_n)  // partial: events, threads, semaphores, mutexes, the current-thread alias, any-of, timeouts on the virtual clock; the current-process alias stops
SVC_TODO(0x26, SignalAndWait)
SVC(0x27, DuplicateHandle, svc_duplicate_handle)  // partial: any open handle and the current thread; the current process stops
SVC(0x28, GetSystemTick, svc_get_system_tick)  // done: the virtual clock, never host time
SVC_TODO(0x29, GetHandleInfo)
SVC_TODO(0x2A, GetSystemInfo)
SVC(0x2B, GetProcessInfo, svc_get_process_info)  // partial: current process, type 20 only; other handles and types stop
SVC_TODO(0x2C, GetThreadInfo)
SVC(0x2D, ConnectToPort, svc_connect_to_port)  // partial: only the global port srv:; every other name stops
SVC_TODO(0x2E, SendSyncRequest1)
SVC_TODO(0x2F, SendSyncRequest2)
SVC_TODO(0x30, SendSyncRequest3)
SVC_TODO(0x31, SendSyncRequest4)
SVC(0x32, SendSyncRequest, svc_send_sync_request)  // partial: only sessions of srv:
SVC_TODO(0x33, OpenProcess)
SVC_TODO(0x34, OpenThread)
SVC(0x35, GetProcessId, svc_get_process_id)  // partial: the current process only; its ID a constant
SVC_TODO(0x36, GetProcessIdOfThread)
SVC(0x37, GetThreadId, svc_get_thread_id)  // partial: open thread handles and the current-thread alias; r1 in handle, r1 out ID; invalid and other kinds return kResultInvalidHandle; game site and 3dbrew "SVC" in docs/titles/msr.md section 10
SVC(0x38, GetResourceLimit, svc_get_resource_limit)  // partial: the current process only
SVC_TODO(0x39, GetResourceLimitLimitValues)
SVC(0x3A, GetResourceLimitCurrentValues, svc_get_resource_limit_current_values)  // partial: committed memory, current process only
SVC_TODO(0x3B, GetThreadContext)
SVC_TODO(0x3C, Break)
SVC(0x3D, OutputDebugString, svc_output_debug_string)  // done
