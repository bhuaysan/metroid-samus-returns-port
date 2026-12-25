// The pass table (trace.h). Each pass and copy gets a timestamp before and after it; after the last
// frame the GPU is waited for and the passes that are alike are summed.
//
// A tiler runs the vertices of one pass while it shades another, so a pass's time is what lies
// between its two timestamps and no more: the table's last lines hold the sum against the time
// from the first timestamp to the last.
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "trace.h"
#include "vkgl.h"

namespace vkgl {
namespace trace {

bool on = false;

namespace {

constexpr uint32_t kQueries = 16384;

struct Attach {
  uint64_t image = 0;  // 0: none
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD;
  VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE;
  const char* next = "then never used";
};

struct Record {
  const char* kind = nullptr;  // of a copy; nullptr: a render pass
  uint32_t width = 0, height = 0, frame = 0;
  Attach a[3];  // two colours, depth and stencil
  uint64_t draws = 0, vertices = 0, clears = 0;
  int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = 0, y1 = 0;
  uint32_t query = 0;
  bool ended = false;
};

VkQueryPool g_pool = VK_NULL_HANDLE;
uint32_t g_query = 0, g_frames = 0, g_wanted = 0, g_first = 0, g_last = 0;
std::vector<Record> g_records;
std::map<uint64_t, std::pair<size_t, int>> g_waiting;  // by image: the record and its attachment
int g_open = -1;  // the pass that has no end yet
int g_copy = -1;  // and the copy, which may lie in the buffer that runs before an open pass

uint32_t stamp(VkCommandBuffer c, VkPipelineStageFlags2 stage) {
  const uint32_t q = g_query++;
  vk.vkCmdWriteTimestamp2(c, stage, g_pool, q);
  return q;
}

bool full() { return g_query + 4 > kQueries; }

const char* format_name(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return "rgba8";
    case VK_FORMAT_B8G8R8A8_UNORM: return "bgra8";
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16: return "rgba4";
    case VK_FORMAT_R5G6B5_UNORM_PACK16: return "rgb565";
    case VK_FORMAT_R5G5B5A1_UNORM_PACK16: return "rgb5a1";
    case VK_FORMAT_D24_UNORM_S8_UINT: return "d24s8";
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return "d32s8";
    case VK_FORMAT_D16_UNORM: return "d16";
    case VK_FORMAT_R32_UINT: return "r32ui";
    case VK_FORMAT_R8_UNORM: return "r8";
    case VK_FORMAT_R8G8_UNORM: return "rg8";
    default: return "other";
  }
}

const char* load_name(VkAttachmentLoadOp op) {
  return op == VK_ATTACHMENT_LOAD_OP_LOAD    ? "load"
         : op == VK_ATTACHMENT_LOAD_OP_CLEAR ? "clear"
         : op == VK_ATTACHMENT_LOAD_OP_NONE_EXT ? "none"
                                                : "-";
}

void report() {
  finish();
  std::vector<uint64_t> t(g_query);
  check(vk.vkGetQueryPoolResults(dev.device, g_pool, 0, g_query, t.size() * sizeof t[0], t.data(),
                                 sizeof t[0],
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT),
        "vkGetQueryPoolResults");
  const uint64_t mask = dev.timestamp_bits >= 64 ? ~0ull : (1ull << dev.timestamp_bits) - 1;
  const double ms = double(dev.props.limits.timestampPeriod) / 1e6;
  struct Sum {
    double ms = 0, area = 0;
    uint64_t n = 0, draws = 0, vertices = 0, clears = 0;
    const Record* r = nullptr;
  };
  std::map<std::string, Sum> sums;
  double passes = 0, copies = 0;
  for (const Record& r : g_records) {
    if (!r.ended) continue;
    const double took = double((t[r.query + 1] - t[r.query]) & mask) * ms;
    (r.kind == nullptr ? passes : copies) += took;
    char key[512];
    int n = snprintf(key, sizeof key, "%s %ux%u", r.kind != nullptr ? r.kind : "pass", r.width,
                     r.height);
    for (int i = 0; i < 3; ++i) {
      const Attach& a = r.a[i];
      if (a.image == 0 || n >= int(sizeof key)) continue;
      n += snprintf(key + n, sizeof key - n, " | %s %s %ux%u %s/%s %s",
                    i == 2 ? "depth" : i == 1 ? "colour1" : "colour", format_name(a.format),
                    a.width, a.height,
                    load_name(a.load),
                    a.store == VK_ATTACHMENT_STORE_OP_STORE  ? "store"
                    : a.store == VK_ATTACHMENT_STORE_OP_NONE ? "none"
                                                             : "drop",
                    a.next);
    }
    Sum& s = sums[key];
    s.ms += took, ++s.n, s.r = &r;
    s.draws += r.draws, s.vertices += r.vertices, s.clears += r.clears;
    if (r.x1 > r.x0 && r.y1 > r.y0 && r.width != 0 && r.height != 0)
      s.area += 100.0 * double(r.x1 - r.x0) * double(r.y1 - r.y0) / (double(r.width) * r.height);
  }
  std::vector<std::pair<std::string, Sum>> sorted(sums.begin(), sums.end());
  std::sort(sorted.begin(), sorted.end(),
            [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
  const double f = g_frames;
  say("vkgl passes: %u frames; a row: ms a frame, times a frame, draws, vertices, clears in the "
      "pass, drawn area %% of the target", g_frames);
  for (const auto& [key, s] : sorted)
    say("vkgl passes: %7.3f ms %6.2f x %6.1f draws %8.0f vert %4.1f clr %5.1f%% | %s", s.ms / f,
        double(s.n) / f, double(s.draws) / double(s.n), double(s.vertices) / double(s.n),
        double(s.clears) / double(s.n), s.area / double(s.n), key.c_str());
  say("vkgl passes: sum of passes %.3f ms and of copies %.3f ms a frame; first to last timestamp "
      "%.3f ms a frame%s",
      passes / f, copies / f, double((t[g_last] - t[g_first]) & mask) * ms / f,
      full() ? " (the query pool filled up)" : "");
}

}  // namespace

void pass_begin(VkCommandBuffer c, const Image* const colour[2], const Image* depth, uint32_t width,
                uint32_t height, const VkRenderingInfo& info) {
  g_open = -1;
  if (full()) return;
  Record r;
  r.width = width, r.height = height, r.frame = g_frames;
  const auto set = [](Attach& a, const Image* im, const VkRenderingAttachmentInfo& at) {
    a.image = im->id, a.format = im->format, a.width = im->width, a.height = im->height;
    a.load = at.loadOp, a.store = at.storeOp;
  };
  for (int i = 0; i < 2; ++i)
    if (colour[i] != nullptr) set(r.a[i], colour[i], info.pColorAttachments[i]);
  if (depth != nullptr) set(r.a[2], depth, *info.pDepthAttachment);
  r.query = stamp(c, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  g_open = int(g_records.size());
  g_records.push_back(r);
  for (int i = 0; i < 3; ++i)
    if (r.a[i].image != 0) g_waiting[r.a[i].image] = {size_t(g_open), i};
}

void pass_end(VkCommandBuffer c) {
  if (g_open < 0) return;
  g_last = stamp(c, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  g_records[g_open].ended = true;
  g_open = -1;
}

void draw(uint64_t vertices, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
  if (g_open < 0) return;
  Record& r = g_records[g_open];
  ++r.draws, r.vertices += vertices;
  if (x1 <= x0 || y1 <= y0) return;
  r.x0 = std::min(r.x0, x0), r.y0 = std::min(r.y0, y0);
  r.x1 = std::max(r.x1, x1), r.y1 = std::max(r.y1, y1);
}

void clear_draw() {
  if (g_open >= 0) ++g_records[g_open].clears;
}

void copy_begin(VkCommandBuffer c, const char* kind, const Image* to, uint32_t width,
                uint32_t height) {
  g_copy = -1;
  if (full()) return;
  Record r;
  r.kind = kind, r.width = width, r.height = height, r.frame = g_frames;
  if (to != nullptr) {
    r.a[0].image = to->id, r.a[0].format = to->format;
    r.a[0].width = to->width, r.a[0].height = to->height;
    r.a[0].load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  }
  r.query = stamp(c, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  g_copy = int(g_records.size());
  g_records.push_back(r);
}

void copy_end(VkCommandBuffer c) {
  if (g_copy < 0) return;
  g_last = stamp(c, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  g_records[g_copy].ended = true;
  g_copy = -1;
}

void use(const Image* image, const char* how) {  // `how`: "then ..."
  const auto found = g_waiting.find(image->id);
  if (found == g_waiting.end()) return;
  g_records[found->second.first].a[found->second.second].next = how;
  g_waiting.erase(found);
}

}  // namespace trace

void trace_passes(uint32_t frames) {
  using namespace trace;
  if (on || dev.timestamp_bits == 0 || frames == 0) return;
  if (g_pool == VK_NULL_HANDLE) {
    VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    ci.queryType = VK_QUERY_TYPE_TIMESTAMP, ci.queryCount = kQueries;
    check(vk.vkCreateQueryPool(dev.device, &ci, nullptr, &g_pool), "vkCreateQueryPool");
  }
  end_pass();
  vk.vkResetQueryPool(dev.device, g_pool, 0, kQueries);
  g_query = g_frames = 0, g_wanted = frames, g_open = g_copy = -1;
  g_records.clear(), g_waiting.clear();
  on = true;
  g_first = g_last = stamp(cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
}

void trace_frame() {
  using namespace trace;
  if (!on) return;
  if (++g_frames < g_wanted) return;
  end_pass();
  g_last = stamp(cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  on = false;
  report();
}

}  // namespace vkgl
