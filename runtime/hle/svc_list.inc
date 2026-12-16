// The 3DS kernel's service calls, by number.
//
//   SVC(number, Name, handler)   implemented: `void handler(GuestCpu* cpu)` exists
//   SVC_TODO(number, Name)       known name, no handler yet: the process stops and says so
//
// The names below are the 3dbrew SVC table: https://www.3dbrew.org/wiki/SVC (checked
// 2026-12-16 against the saved page listed in docs/reference/SOURCES.md).
SVC(0x01, ControlMemory, svc_control_memory)  // partial: commit and free, heap and linear; other actions stop
SVC_TODO(0x02, QueryMemory)
SVC(0x03, ExitProcess, svc_exit_process)  // done
SVC_TODO(0x04, GetProcessAffinityMask)
SVC_TODO(0x05, SetProcessAffinityMask)
SVC_TODO(0x06, GetProcessIdealProcessor)
SVC_TODO(0x07, SetProcessIdealProcessor)
SVC_TODO(0x08, CreateThread)
SVC_TODO(0x09, ExitThread)
SVC_TODO(0x0A, SleepThread)
SVC_TODO(0x0B, GetThreadPriority)
SVC_TODO(0x0C, SetThreadPriority)
SVC_TODO(0x0D, GetThreadAffinityMask)
SVC_TODO(0x0E, SetThreadAffinityMask)
SVC_TODO(0x0F, GetThreadIdealProcessor)
SVC_TODO(0x10, SetThreadIdealProcessor)
SVC_TODO(0x11, GetCurrentProcessorNumber)
SVC_TODO(0x12, Run)
SVC_TODO(0x13, CreateMutex)
SVC_TODO(0x14, ReleaseMutex)
SVC_TODO(0x15, CreateSemaphore)
SVC_TODO(0x16, ReleaseSemaphore)
SVC_TODO(0x17, CreateEvent)
SVC_TODO(0x18, SignalEvent)
SVC_TODO(0x19, ClearEvent)
SVC_TODO(0x1A, CreateTimer)
SVC_TODO(0x1B, SetTimer)
SVC_TODO(0x1C, CancelTimer)
SVC_TODO(0x1D, ClearTimer)
SVC_TODO(0x1E, CreateMemoryBlock)
SVC(0x1F, MapMemoryBlock, svc_map_memory_block)  // partial: mapped once, page-aligned in the shared-block area; other shapes stop
SVC_TODO(0x20, UnmapMemoryBlock)
SVC_TODO(0x21, CreateAddressArbiter)
SVC_TODO(0x22, ArbitrateAddress)
SVC(0x23, CloseHandle, svc_close_handle)  // partial: thread handles stop until threads are implemented
SVC_TODO(0x24, WaitSynchronization1)
SVC_TODO(0x25, WaitSynchronizationN)
SVC_TODO(0x26, SignalAndWait)
SVC_TODO(0x27, DuplicateHandle)
SVC_TODO(0x28, GetSystemTick)
SVC_TODO(0x29, GetHandleInfo)
SVC_TODO(0x2A, GetSystemInfo)
SVC_TODO(0x2B, GetProcessInfo)
SVC_TODO(0x2C, GetThreadInfo)
SVC_TODO(0x2D, ConnectToPort)
SVC_TODO(0x2E, SendSyncRequest1)
SVC_TODO(0x2F, SendSyncRequest2)
SVC_TODO(0x30, SendSyncRequest3)
SVC_TODO(0x31, SendSyncRequest4)
SVC_TODO(0x32, SendSyncRequest)
SVC_TODO(0x33, OpenProcess)
SVC_TODO(0x34, OpenThread)
SVC(0x35, GetProcessId, svc_get_process_id)  // partial: the current process only; its ID a constant
SVC_TODO(0x36, GetProcessIdOfThread)
SVC_TODO(0x37, GetThreadId)
SVC(0x38, GetResourceLimit, svc_get_resource_limit)  // partial: the current process only
SVC_TODO(0x39, GetResourceLimitLimitValues)
SVC(0x3A, GetResourceLimitCurrentValues, svc_get_resource_limit_current_values)  // partial: committed memory, current process only
SVC_TODO(0x3B, GetThreadContext)
SVC_TODO(0x3C, Break)
SVC(0x3D, OutputDebugString, svc_output_debug_string)  // done
