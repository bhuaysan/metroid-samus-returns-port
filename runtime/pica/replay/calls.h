// The draws' GL calls, made at once or recorded and made later back to back. A Log that is off
// makes each call when it is asked, exactly as the code made it before: the same GL calls in the
// same order. A Log that is on appends each call and its arguments, by value, to a list; run()
// makes them all in the order they were asked and empties the list. The caller keeps GL's order:
// whatever it does in GL itself while calls are listed may not change what a listed call reads or
// is read by one (the flush points).
#pragma once

#include <stdint.h>

namespace calls {

class Log {
 public:
  Log() = default;
  Log(const Log&) = delete;
  Log& operator=(const Log&) = delete;
  ~Log();

  bool on() const { return on_; }
  // Off: every call below is made when it is asked. Turned off with calls listed, they stay
  // listed for run().
  void set_on(bool on) { on_ = on; }
  // Calls listed, and draw calls among them.
  bool empty() const { return n_ == 0; }
  uint32_t draws() const { return draws_; }

  // Makes every listed call in order and empties the list; the number of draw calls made.
  uint32_t run();

  // The GL calls of the same names (GLES 3.2), the enums and names as GL's.
  void enable(uint32_t cap);
  void disable(uint32_t cap);
  void enablei(uint32_t cap, uint32_t index);
  void disablei(uint32_t cap, uint32_t index);
  void viewport(int32_t x, int32_t y, int32_t w, int32_t h);
  void front_face(uint32_t mode);
  void cull_face(uint32_t mode);
  void depth_func(uint32_t func);
  void depth_mask(bool on);
  void colour_mask(bool r, bool g, bool b, bool a);
  void colour_maski(uint32_t index, bool r, bool g, bool b, bool a);
  void blend_func_separate(uint32_t src_rgb, uint32_t dst_rgb, uint32_t src_a, uint32_t dst_a);
  void blend_equation_separate(uint32_t rgb, uint32_t alpha);
  void blend_colour(const float c[4]);
  void use_program(uint32_t program);
  void bind_program_pipeline(uint32_t pipeline);
  // glProgramUniform{4fv,1i,2f,1f,1fv}: `words` 32-bit values from `value`, copied when listed.
  enum Uniform : uint32_t { kVec4, kInt, kVec2, kFloat, kFloats };
  void program_uniform(Uniform kind, uint32_t program, int32_t loc, uint32_t count,
                       const void* value, uint32_t words);
  void active_texture(uint32_t unit);
  void bind_texture(uint32_t target, uint32_t texture);
  void bind_sampler(uint32_t unit, uint32_t sampler);
  void sampler_parameteri(uint32_t sampler, uint32_t pname, int32_t value);
  void sampler_parameterf(uint32_t sampler, uint32_t pname, float value);
  void sampler_parameterfv(uint32_t sampler, uint32_t pname, const float value[4]);
  void bind_buffer(uint32_t target, uint32_t buffer);
  void bind_buffer_range(uint32_t target, uint32_t index, uint32_t buffer, uint32_t offset,
                         uint32_t size);
  void vertex_attrib4fv(uint32_t index, const float v[4]);
  void vertex_attrib_pointer(uint32_t index, int32_t size, uint32_t type, int32_t stride,
                             uint32_t offset);
  void enable_vertex_attrib_array(uint32_t index);
  void disable_vertex_attrib_array(uint32_t index);
  // The draws: indices at byte `offset` of the bound element array buffer.
  void draw_range_elements(uint32_t mode, uint32_t start, uint32_t end, int32_t count,
                           uint32_t type, uint32_t offset);
  void draw_elements_instanced(uint32_t mode, int32_t count, uint32_t type, uint32_t offset,
                               int32_t instances);
  // A draw whose calls are not known yet when it is listed: `hole(id)` lists one draw that
  // run() makes, at its place in the list, by calling the handler set_hole() named with `id`;
  // the handler makes its GL calls at once. Off, the handler is called at once. The handler must
  // not list or run calls of this Log.
  using Hole = void (*)(void* self, uint32_t id);
  void set_hole(Hole handler, void* self) { hole_ = handler, hole_self_ = self; }
  void hole(uint32_t id);

 private:
  // Each call: its op, then its arguments, one word each (a float's bits), then a uniform's values.
  uint32_t* put(uint32_t words);
  bool on_ = false;
  uint32_t* w_ = nullptr;
  uint32_t n_ = 0, cap_ = 0, draws_ = 0;
  Hole hole_ = nullptr;
  void* hole_self_ = nullptr;
};

// A Log that is never on: the calls made at once.
Log& direct();

}  // namespace calls
