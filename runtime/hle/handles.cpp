// The handle table. Handle values are a rising counter, so a value is never handed out twice
// and a stale handle can never silently name a newer object.
#include "handles.h"

#include "svc_handlers.h"

namespace {

struct Entry {
  uint32_t handle;    // 0: the entry is free
  KObject* object;
};

Entry kTable[kHandleSlots];
uint32_t kNext = 0x00010000u;
KObject* g_live_first = nullptr;   // the list of live objects (KObject::live_prev, live_next)
KObject* g_live_last = nullptr;

Entry* find(uint32_t handle) {
  for (Entry& e : kTable)
    if (e.handle == handle) return &e;
  return nullptr;
}

}  // namespace

KObject* object_new(ObjKind kind) {
  KObject* o = new KObject{kind, 0, 0, 0, nullptr};
  o->live_prev = g_live_last;
  (g_live_last != nullptr ? g_live_last->live_next : g_live_first) = o;
  g_live_last = o;
  return o;
}

namespace {
void object_delete(KObject* o) {
  (o->live_prev != nullptr ? o->live_prev->live_next : g_live_first) = o->live_next;
  (o->live_next != nullptr ? o->live_next->live_prev : g_live_last) = o->live_prev;
  delete o;
}
}  // namespace

uint32_t handle_open(KObject* object) {
  for (Entry& e : kTable) {
    if (e.handle != 0) continue;
    e.handle = kNext++;
    e.object = object;
    ++object->refs;
    return e.handle;
  }
  hle_stop("handle table full");
}

KObject* handle_get_any(uint32_t handle) {
  if (handle == 0) return nullptr;
  const Entry* e = find(handle);
  if (e == nullptr) return nullptr;
  return e->object;
}

KObject* handle_get(uint32_t handle, ObjKind kind) {
  KObject* object = handle_get_any(handle);
  if (object == nullptr || object->kind != kind) return nullptr;
  return object;
}

void object_retain(KObject* object) {
  ++object->refs;
}

// The one place an object is deleted: when its last reference (handle or wait) goes.
void object_release(KObject* object) {
  if (--object->refs == 0) object_delete(object);
}

bool handle_close(uint32_t handle) {
  if (handle == 0) return false;
  Entry* e = find(handle);
  if (e == nullptr) return false;
  KObject* object = e->object;
  e->handle = 0;
  e->object = nullptr;
  object_release(object);
  return true;
}

uint32_t handle_count(const KObject* object) {
  uint32_t n = 0;
  for (const Entry& e : kTable) n += e.handle != 0 && e.object == object;
  return n;
}

// svc 0x23 CloseHandle. In: r0 handle. Out: r0 result (3dbrew "SVC" and, for the registers,
// "Kernel ABI", https://www.3dbrew.org/wiki/Kernel_ABI). Thread objects need thread state, which this module does not
// own yet: closing one stops by name rather than ending a thread by accident.
void svc_close_handle(GuestCpu* cpu) {
  const uint32_t handle = cpu->r[0];
  if (const KObject* object = handle_get_any(handle);
      object != nullptr && object->kind == ObjKind::thread) {
    hle_stop("CloseHandle of a thread handle 0x%08x", unsigned(handle));
  }
  cpu->r[0] = handle_close(handle) ? kResultSuccess : kResultInvalidHandle;
}

KObject* objects_first() { return g_live_first; }

uint32_t objects_number() {
  uint32_t n = 0;
  for (KObject* o = g_live_first; o != nullptr; o = o->live_next) {
    o->index = n++;
    o->counted = 0;
  }
  for (const Entry& e : kTable)
    if (e.handle != 0) ++e.object->counted;
  return n;
}

void object_account(KObject* object) {
  if (object != nullptr) ++object->counted;
}

const KObject* objects_unaccounted() {
  for (const KObject* o = g_live_first; o != nullptr; o = o->live_next)
    if (o->refs != o->counted) return o;
  return nullptr;
}

const char* object_kind_name(ObjKind kind) {
  static const char* const kNames[] = {"arbiter", "event",          "mutex", "thread", "session",
                                       "memory block", "resource limit", "semaphore"};
  return unsigned(kind) < sizeof kNames / sizeof kNames[0] ? kNames[unsigned(kind)] : "unknown";
}

void handle_slot_get(uint32_t slot, uint32_t* handle, KObject** object) {
  *handle = kTable[slot].handle;
  *object = kTable[slot].object;
}

uint32_t handle_next_get() { return kNext; }

void objects_clear() {
  while (g_live_first != nullptr) object_delete(g_live_first);
  for (Entry& e : kTable) e = Entry{0, nullptr};
}

void handle_slot_set(uint32_t slot, uint32_t handle, KObject* object) {
  kTable[slot] = Entry{handle, object};
}

void handle_next_set(uint32_t next) { kNext = next; }
