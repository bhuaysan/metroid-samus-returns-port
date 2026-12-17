// Kernel objects and the handles the game uses to name them.
#ifndef RUNTIME_HLE_HANDLES_H
#define RUNTIME_HLE_HANDLES_H

#include <stdint.h>

enum class ObjKind : uint8_t { arbiter, event, mutex, thread, session, memory_block, resource_limit, semaphore };

// One kernel object. Several handles may refer to the same object (DuplicateHandle);
// the object is deleted when its last handle is closed.
struct KObject {
  ObjKind kind;
  uint32_t refs = 0;   // open handles, threads waiting on it, and a thread its own until it exits
  uint32_t a = 0;      // meaning depends on kind: an event's reset type, a thread's ID, a memory block's size
  uint32_t b = 0;      // an event/thread signalled, a mutex's lock count, a semaphore's count, or
                       //   a memory block's mapped address (0 while unmapped)
  void* p = nullptr;   // a mutex's owner thread object, a thread's GuestThread (null once exited)
  uint32_t c = 0;      // a memory block: the permission the game must map it with, 3 RW or 1 R
  // handles.cpp's list of every live object, in the order they were made (a savestate's census).
  KObject* live_prev = nullptr;
  KObject* live_next = nullptr;
  uint32_t index = 0;     // its place in that list, as objects_number() last counted
  uint32_t counted = 0;   // the references a savestate's census found holders for
};

constexpr uint32_t kResultSuccess = 0;
// Returned for a handle that is not open or names an object of another kind (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC: result table, 0xD8E007F7; listed in docs/reference/SOURCES.md).
constexpr uint32_t kResultInvalidHandle = 0xD8E007F7;

// Two special-purpose values the kernel accepts in place of a real handle (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC: "special-purpose handles").
constexpr uint32_t kHandleCurrentThread = 0xFFFF8000;
constexpr uint32_t kHandleCurrentProcess = 0xFFFF8001;

KObject* object_new(ObjKind kind);                    // refs == 0 until a handle is opened
uint32_t handle_open(KObject* object);                // a new handle for it; never 0
KObject* handle_get_any(uint32_t handle);             // the object behind an open handle of any kind, or nullptr
KObject* handle_get(uint32_t handle, ObjKind kind);   // nullptr unless open AND of that kind
void object_retain(KObject* object);                  // +1 reference: keeps it alive, e.g. while a thread waits on it
void object_release(KObject* object);                 // -1; deletes the object at zero
bool handle_close(uint32_t handle);                   // false if the handle is not open
uint32_t handle_count(const KObject* object);         // how many open handles name it

// --- the savestate's side (state.h) ---------------------------------------------------------
// Every live object is on one list, oldest first. A save accounts for every reference: it numbers
// the objects (objects_number: index 0..n-1, counted = the open handles naming each), adds one
// for each reference another holder declares (object_account), and refuses unless every object's
// refs equals its count (objects_unaccounted). The handle table is read and written whole.
constexpr uint32_t kHandleSlots = 1024;
KObject* objects_first();                         // the oldest live object; then KObject::live_next
uint32_t objects_number();                        // number them and count the handles; returns n
void object_account(KObject* object);             // +1 counted; null is ignored
const KObject* objects_unaccounted();             // the first with refs != counted, or nullptr
const char* object_kind_name(ObjKind kind);
void handle_slot_get(uint32_t slot, uint32_t* handle, KObject** object);   // handle 0: free
uint32_t handle_next_get();
// A load: every live object is deleted and the table emptied, whatever their counts; the caller
// then makes the saved objects (object_new) and fills the table.
void objects_clear();
void handle_slot_set(uint32_t slot, uint32_t handle, KObject* object);   // no reference taken
void handle_next_set(uint32_t next);

#endif  // RUNTIME_HLE_HANDLES_H
