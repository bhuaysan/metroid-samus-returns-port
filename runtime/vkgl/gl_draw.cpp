// The draws: pipelines, descriptor sets, uniforms into the ring, the command buffer's bound state,
// occlusion queries and transform feedback. The common path of a draw allocates nothing, looks no
// name up by its string and writes no descriptor.
#include <time.h>
#include <string.h>

#include <algorithm>

#include <unordered_map>

#include "pipelines.h"
#include "state.h"
#include "trace.h"

namespace vkgl {

static_assert(kPipelineAttribs == kAttribs && kPipelineColours == kColours);

namespace {

template <class T>
struct Bytes {
  size_t operator()(const T& k) const { return size_t(fnv(&k, sizeof k)); }
  bool operator()(const T& a, const T& b) const { return memcmp(&a, &b, sizeof a) == 0; }
};

struct SetKey {
  uint64_t view[kMaxSamplers];  // twice the image's id, plus one for its stencil
  uint64_t sampler[kMaxSamplers];
};

// A vertex and a fragment stage that draw together.
struct Linkage {
  uint64_t vs_id, fs_id;
  uint64_t vs_hash, fs_hash;  // of the stages' GLSL (PipelineId)
  VkShaderModule fragment = VK_NULL_HANDLE, capture = VK_NULL_HANDLE;
  std::unordered_map<Key, VkPipeline, Bytes<Key>, Bytes<Key>> pipelines;
  Key last;
  VkPipeline last_pipeline = VK_NULL_HANDLE;
  SetKey last_key = {};  // of the last draw's textures, and their descriptor set
  VkDescriptorSet last_set = VK_NULL_HANDLE;
};
struct LinkKey {
  uint64_t vs_id, fs_id;
};
std::unordered_map<LinkKey, Linkage*, Bytes<LinkKey>, Bytes<LinkKey>> g_linkages;
Linkage* g_linkage = nullptr;  // the last draw's

struct SetEntry {
  VkDescriptorSet set;
  VkDescriptorPool pool;
};
std::unordered_map<SetKey, SetEntry, Bytes<SetKey>, Bytes<SetKey>> g_sets;

// What the open command buffer has bound and set.
struct Bound {
  bool valid = false;
  VkPipeline pipeline;
  VkDescriptorSet set[2];
  uint32_t offsets[3];
  VkViewport viewport;
  VkRect2D scissor;
  VkCullModeFlags cull;
  VkFrontFace front;
  VkBool32 depth_test, depth_write, discard, stencil_test;
  // Set while the stencil test is on; stencil_set: they have been in this command buffer.
  bool stencil_set;
  uint32_t stencil[7];  // fail, zfail, zpass, compare op, compare mask, write mask, reference
  VkCompareOp depth_op;
  VkPrimitiveTopology topology;
  float blend[4];
  uint32_t buffers;
  VkBuffer vertex[kAttribs];
  VkDeviceSize vertex_at[kAttribs], stride[kAttribs];
  VkBuffer index;
  VkDeviceSize index_at;
  VkIndexType index_type;
} g_bound;

Image* g_dummy = nullptr;  // 1x1, (0, 0, 0, 1): what an incomplete texture samples as
SamplerState g_nearest;
VkSampler g_nearest_made[2];

struct {
  VkQueryPool pool;
  uint32_t index;
  bool open;
} g_segment;

VkShaderModule make_module(const std::vector<uint32_t>& spirv) {
  VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = spirv.size() * 4, ci.pCode = spirv.data();
  VkShaderModule m;
  check(vk.vkCreateShaderModule(dev.device, &ci, nullptr, &m), "vkCreateShaderModule");
  return m;
}

Linkage* linkage_of(Program* v, Program* f) {
  if (g_linkage != nullptr && g_linkage->vs_id == v->id && g_linkage->fs_id == f->id)
    return g_linkage;
  const auto found = g_linkages.find({v->id, f->id});
  if (found != g_linkages.end()) return g_linkage = found->second;
  std::vector<uint32_t> spirv;
  std::string log;
  if (!join(v->stage[0].module, f->stage[1].module, &spirv, &log))
    stop("glDraw", "with stages that do not join: %s", log.c_str());
  Linkage* l = new Linkage;
  l->vs_id = v->id, l->fs_id = f->id;
  const std::string &vg = v->stage[0].module.source, &fg = f->stage[1].module.source;
  l->vs_hash = fnv(vg.data(), vg.size()), l->fs_hash = fnv(fg.data(), fg.size());
  l->fragment = make_module(spirv);
  if (v->stage[0].handle == VK_NULL_HANDLE)
    v->stage[0].handle = make_module(v->stage[0].module.spirv);
  v->drawn = f->drawn = true;
  g_linkages.emplace(LinkKey{v->id, f->id}, l);
  return g_linkage = l;
}

VkFormat vertex_format(GLenum type, GLint size, bool normalized) {
  static const VkFormat kByte[4][2] = {{VK_FORMAT_R8_SSCALED, VK_FORMAT_R8_SNORM},
                                       {VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8_SNORM},
                                       {VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R8G8B8_SNORM},
                                       {VK_FORMAT_R8G8B8A8_SSCALED, VK_FORMAT_R8G8B8A8_SNORM}};
  static const VkFormat kUByte[4][2] = {{VK_FORMAT_R8_USCALED, VK_FORMAT_R8_UNORM},
                                        {VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8_UNORM},
                                        {VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8_UNORM},
                                        {VK_FORMAT_R8G8B8A8_USCALED, VK_FORMAT_R8G8B8A8_UNORM}};
  static const VkFormat kShort[4][2] = {
      {VK_FORMAT_R16_SSCALED, VK_FORMAT_R16_SNORM},
      {VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16_SNORM},
      {VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16_SNORM},
      {VK_FORMAT_R16G16B16A16_SSCALED, VK_FORMAT_R16G16B16A16_SNORM}};
  static const VkFormat kUShort[4][2] = {
      {VK_FORMAT_R16_USCALED, VK_FORMAT_R16_UNORM},
      {VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16_UNORM},
      {VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16_UNORM},
      {VK_FORMAT_R16G16B16A16_USCALED, VK_FORMAT_R16G16B16A16_UNORM}};
  static const VkFormat kFloat[4] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
                                     VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
  switch (type) {
    case GL_BYTE: return kByte[size - 1][normalized];
    case GL_UNSIGNED_BYTE: return kUByte[size - 1][normalized];
    case GL_SHORT: return kShort[size - 1][normalized];
    case GL_UNSIGNED_SHORT: return kUShort[size - 1][normalized];
    default: return kFloat[size - 1];
  }
}

void check_vertex_format(VkFormat f) {
  static uint8_t known[256];  // 1 usable
  if (known[uint32_t(f) & 255]) return;
  VkFormatProperties p;
  vk.vkGetPhysicalDeviceFormatProperties(dev.physical, f, &p);
  if (!(p.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))
    stop("glDraw", "with vertex format %d, which the device cannot fetch", int(f));
  known[uint32_t(f) & 255] = 1;
}

uint32_t factor(GLenum f) {
  switch (f) {
    case GL_ZERO: return VK_BLEND_FACTOR_ZERO;
    case GL_ONE: return VK_BLEND_FACTOR_ONE;
    case GL_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case GL_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case GL_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case GL_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case GL_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    default: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
  }
}
uint32_t equation(GLenum e) {
  switch (e) {
    case GL_FUNC_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case GL_FUNC_REVERSE_SUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case GL_MIN: return VK_BLEND_OP_MIN;
    case GL_MAX: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
  }
}

}  // namespace

VkPipeline make_pipeline(VkShaderModule vertex, VkShaderModule fragment,
                         const std::vector<Variable>& inputs, const Key& k, VkResult* result,
                         PipelineHow* how) {
  VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fragment;
  stages[0].pName = stages[1].pName = "main";

  VkVertexInputBindingDescription bindings[kAttribs] = {};
  VkVertexInputAttributeDescription attributes[kAttribs] = {};
  const uint32_t n = uint32_t(inputs.size());
  for (uint32_t i = 0; i < n; ++i) {
    bindings[i] = {i, 0, VK_VERTEX_INPUT_RATE_VERTEX};
    attributes[i] = {inputs[i].location, i, VkFormat(k.format[i]), 0};
  }
  VkPipelineVertexInputStateCreateInfo vi = {
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vi.vertexBindingDescriptionCount = n, vi.pVertexBindingDescriptions = bindings;
  vi.vertexAttributeDescriptionCount = n, vi.pVertexAttributeDescriptions = attributes;
  VkPipelineInputAssemblyStateCreateInfo ia = {
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VkPrimitiveTopology(k.topology);
  VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vs.viewportCount = vs.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs = {
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL, rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms = {
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds = {
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState blend[kColours] = {};
  VkFormat formats[kColours] = {};
  for (uint32_t i = 0; i < k.colours; ++i) {
    formats[i] = VkFormat(k.colour[i]);
    VkPipelineColorBlendAttachmentState& a = blend[i];
    a.colorWriteMask = VkColorComponentFlags(k.masks >> (4 * i) & 15);
    a.blendEnable = k.blend_on >> i & 1;
    a.srcColorBlendFactor = VkBlendFactor(k.blend & 15);
    a.dstColorBlendFactor = VkBlendFactor(k.blend >> 4 & 15);
    a.srcAlphaBlendFactor = VkBlendFactor(k.blend >> 8 & 15);
    a.dstAlphaBlendFactor = VkBlendFactor(k.blend >> 12 & 15);
    a.colorBlendOp = VkBlendOp(k.blend >> 16 & 7);
    a.alphaBlendOp = VkBlendOp(k.blend >> 19 & 7);
  }
  VkPipelineColorBlendStateCreateInfo cb = {
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = k.colours, cb.pAttachments = blend;
  const VkDynamicState dynamic[] = {
      VK_DYNAMIC_STATE_VIEWPORT,           VK_DYNAMIC_STATE_SCISSOR,
      VK_DYNAMIC_STATE_CULL_MODE,          VK_DYNAMIC_STATE_FRONT_FACE,
      VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,  VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
      VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,   VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
      VK_DYNAMIC_STATE_BLEND_CONSTANTS,    VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE,
      VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
      VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
      VK_DYNAMIC_STATE_STENCIL_REFERENCE,  VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE};
  VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  // The stride (the last) only with vertex inputs: without, no draw binds buffers to set it.
  dy.dynamicStateCount = sizeof dynamic / sizeof *dynamic - (n == 0 ? 1 : 0);
  dy.pDynamicStates = dynamic;
  VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  ri.colorAttachmentCount = k.colours, ri.pColorAttachmentFormats = formats;
  ri.depthAttachmentFormat = ri.stencilAttachmentFormat = VkFormat(k.depth);
  VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.pNext = &ri;
  ci.stageCount = 2, ci.pStages = stages;
  ci.pVertexInputState = &vi, ci.pInputAssemblyState = &ia, ci.pViewportState = &vs;
  ci.pRasterizationState = &rs, ci.pMultisampleState = &ms, ci.pDepthStencilState = &ds;
  ci.pColorBlendState = &cb, ci.pDynamicState = &dy;
  ci.layout = dev.layout;
  VkPipeline p = VK_NULL_HANDLE;
  VkPipelineCreationFeedbackCreateInfo feedback = {
      VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
  if (how != nullptr) {
    feedback.pPipelineCreationFeedback = &how->all;
    feedback.pipelineStageCreationFeedbackCount = 2;
    feedback.pPipelineStageCreationFeedbacks = how->stage;
    ri.pNext = &feedback;
    ci.flags = how->flags;
  }
  *result = vk.vkCreateGraphicsPipelines(dev.device, how != nullptr ? how->cache : dev.cache, 1,
                                         &ci, nullptr, &p);
  if (*result != VK_SUCCESS) return VK_NULL_HANDLE;
  if (how == nullptr) count_pipeline();
  return p;
}

namespace {

// The draw's pipeline: the one made ahead or by an earlier draw, else made now, or, where the
// draw may be recorded before it (`may_wait`), handed to the threads: then *later.
VkPipeline pipeline_of(const Linkage& l, const Program& v, const Program& f, const Key& k,
                       bool may_wait, PipelineJob** later) {
  PipelineId id = {l.vs_hash, l.fs_hash, k};
  if (k.capture) id.vertex = fnv(v.capture.data(), v.capture.size() * 4);
  VkPipeline p = VK_NULL_HANDLE;
  if (pipeline_take(id, &p, later)) return p;
  // One that a thread is making for an earlier draw: this draw is recorded before it as that one
  // was, or waits for it where it may not be.
  if (*later != nullptr) {
    if (may_wait) return VK_NULL_HANDLE;
    p = pipeline_wait(*later);
    *later = nullptr;
    return p;
  }
  if (may_wait && pipeline_may_wait()) {
    *later = pipeline_later(id, v.stage[0].handle, l.fragment, v.stage[0].module.inputs,
                            v.stage[0].module.source, f.stage[1].module.source);
    ++g_stats.pipelines;
    return VK_NULL_HANDLE;
  }
  timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  VkResult result;
  p = make_pipeline(k.capture ? l.capture : v.stage[0].handle, l.fragment,
                    v.stage[0].module.inputs, k, &result);
  check(result, "vkCreateGraphicsPipelines");
  clock_gettime(CLOCK_MONOTONIC, &t1);
  pipeline_made(id, p, uint64_t((t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec)),
                v.stage[0].module.source, f.stage[1].module.source);
  ++g_stats.pipelines;
  return p;
}

void make_dummy() {
  g_dummy = make_image(VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1);
  const Span at = stage(4, 4);
  const uint8_t black[4] = {0, 0, 0, 255};
  memcpy(at.data, black, 4);
  const VkCommandBuffer c = pre_cmd();
  transition(c, g_dummy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_WRITE_BIT, true);
  VkBufferImageCopy copy = {};
  copy.bufferOffset = at.offset;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {1, 1, 1};
  vk.vkCmdCopyBufferToImage(c, at.buffer, g_dummy->handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                            &copy);
  transition(c, g_dummy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, false);
}

// GL's completeness (OpenGL ES 3.2, "Texture Completeness") for the images and filters here.
bool complete(const Texture& t, const SamplerState& s, bool mipmapped) {
  const Image* im = t.image;
  if (im == nullptr) return false;
  if (mipmapped) {
    uint32_t most = 0;
    while ((im->width >> (most + 1)) != 0 || (im->height >> (most + 1)) != 0) ++most;
    if (t.max_level >= 0 && uint32_t(t.max_level) < most) most = uint32_t(t.max_level);
    if (im->levels <= most) return false;
  }
  const bool nearest =
      s.mag == GL_NEAREST && (s.min == GL_NEAREST || s.min == GL_NEAREST_MIPMAP_NEAREST);
  if (is_depth(im->format) && !nearest) return false;  // no comparing sampler exists here
  return true;
}

struct Sampled {
  Image* image;
  VkImageView view;
  VkSampler sampler;
  uint64_t id;
};

// What each sampler of the fragment stage reads.
uint32_t gather(Context& ctx, const Program& f, const Target& t, Sampled out[kMaxSamplers]) {
  const std::vector<vkgl::Sampler>& samplers = f.stage[1].module.samplers;
  uint32_t used = 0;
  for (const vkgl::Sampler& s : samplers) {
    if (s.binding >= kMaxSamplers) stop("glDraw", "with a sampler at binding %u", s.binding);
    used |= 1u << s.binding;
    const GLint unit = f.unit[s.binding];
    Texture* tex = objects.textures.get(ctx.texture[unit]);
    SamplerObject* object = objects.samplers.get(ctx.sampler[unit]);
    const bool integer = s.type == GL_UNSIGNED_INT_SAMPLER_2D;
    if (s.type != GL_SAMPLER_2D && !integer) stop("glDraw", "with a sampler of type 0x%x", s.type);
    bool ok = tex != nullptr && tex->image != nullptr;
    bool mipmapped = false;
    if (ok) {
      const SamplerState& state = object != nullptr ? object->state : tex->own;
      mipmapped = state.min != GL_NEAREST && state.min != GL_LINEAR;
      ok = complete(*tex, state, mipmapped);
    }
    Sampled& o = out[s.binding];
    if (!ok) {
      if (integer) stop("glDraw", "with an incomplete integer texture");
      if (g_dummy == nullptr) make_dummy();
      o = {g_dummy, g_dummy->sample, sampler_for(g_nearest, false, g_nearest_made, "glDraw"),
           0};
      continue;
    }
    Image* im = tex->image;
    const bool stencil = is_depth(im->format) && tex->depth_mode == GL_STENCIL_INDEX;
    if (stencil != integer) stop("glDraw", "with a sampler that does not fit its texture");
    if (im == t.colour[0] || im == t.colour[1] || im == t.depth)
      stop("glDraw", "that samples an image it draws into");
    o.image = im;
    o.view = stencil ? im->stencil : im->sample;
    const SamplerState& state = object != nullptr ? object->state : tex->own;
    if (mipmapped && tex->max_level >= 0 && float(tex->max_level) < state.max_lod &&
        uint32_t(tex->max_level) + 1 < im->levels) {
      // GL_TEXTURE_MAX_LEVEL ends the chain before the image does.
      SamplerState clamped = state;
      clamped.max_lod = float(tex->max_level);
      VkSampler once[2] = {};
      o.sampler = sampler_for(clamped, mipmapped, once, "glDraw");
    } else {
      o.sampler = sampler_for(state, mipmapped, object != nullptr ? object->made : tex->made,
                              "glDraw");
    }
    o.id = im->id * 2 + stencil;
  }
  return used;
}

VkDescriptorSet set_of(Linkage& l, const Sampled* sampled, uint32_t used) {
  SetKey key = {};
  for (uint32_t i = 0; i < kMaxSamplers; ++i)
    if (used >> i & 1) key.view[i] = sampled[i].id + 1, key.sampler[i] = uint64_t(sampled[i].sampler);
  if (l.last_set != VK_NULL_HANDLE && memcmp(&key, &l.last_key, sizeof key) == 0)
    return l.last_set;
  l.last_key = key;
  const auto found = g_sets.find(key);
  if (found != g_sets.end()) return l.last_set = found->second.set;
  SetEntry e;
  e.set = make_set(dev.set_layout[1], &e.pool);
  VkDescriptorImageInfo info[kMaxSamplers] = {};
  VkWriteDescriptorSet write[kMaxSamplers] = {};
  uint32_t n = 0;
  for (uint32_t i = 0; i < kMaxSamplers; ++i) {
    if (!(used >> i & 1)) continue;
    info[n] = {sampled[i].sampler, sampled[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    write[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write[n].dstSet = e.set, write[n].dstBinding = i, write[n].descriptorCount = 1;
    write[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write[n].pImageInfo = &info[n];
    ++n;
  }
  vk.vkUpdateDescriptorSets(dev.device, n, write, 0, nullptr);
  g_sets.emplace(key, e);
  return l.last_set = e.set;
}

VkDescriptorSet uniform_set(UniformChunk* chunk, const Buf* named) {
  const uint64_t id = named != nullptr ? named->id : 0;
  for (const UniformChunk::Set& s : chunk->sets)
    if (s.named == id) return s.set;
  VkDescriptorPool pool;
  const VkDescriptorSet set = make_set(dev.set_layout[0], &pool);
  VkDescriptorBufferInfo info[3];
  VkWriteDescriptorSet write[3];
  for (uint32_t i = 0; i < 3; ++i) {
    const VkBuffer b = i == 2 && named != nullptr ? named->handle : chunk->buf.handle;
    info[i] = {b, 0, kUniformRange};
    write[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write[i].dstSet = set, write[i].dstBinding = i, write[i].descriptorCount = 1;
    write[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    write[i].pBufferInfo = &info[i];
  }
  vk.vkUpdateDescriptorSets(dev.device, 3, write, 0, nullptr);
  chunk->sets.push_back({id, set});
  return set;
}

struct Draw {
  GLenum mode;
  GLint first;
  GLsizei count, instances;
  bool indexed;
  GLenum index_type;
  uintptr_t index_at;
};

void draw(const Draw& d, const char* call) {
  Context& ctx = context(call);
  if (d.count < 0 || d.instances < 0 || d.first < 0) return ctx.set_error(GL_INVALID_VALUE);
  VkPrimitiveTopology topology;
  switch (d.mode) {
    case GL_TRIANGLES: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case GL_TRIANGLE_STRIP: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    case GL_TRIANGLE_FAN: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; break;
    case GL_POINTS: topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    default: stop(call, "mode 0x%x", d.mode);
  }
  Program* v = ctx.program_held;
  Program* f = v;
  if (v == nullptr) {
    const ProgramPipeline* pp = objects.pipelines.get(ctx.pipeline);
    if (pp == nullptr) stop(call, "with no program and no program pipeline");
    v = objects.programs.get(pp->stage[0]);
    f = objects.programs.get(pp->stage[1]);
  }
  if (v == nullptr || f == nullptr || !v->stage[0].present || !f->stage[1].present)
    stop(call, "without a vertex or a fragment shader");
  Target t;
  if (!resolve_target(*framebuffer_of(ctx.draw_fbo, call), &t))
    return ctx.set_error(GL_INVALID_FRAMEBUFFER_OPERATION);
  if (d.count == 0 || d.instances == 0 || t.width == 0) return;
  const bool discard = ctx.cap[kCapDiscard];
  if (!discard && (ctx.viewport[2] <= 0 || ctx.viewport[3] <= 0)) return;
  const bool capturing = ctx.tf_active;
  if (capturing && (d.indexed || d.mode != GL_POINTS))
    stop(call, "with transform feedback other than of points");

  mark_depth_idle(ctx, &t);
  maybe_submit(t);

  // What is sampled is made ready outside of a pass.
  Sampled sampled[kMaxSamplers];
  const uint32_t used = gather(ctx, *f, t, sampled);
  for (uint32_t i = 0; i < kMaxSamplers; ++i) {
    if (!(used >> i & 1)) continue;
    Image* im = sampled[i].image;
    // A pass with only a clear left to do has not moved its images yet: end it first, or it
    // would take this one back to an attachment after the transition below.
    flush_image(im);
    if (im->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
        !(im->read_stages & VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT)) {
      if (pass_running() || pass_parked()) end_pass();
      transition(cmd(), im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                 false);
    }
    im->used = serial();
  }

  // The pipeline.
  Linkage* l = linkage_of(v, f);
  const Module& vm = v->stage[0].module;
  VertexArray& va = vertex_array(ctx);
  Key key = {};
  VkBuffer vertex[kAttribs];
  VkDeviceSize vertex_at[kAttribs], stride[kAttribs];
  const uint32_t inputs = uint32_t(vm.inputs.size());
  if (inputs > kAttribs) stop(call, "with %u attributes", inputs);
  for (uint32_t i = 0; i < inputs; ++i) {
    const Variable& in = vm.inputs[i];
    if (in.location >= kAttribs || in.type < GL_FLOAT || in.type == GL_INT ||
        (in.type > GL_FLOAT_VEC4 && in.type != GL_FLOAT))
      stop(call, "with an attribute of type 0x%x at location %u", in.type, in.location);
    const Attrib& a = va.attrib[in.location];
    if (a.enabled) {
      const Buffer* b = objects.buffers.get(a.buffer);
      if (b == nullptr || b->store == nullptr) stop(call, "with an attribute array of no buffer");
      if (b->mapped) return ctx.set_error(GL_INVALID_OPERATION);
      const VkFormat format = vertex_format(a.type, a.size, a.normalized);
      check_vertex_format(format);
      key.format[i] = uint8_t(format);
      const uint32_t part = a.type == GL_FLOAT ? 4
                            : a.type == GL_SHORT || a.type == GL_UNSIGNED_SHORT ? 2
                                                                                : 1;
      vertex[i] = b->store->buf.handle;
      vertex_at[i] = a.offset;
      stride[i] = a.stride != 0 ? uint32_t(a.stride) : uint32_t(a.size) * part;
      if (vertex_at[i] >= b->store->size) stop(call, "with an attribute past its buffer's end");
      b->store->used = serial();
    } else {
      const Span at = stage(16, 16);
      memcpy(at.data, ctx.attrib[in.location], 16);
      key.format[i] = uint8_t(VK_FORMAT_R32G32B32A32_SFLOAT);
      vertex[i] = at.buffer, vertex_at[i] = at.offset, stride[i] = 0;
    }
  }
  for (uint32_t i = 0; i < t.colours; ++i)
    if (t.colour[i] != nullptr) {
      key.colour[i] = uint8_t(t.colour[i]->format);
      for (uint32_t c = 0; c < 4; ++c) key.masks |= uint8_t(ctx.mask[i][c] << (4 * i + c));
      key.blend_on |= uint8_t(ctx.blend_on[i] << i);
    }
  key.colours = uint8_t(t.colours);
  key.depth = t.depth != nullptr ? uint8_t(t.depth->format) : 0;
  key.topology = uint8_t(topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                             ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                             : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
  if (key.blend_on != 0)
    key.blend = factor(ctx.blend.src_rgb) | factor(ctx.blend.dst_rgb) << 4 |
                factor(ctx.blend.src_a) << 8 | factor(ctx.blend.dst_a) << 12 |
                equation(ctx.blend.eq_rgb) << 16 | equation(ctx.blend.eq_a) << 19;
  if (capturing) {
    if (v->capture.empty()) stop(call, "with transform feedback and no varyings to record");
    if (l->capture == VK_NULL_HANDLE) l->capture = make_module(v->capture);
    key.capture = 1;
  }
  VkPipeline pipeline = l->last_pipeline;
  PipelineJob* later = nullptr;
  if (pipeline == VK_NULL_HANDLE || memcmp(&key, &l->last, sizeof key) != 0) {
    const auto found = l->pipelines.find(key);
    if (found != l->pipelines.end()) {
      pipeline = found->second;
    } else {
      // A draw that records into a buffer, counts samples or is timed cannot be taken apart.
      const bool may_wait = !capturing && ctx.query == 0 && !trace::on && !dev.timestamps;
      pipeline = pipeline_of(*l, *v, *f, key, may_wait, &later);
      if (later == nullptr) l->pipelines.emplace(key, pipeline);
    }
    l->last = key, l->last_pipeline = pipeline;
  }

  // The uniforms: a stage's block is written when it changed or the ring moved on.
  const VkDeviceSize align = dev.props.limits.minUniformBufferOffsetAlignment;
  StageData* block[2] = {&v->stage[0], &f->stage[1]};
  VkDeviceSize need = 0;
  for (StageData* s : block) need += (s->shadow.size() + align - 1) / align * align;
  UniformChunk* chunk = uniform_chunk(need);
  uint32_t offsets[3] = {0, 0, 0};
  for (int i = 0; i < 2; ++i) {
    StageData& s = *block[i];
    if (s.shadow.empty()) continue;
    if (s.dirty || s.epoch != uniform_epoch()) {
      memcpy(chunk->buf.mem.mapped + chunk->used, s.shadow.data(), s.shadow.size());
      s.offset = uint32_t(chunk->used);
      chunk->used += (s.shadow.size() + align - 1) / align * align;
      s.dirty = false, s.epoch = uniform_epoch();
      g_stats.uniform_bytes += s.shadow.size();
    }
    offsets[i] = s.offset;
  }
  const Buf* named = nullptr;
  if (!vm.blocks.empty()) {
    const Block& b = vm.blocks[0];
    if (b.binding >= kBindings) stop(call, "with a uniform block at binding %u", b.binding);
    const vkgl::Range& r = ctx.ubo[b.binding];
    const Buffer* buffer = objects.buffers.get(r.buffer);
    if (buffer == nullptr || buffer->store == nullptr || b.size > kUniformRange ||
        VkDeviceSize(r.offset) + b.size > buffer->store->size)
      stop(call, "with a uniform block its buffer does not hold");
    if (buffer->mapped) return ctx.set_error(GL_INVALID_OPERATION);
    named = &buffer->store->buf;
    offsets[2] = uint32_t(r.offset);
    buffer->store->used = serial();
  }
  const VkDescriptorSet set0 = uniform_set(chunk, named);
  const VkDescriptorSet set1 = used != 0 ? set_of(*l, sampled, used) : VK_NULL_HANDLE;

  VkBuffer index = VK_NULL_HANDLE;
  VkIndexType index_type = VK_INDEX_TYPE_UINT16;
  if (d.indexed) {
    const Buffer* b = objects.buffers.get(va.elements);
    if (b == nullptr || b->store == nullptr) stop(call, "with indices of client memory");
    if (b->mapped) return ctx.set_error(GL_INVALID_OPERATION);
    if (d.index_type != GL_UNSIGNED_SHORT && d.index_type != GL_UNSIGNED_INT)
      stop(call, "with indices of type 0x%x", d.index_type);
    index_type = d.index_type == GL_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    const uint32_t size = d.index_type == GL_UNSIGNED_SHORT ? 2 : 4;
    if (d.index_at % size != 0 || d.index_at + uint64_t(d.count) * size > b->store->size)
      stop(call, "with indices past their buffer's end or out of line");
    index = b->store->buf.handle;
    b->store->used = serial();
  }

  if (later != nullptr) {
    // The pass so far ends here: this draw has a pass, in a command buffer, of its own.
    end_pass();
    late_begin();
  }
  begin_pass(t);
  const VkCommandBuffer c = cmd();
  Bound& has = g_bound;
  const bool fresh = !has.valid;
  if (later == nullptr && (fresh || has.pipeline != pipeline)) {
    vk.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    has.pipeline = pipeline;
    // One without vertex inputs has no dynamic stride: binding it takes the strides set before.
    if (inputs == 0) has.buffers = 0;
  }
  if (fresh || has.set[0] != set0 || memcmp(has.offsets, offsets, sizeof offsets) != 0) {
    vk.vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, dev.layout, 0, 1, &set0, 3,
                               offsets);
    has.set[0] = set0;
    memcpy(has.offsets, offsets, sizeof offsets);
  }
  if (fresh) has.set[1] = VK_NULL_HANDLE;
  if (set1 != VK_NULL_HANDLE && has.set[1] != set1) {
    vk.vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, dev.layout, 1, 1, &set1, 0,
                               nullptr);
    has.set[1] = set1;
  }
  // A window's rows are top down: its viewport is turned over, by a negative height.
  const float vh = float(ctx.viewport[3] > 0 ? ctx.viewport[3] : 1);
  const VkViewport viewport = {float(ctx.viewport[0]),
                               t.flip ? float(t.height) - float(ctx.viewport[1]) : float(ctx.viewport[1]),
                               float(ctx.viewport[2] > 0 ? ctx.viewport[2] : 1),
                               t.flip ? -vh : vh,
                               0.0f,
                               1.0f};
  if (fresh || memcmp(&has.viewport, &viewport, sizeof viewport) != 0) {
    vk.vkCmdSetViewport(c, 0, 1, &viewport);
    has.viewport = viewport;
  }
  VkRect2D scissor = {{0, 0}, {t.width, t.height}};
  if (ctx.cap[kCapScissor]) {
    const GLint* s = ctx.scissor;
    const int64_t x0 = s[0] > 0 ? s[0] : 0, y0 = s[1] > 0 ? s[1] : 0;
    int64_t x1 = int64_t(s[0]) + s[2], y1 = int64_t(s[1]) + s[3];
    if (x1 > t.width) x1 = t.width;
    if (y1 > t.height) y1 = t.height;
    const bool some = x1 > x0 && y1 > y0;
    scissor = {{int32_t(x0), int32_t(!some ? 0 : t.flip ? int64_t(t.height) - y1 : y0)},
               {uint32_t(some ? x1 - x0 : 0), uint32_t(some ? y1 - y0 : 0)}};
  }
  if (fresh || memcmp(&has.scissor, &scissor, sizeof scissor) != 0) {
    vk.vkCmdSetScissor(c, 0, 1, &scissor);
    has.scissor = scissor;
  }
  VkCullModeFlags cull = VK_CULL_MODE_NONE;
  if (ctx.cap[kCapCull])
    cull = ctx.cull_face == GL_FRONT  ? VK_CULL_MODE_FRONT_BIT
           : ctx.cull_face == GL_BACK ? VK_CULL_MODE_BACK_BIT
                                      : VK_CULL_MODE_FRONT_AND_BACK;
  if (fresh || has.cull != cull) {
    vk.vkCmdSetCullMode(c, cull);
    has.cull = cull;
  }
  // Rows are not flipped offscreen (docs/vulkan.md), so the winding is the other way round there;
  // on a window they are.
  const VkFrontFace front = (ctx.front_face == GL_CCW) != t.flip
                                ? VK_FRONT_FACE_CLOCKWISE
                                : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  if (fresh || has.front != front) {
    vk.vkCmdSetFrontFace(c, front);
    has.front = front;
  }
  const VkBool32 depth_test = ctx.cap[kCapDepth] && t.depth != nullptr;
  const VkBool32 depth_write = depth_test && ctx.depth_mask;
  // GL_NEVER .. GL_ALWAYS are in VkCompareOp's order.
  const VkCompareOp depth_op = VkCompareOp(ctx.depth_func - GL_NEVER);
  if (fresh || has.depth_test != depth_test) {
    vk.vkCmdSetDepthTestEnable(c, depth_test);
    has.depth_test = depth_test;
  }
  if (fresh || has.depth_write != depth_write) {
    vk.vkCmdSetDepthWriteEnable(c, depth_write);
    has.depth_write = depth_write;
  }
  if (fresh || has.depth_op != depth_op) {
    vk.vkCmdSetDepthCompareOp(c, depth_op);
    has.depth_op = depth_op;
  }
  const VkBool32 stencil_test = ctx.cap[kCapStencil] && t.depth != nullptr;
  if (fresh || has.stencil_test != stencil_test) {
    vk.vkCmdSetStencilTestEnable(c, stencil_test);
    has.stencil_test = stencil_test;
  }
  if (fresh) has.stencil_set = false;
  if (stencil_test) {
    const auto op = [](GLenum o) -> uint32_t {
      switch (o) {
        case GL_ZERO: return VK_STENCIL_OP_ZERO;
        case GL_REPLACE: return VK_STENCIL_OP_REPLACE;
        case GL_INCR: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case GL_DECR: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case GL_INVERT: return VK_STENCIL_OP_INVERT;
        case GL_INCR_WRAP: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case GL_DECR_WRAP: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default: return VK_STENCIL_OP_KEEP;
      }
    };
    const int32_t ref = ctx.stencil_ref < 0 ? 0 : ctx.stencil_ref > 255 ? 255 : ctx.stencil_ref;
    const uint32_t want[7] = {op(ctx.stencil_fail),
                              op(ctx.stencil_zfail),
                              op(ctx.stencil_zpass),
                              uint32_t(ctx.stencil_func - GL_NEVER),
                              ctx.stencil_value_mask & 0xFF,
                              ctx.stencil_mask & 0xFF,
                              uint32_t(ref)};
    if (!has.stencil_set || memcmp(has.stencil, want, sizeof want) != 0) {
      const VkStencilFaceFlags both = VK_STENCIL_FACE_FRONT_AND_BACK;
      vk.vkCmdSetStencilOp(c, both, VkStencilOp(want[0]), VkStencilOp(want[2]),
                           VkStencilOp(want[1]), VkCompareOp(want[3]));
      vk.vkCmdSetStencilCompareMask(c, both, want[4]);
      vk.vkCmdSetStencilWriteMask(c, both, want[5]);
      vk.vkCmdSetStencilReference(c, both, want[6]);
      memcpy(has.stencil, want, sizeof want);
      has.stencil_set = true;
    }
  }
  if (fresh || has.topology != topology) {
    vk.vkCmdSetPrimitiveTopology(c, topology);
    has.topology = topology;
  }
  if (fresh || has.discard != VkBool32(discard)) {
    vk.vkCmdSetRasterizerDiscardEnable(c, discard);
    has.discard = discard;
  }
  if (fresh || memcmp(has.blend, ctx.blend_colour, sizeof has.blend) != 0) {
    vk.vkCmdSetBlendConstants(c, ctx.blend_colour);
    memcpy(has.blend, ctx.blend_colour, sizeof has.blend);
  }
  if (fresh) has.buffers = 0, has.index = VK_NULL_HANDLE;
  if (inputs != 0 && (has.buffers != inputs || memcmp(has.vertex, vertex, inputs * sizeof *vertex) != 0 ||
                      memcmp(has.vertex_at, vertex_at, inputs * sizeof *vertex_at) != 0 ||
                      memcmp(has.stride, stride, inputs * sizeof *stride) != 0)) {
    vk.vkCmdBindVertexBuffers2(c, 0, inputs, vertex, vertex_at, nullptr, stride);
    has.buffers = inputs;
    memcpy(has.vertex, vertex, inputs * sizeof *vertex);
    memcpy(has.vertex_at, vertex_at, inputs * sizeof *vertex_at);
    memcpy(has.stride, stride, inputs * sizeof *stride);
  }
  if (d.indexed &&
      (has.index != index || has.index_at != d.index_at || has.index_type != index_type)) {
    // Bound at the offset of this draw's first index.
    vk.vkCmdBindIndexBuffer(c, index, d.index_at, index_type);
    has.index = index, has.index_at = d.index_at, has.index_type = index_type;
  }
  has.valid = true;
  if (trace::on) {
    // Where this draw can write: the viewport within the scissor, in the image's rows.
    const float y0 = viewport.height < 0 ? viewport.y + viewport.height : viewport.y;
    const float h = viewport.height < 0 ? -viewport.height : viewport.height;
    const int32_t sx = scissor.offset.x, sy = scissor.offset.y;
    trace::draw(uint64_t(d.count) * uint64_t(d.instances),
                std::max(sx, int32_t(viewport.x)), std::max(sy, int32_t(y0)),
                std::min(sx + int32_t(scissor.extent.width), int32_t(viewport.x + viewport.width)),
                std::min(sy + int32_t(scissor.extent.height), int32_t(y0 + h)));
  }

  if (capturing) {
    const vkgl::Range& r = ctx.tf[0];
    const Buffer* b = objects.buffers.get(r.buffer);
    if (b == nullptr || b->store == nullptr) stop(call, "with transform feedback into no buffer");
    const VkDeviceSize at = VkDeviceSize(r.offset) + ctx.tf_offset;
    const VkDeviceSize bytes = VkDeviceSize(v->capture_stride) * uint32_t(d.count) * uint32_t(d.instances);
    if (at + bytes > b->store->size) return ctx.set_error(GL_INVALID_OPERATION);
    vk.vkCmdBindTransformFeedbackBuffersEXT(c, 0, 1, &b->store->buf.handle, &at, &bytes);
    vk.vkCmdBeginTransformFeedbackEXT(c, 0, 0, nullptr, nullptr);
    ctx.tf_offset += uint32_t(bytes);
    b->store->used = serial();
  }
  if (later != nullptr) {
    late_end({later, uint32_t(d.count), uint32_t(d.instances), uint32_t(d.first), d.indexed});
    pass_detach();
  } else if (d.indexed) {
    vk.vkCmdDrawIndexed(c, uint32_t(d.count), uint32_t(d.instances), 0, 0, 0);
  } else {
    vk.vkCmdDraw(c, uint32_t(d.count), uint32_t(d.instances), uint32_t(d.first), 0);
  }
  ++g_stats.draws;
  if (capturing) {
    vk.vkCmdEndTransformFeedbackEXT(c, 0, 0, nullptr, nullptr);
    end_pass();
    VkMemoryBarrier2 host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    host.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT;
    host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1, dep.pMemoryBarriers = &host;
    vk.vkCmdPipelineBarrier2(cmd(), &dep);
  }
}

Query* query_of(Context& ctx, GLuint name) {
  Query* q = objects.queries.get(name);
  if (q == nullptr) ctx.set_error(GL_INVALID_OPERATION);
  return q;
}

}  // namespace

void forget_bound() { g_bound.valid = false; }

void forget_program(uint64_t id) {
  for (auto it = g_linkages.begin(); it != g_linkages.end();) {
    Linkage* l = it->second;
    if (l->vs_id != id && l->fs_id != id) {
      ++it;
      continue;
    }
    drop_shader(l->fragment);
    if (l->capture != VK_NULL_HANDLE) drop_shader(l->capture);
    if (g_linkage == l) g_linkage = nullptr;
    it = g_linkages.erase(it);
    delete l;
  }
  g_bound.valid = false;
}

void forget_image(uint64_t id) {
  for (auto it = g_sets.begin(); it != g_sets.end();) {
    bool has = false;
    for (const uint64_t view : it->first.view)
      if (view != 0 && (view - 1) / 2 == id) has = true;
    if (has) {
      drop_set(it->second.set, it->second.pool);
      for (auto& l : g_linkages)
        if (l.second->last_set == it->second.set) l.second->last_set = VK_NULL_HANDLE;
      it = g_sets.erase(it);
      g_bound.valid = false;
    } else {
      ++it;
    }
  }
}

void query_pass_begin() {
  const Context* ctx = t_context;
  if (ctx == nullptr || ctx->query == 0 || g_segment.open) return;
  Query* q = objects.queries.get(ctx->query);
  if (q == nullptr) return;
  const QuerySlot s = occlusion_query(&q->result, &q->open);
  q->serial = serial();
  vk.vkCmdBeginQuery(cmd(), s.pool, s.index, 0);
  g_segment = {s.pool, s.index, true};
}

void query_pass_end() {
  if (!g_segment.open) return;
  vk.vkCmdEndQuery(cmd(), g_segment.pool, g_segment.index);
  g_segment.open = false;
}

}  // namespace vkgl

using namespace vkgl;

void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
  draw({mode, first, count, 1, false, 0, 0}, "glDrawArrays");
}
void glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
  draw({mode, first, count, instances, false, 0, 0}, "glDrawArraysInstanced");
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  draw({mode, 0, count, 1, true, type, reinterpret_cast<uintptr_t>(indices)}, "glDrawElements");
}
void glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type,
                         const void* indices) {
  if (end < start) return context("glDrawRangeElements").set_error(GL_INVALID_VALUE);
  draw({mode, 0, count, 1, true, type, reinterpret_cast<uintptr_t>(indices)},
       "glDrawRangeElements");
}
void glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void* indices,
                             GLsizei instances) {
  draw({mode, 0, count, instances, true, type, reinterpret_cast<uintptr_t>(indices)},
       "glDrawElementsInstanced");
}

void glGenQueries(GLsizei n, GLuint* ids) {
  for (GLsizei i = 0; i < n; ++i) ids[i] = objects.queries.add(new Query);
}
void glDeleteQueries(GLsizei n, const GLuint* ids) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    Query* q = objects.queries.get(ids[i]);
    if (q == nullptr) continue;
    if (ctx.query == ids[i]) {
      query_pass_end();
      ctx.query = 0;
    }
    if (q->open != 0) wait_serial(q->serial);
    objects.queries.remove(ids[i]);
    delete q;
  }
}
void glBeginQuery(GLenum target, GLuint id) {
  VKGL_CTX();
  if (target == GL_TIME_ELAPSED_EXT) {
    Query* q = query_of(ctx, id);
    if (q == nullptr) return;
    if (ctx.time_query != 0 || dev.timestamp_bits == 0)
      return ctx.set_error(GL_INVALID_OPERATION);
    q->timer = true, q->pair = time_begin(), q->serial = 0, q->result = 0;
    ctx.time_query = id;
    return;
  }
  if (target != GL_ANY_SAMPLES_PASSED) stop("glBeginQuery", "target 0x%x", target);
  Query* q = query_of(ctx, id);
  if (q == nullptr) return;
  if (ctx.query != 0) return ctx.set_error(GL_INVALID_OPERATION);
  if (q->open != 0) wait_serial(q->serial);  // nothing of the last use may arrive in this one
  q->result = 0, q->serial = 0, q->timer = false;
  ctx.query = id;
  if (pass_running()) query_pass_begin();
}
void glEndQuery(GLenum target) {
  VKGL_CTX();
  if (target == GL_TIME_ELAPSED_EXT) {
    Query* q = objects.queries.get(ctx.time_query);
    if (q == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
    time_end(q->pair);
    q->serial = serial();
    ctx.time_query = 0;
    return;
  }
  if (target != GL_ANY_SAMPLES_PASSED || ctx.query == 0)
    return ctx.set_error(GL_INVALID_OPERATION);
  query_pass_end();
  ctx.query = 0;
}
void glGetQueryObjectuiv(GLuint id, GLenum pname, GLuint* params) {
  VKGL_CTX();
  Query* q = query_of(ctx, id);
  if (q == nullptr) return;
  if (ctx.query == id || ctx.time_query == id) return ctx.set_error(GL_INVALID_OPERATION);
  if (q->timer) {
    uint64_t ns = 0;
    glGetQueryObjectui64vEXT(id, pname, &ns);
    *params = ns > UINT32_MAX ? UINT32_MAX : GLuint(ns);
    return;
  }
  if (pname == GL_QUERY_RESULT_AVAILABLE) {
    // A result that is only recorded is handed over, so that asking again ends.
    if (q->open != 0 && q->serial == serial()) submit();
    *params = q->open == 0 || serial_done(q->serial);
  } else if (pname == GL_QUERY_RESULT) {
    if (q->open != 0) {
      wait_serial(q->serial);
      ++g_stats.finishes;
    }
    *params = q->result != 0;
  } else {
    ctx.set_error(GL_INVALID_ENUM);
  }
}

// GL_EXT_disjoint_timer_query's result: asking whether it is there never waits for the GPU.
void glGetQueryObjectui64vEXT(GLuint id, GLenum pname, GLuint64* params) {
  VKGL_CTX();
  Query* q = query_of(ctx, id);
  if (q == nullptr) return;
  if (!q->timer || ctx.time_query == id) return ctx.set_error(GL_INVALID_OPERATION);
  if (pname == GL_QUERY_RESULT_AVAILABLE) {
    if (q->serial == serial()) submit();  // handed over, so that asking again ends
    *params = serial_done(q->serial);
  } else if (pname == GL_QUERY_RESULT) {
    wait_serial(q->serial);
    *params = time_result(q->pair);
  } else {
    ctx.set_error(GL_INVALID_ENUM);
  }
}

void glBeginTransformFeedback(GLenum primitive) {
  VKGL_CTX();
  if (!dev.transform_feedback) stop("glBeginTransformFeedback", "without VK_EXT_transform_feedback");
  if (primitive != GL_POINTS) stop("glBeginTransformFeedback", "of 0x%x", primitive);
  if (ctx.tf_active) return ctx.set_error(GL_INVALID_OPERATION);
  ctx.tf_active = true, ctx.tf_offset = 0;
}
void glEndTransformFeedback() {
  VKGL_CTX();
  if (!ctx.tf_active) return ctx.set_error(GL_INVALID_OPERATION);
  ctx.tf_active = false;
}
