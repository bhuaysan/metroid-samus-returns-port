// Buffer objects, their stores and the vertex arrays.
#include <string.h>

#include "state.h"

namespace vkgl {
namespace {

// Stores given up by glBufferData, taken again once the submissions that read them have run.
std::vector<Store*> g_free;
constexpr size_t kKeep = 16;

Store* new_store(VkDeviceSize size) {
  for (size_t i = 0; i < g_free.size(); ++i) {
    Store* s = g_free[i];
    if (s->size == size && serial_done(s->used)) {
      g_free.erase(g_free.begin() + long(i));
      return s;
    }
  }
  Store* s = new Store;
  s->size = size, s->used = 0;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  if (dev.transform_feedback) usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT;
  s->buf = make_buffer(size + kUniformRange, usage, Mem::kUpload);
  return s;
}

GLuint* binding(Context& ctx, GLenum target, const char* call) {
  switch (target) {
    case GL_ARRAY_BUFFER: return &ctx.array_buffer;
    case GL_ELEMENT_ARRAY_BUFFER: return &vertex_array(ctx).elements;
    case GL_UNIFORM_BUFFER: return &ctx.uniform_buffer;
    case GL_TRANSFORM_FEEDBACK_BUFFER: return &ctx.tf_buffer;
    case GL_PIXEL_UNPACK_BUFFER: return &ctx.unpack_buffer;
    default: stop(call, "buffer target 0x%x", target);
  }
}

void bind_range(Context& ctx, GLenum target, GLuint index, GLuint buffer, GLintptr offset,
                GLsizeiptr size, const char* call) {
  if (buffer != 0 && objects.buffers.get(buffer) == nullptr) stop(call, "of an unknown buffer");
  if (target == GL_UNIFORM_BUFFER && index < kBindings) {
    ctx.ubo[index] = {buffer, offset, size};
    ctx.uniform_buffer = buffer;
  } else if (target == GL_TRANSFORM_FEEDBACK_BUFFER && index == 0) {
    ctx.tf[0] = {buffer, offset, size};
    ctx.tf_buffer = buffer;
  } else {
    stop(call, "target 0x%x index %u", target, index);
  }
}

uint32_t type_size(GLenum type) {
  switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT: return 2;
    case GL_FLOAT: return 4;
    default: return 0;
  }
}

}  // namespace

Buffer* bound_buffer(Context& ctx, GLenum target, const char* call) {
  const GLuint name = *binding(ctx, target, call);
  Buffer* b = objects.buffers.get(name);
  if (b == nullptr) stop(call, "with no buffer bound to target 0x%x", target);
  return b;
}

void destroy_store(Store* s) {
  if (s == nullptr) return;
  if (g_free.size() < kKeep) {
    g_free.push_back(s);
    return;
  }
  // Deferred: the open submission runs after every one that may read it.
  drop_buffer(&s->buf);
  delete s;
}

}  // namespace vkgl

using namespace vkgl;

void glGenBuffers(GLsizei n, GLuint* buffers) {
  for (GLsizei i = 0; i < n; ++i) buffers[i] = objects.buffers.add(new Buffer);
}

void glDeleteBuffers(GLsizei n, const GLuint* buffers) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    const GLuint name = buffers[i];
    Buffer* b = objects.buffers.get(name);
    if (b == nullptr) continue;
    for (GLuint* at : {&ctx.array_buffer, &ctx.uniform_buffer, &ctx.tf_buffer, &ctx.unpack_buffer,
                       &vertex_array(ctx).elements})
      if (*at == name) *at = 0;
    for (auto& a : vertex_array(ctx).attrib)
      if (a.buffer == name) a.buffer = 0;
    for (auto& r : ctx.ubo)
      if (r.buffer == name) r = {};
    if (ctx.tf[0].buffer == name) ctx.tf[0] = {};
    destroy_store(b->store);
    objects.buffers.remove(name);
    delete b;
  }
}

void glBindBuffer(GLenum target, GLuint buffer) {
  VKGL_CTX();
  if (buffer != 0 && objects.buffers.get(buffer) == nullptr)
    stop("glBindBuffer", "of a name glGenBuffers did not make");
  *binding(ctx, target, "glBindBuffer") = buffer;
}

void glBindBufferBase(GLenum target, GLuint index, GLuint buffer) {
  VKGL_CTX();
  bind_range(ctx, target, index, buffer, 0, 0, "glBindBufferBase");
}
void glBindBufferRange(GLenum target, GLuint index, GLuint buffer, GLintptr offset,
                       GLsizeiptr size) {
  VKGL_CTX();
  if (buffer != 0 &&
      (size <= 0 || offset < 0 ||
       (target == GL_UNIFORM_BUFFER &&
        offset % GLintptr(dev.props.limits.minUniformBufferOffsetAlignment) != 0)))
    return ctx.set_error(GL_INVALID_VALUE);
  bind_range(ctx, target, index, buffer, offset, size, "glBindBufferRange");
}

void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum) {
  VKGL_CTX();
  Buffer* b = bound_buffer(ctx, target, "glBufferData");
  if (size < 0) return ctx.set_error(GL_INVALID_VALUE);
  b->mapped = false;
  Store* s = b->store;
  if (s == nullptr || s->size != VkDeviceSize(size) || !serial_done(s->used)) {
    // Taken before the old one is given up, so that it is not the old one.
    Store* made = new_store(VkDeviceSize(size));
    destroy_store(s);
    b->store = made;
  }
  if (data != nullptr) memcpy(b->store->buf.mem.mapped, data, size_t(size));
}

void* glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
  VKGL_CTX();
  Buffer* b = bound_buffer(ctx, target, "glMapBufferRange");
  if (b->mapped) return ctx.set_error(GL_INVALID_OPERATION), nullptr;
  if (b->store == nullptr || offset < 0 || length <= 0 ||
      VkDeviceSize(offset) + VkDeviceSize(length) > b->store->size)
    return ctx.set_error(GL_INVALID_VALUE), nullptr;
  if (access & ~(GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                 GL_MAP_UNSYNCHRONIZED_BIT))
    stop("glMapBufferRange", "access 0x%x", access);
  if (!(access & GL_MAP_UNSYNCHRONIZED_BIT) && !serial_done(b->store->used))
    wait_serial(b->store->used);
  b->mapped = true;
  return b->store->buf.mem.mapped + offset;
}

GLboolean glUnmapBuffer(GLenum target) {
  VKGL_CTX();
  Buffer* b = bound_buffer(ctx, target, "glUnmapBuffer");
  if (!b->mapped) return ctx.set_error(GL_INVALID_OPERATION), GL_FALSE;
  b->mapped = false;  // the memory is host coherent: nothing to flush
  return GL_TRUE;
}

void glGetBufferParameteriv(GLenum target, GLenum pname, GLint* params) {
  VKGL_CTX();
  Buffer* b = bound_buffer(ctx, target, "glGetBufferParameteriv");
  if (pname != GL_BUFFER_SIZE) stop("glGetBufferParameteriv", "0x%x", pname);
  *params = b->store != nullptr ? GLint(b->store->size) : 0;
}

void glGenVertexArrays(GLsizei n, GLuint* arrays) {
  for (GLsizei i = 0; i < n; ++i) arrays[i] = objects.arrays.add(new VertexArray);
}
void glDeleteVertexArrays(GLsizei n, const GLuint* arrays) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    VertexArray* v = objects.arrays.get(arrays[i]);
    if (v == nullptr) continue;
    if (ctx.vao == arrays[i]) ctx.vao = 0;
    objects.arrays.remove(arrays[i]);
    delete v;
  }
}
void glBindVertexArray(GLuint array) {
  VKGL_CTX();
  if (array != 0 && objects.arrays.get(array) == nullptr)
    return ctx.set_error(GL_INVALID_OPERATION);
  ctx.vao = array;
}

void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized,
                           GLsizei stride, const void* pointer) {
  VKGL_CTX();
  if (index >= kAttribs || size < 1 || size > 4 || stride < 0)
    return ctx.set_error(GL_INVALID_VALUE);
  if (type_size(type) == 0) stop("glVertexAttribPointer", "type 0x%x", type);
  if (ctx.array_buffer == 0 && pointer != nullptr)
    stop("glVertexAttribPointer", "of client memory");
  Attrib& a = vertex_array(ctx).attrib[index];
  a.size = size, a.type = type, a.normalized = normalized != GL_FALSE, a.stride = stride;
  a.offset = reinterpret_cast<uintptr_t>(pointer), a.buffer = ctx.array_buffer;
}
void glEnableVertexAttribArray(GLuint index) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  vertex_array(ctx).attrib[index].enabled = true;
}
void glDisableVertexAttribArray(GLuint index) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  vertex_array(ctx).attrib[index].enabled = false;
}
void glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  float* v = ctx.attrib[index];
  v[0] = x, v[1] = y, v[2] = z, v[3] = w;
}
void glVertexAttrib4fv(GLuint index, const GLfloat* v) {
  glVertexAttrib4f(index, v[0], v[1], v[2], v[3]);
}

void glGetVertexAttribiv(GLuint index, GLenum pname, GLint* params) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  const Attrib& a = vertex_array(ctx).attrib[index];
  switch (pname) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED: *params = a.enabled; break;
    case GL_VERTEX_ATTRIB_ARRAY_SIZE: *params = a.size; break;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE: *params = GLint(a.type); break;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE: *params = a.stride; break;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: *params = a.normalized; break;
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: *params = GLint(a.buffer); break;
    default: stop("glGetVertexAttribiv", "0x%x", pname);
  }
}
void glGetVertexAttribfv(GLuint index, GLenum pname, GLfloat* params) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  if (pname == GL_CURRENT_VERTEX_ATTRIB) {
    memcpy(params, ctx.attrib[index], sizeof ctx.attrib[index]);
    return;
  }
  GLint v = 0;
  glGetVertexAttribiv(index, pname, &v);
  *params = GLfloat(v);
}
void glGetVertexAttribPointerv(GLuint index, GLenum pname, void** pointer) {
  VKGL_CTX();
  if (index >= kAttribs) return ctx.set_error(GL_INVALID_VALUE);
  if (pname != GL_VERTEX_ATTRIB_ARRAY_POINTER) stop("glGetVertexAttribPointerv", "0x%x", pname);
  *pointer = reinterpret_cast<void*>(vertex_array(ctx).attrib[index].offset);
}
