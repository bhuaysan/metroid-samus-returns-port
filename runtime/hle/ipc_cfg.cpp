// The configuration service "cfg:u".
// The request and reply layouts are on 3dbrew "CfgS:GetConfigInfoBlk2"
// (https://www.3dbrew.org/wiki/CfgS:GetConfigInfoBlk2) and "Cfg:SecureInfoGetRegion"
// (https://www.3dbrew.org/wiki/Cfg:SecureInfoGetRegion). The blocks and their sizes and data
// are on 3dbrew "Config_Savegame" (https://www.3dbrew.org/wiki/Config_Savegame), and the
// region values on 3dbrew "Nandrw/sys/SecureInfo_A"
// (https://www.3dbrew.org/wiki/Nandrw/sys/SecureInfo_A). These pages are listed in
// docs/reference/SOURCES.md.
// The reply tables give their words but only "Header code" for the header's value.
// ASSUMPTION: each reply uses the request's command id with the number of normal words its
// reply fields hold (one for result; two for result and region) and no translate words,
// ipc_header(command, normal, 0), as srv: does (3dbrew "IPC",
// https://www.3dbrew.org/wiki/IPC); the pages do not give the header's value. Flips if a saved
// page or the game shows another header.
#include <string.h>

#include "ipc.h"
#include "svc_handlers.h"

namespace {

// The blocks the game reads, each with its size and data (3dbrew "Config_Savegame").
struct Block {
  uint32_t id;
  uint32_t size;
  const void* data;
};
// 0x00070001, "Sound output mode (mono=0, stereo=1, surround=2)", 1 byte: stereo.
constexpr uint8_t kSoundOutputMode = 1;
// 0x000A0002, "Language", 1 byte: the title's default from cfg_title_set.
uint8_t g_language = 0;
// 0x00050005, "Stereo display settings", 0x20 bytes: eight floats; the page says "All values
// are hard-coded in cfg module" and gives these literals (3dbrew "Config_Savegame",
// "Stereo Display Settings").
constexpr float kStereoDisplay[8] = {62.0f, 289.0f, 76.80f, 46.08f, 10.0f, 5.0f, 55.58f, 21.57f};
// 0x00130000, 4 bytes. The page says "If response is 0x100 then debug mode is enabled." and
// names no other value.
// ASSUMPTION: debug mode off is 0, because the saved page only says response 0x100 means debug mode is enabled; flips if a saved page or the game shows another value.
constexpr uint8_t kDebugMode[4] = {0, 0, 0, 0};
constexpr Block kBlocks[] = {
    {0x00070001, 1, &kSoundOutputMode},
    {0x000A0002, 1, &g_language},
    {0x00050005, sizeof kStereoDisplay, kStereoDisplay},
    {0x00130000, sizeof kDebugMode, kDebugMode},
};

// SecureInfo region (3dbrew "Nandrw/sys/SecureInfo_A", "SecureInfo Region Values"): the
// title's from cfg_title_set.
uint32_t g_region = 0;
// Whether the image has a title row; without one the region and the language stop by name.
bool g_title_known = false;
uint64_t g_image_hash = 0;

void need_title(const char* what) {
  if (!g_title_known)
    hle_stop("cfg:u %s: image 0x%016llx is not a known title (runtime/guest/title.cpp)", what,
             (unsigned long long)g_image_hash);
}

}  // namespace

void cfg_title_set(bool known, uint64_t image_hash, uint8_t region, uint8_t language) {
  g_title_known = known;
  g_image_hash = image_hash;
  g_region = region;
  g_language = language;
}

void cfg_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00010082: {  // GetConfigInfoBlk2 (3dbrew "CfgS:GetConfigInfoBlk2")
      // Word 1 is Size, word 2 BlkID, word 3 (Size<<4) | 12, word 4 the output data pointer;
      // "the above input size field must match the size field for the corresponding block
      // entry". Only the blocks in kBlocks are answered, each with its own size.
      const uint32_t size = cmd[1], id = cmd[2], desc = cmd[3], addr = cmd[4];
      const Block* block = nullptr;
      for (const Block& b : kBlocks)
        if (b.id == id) block = &b;
      if (block == nullptr || size != block->size || desc != ((size << 4) | 12))
        hle_stop("GetConfigInfoBlk2 block 0x%08x size 0x%x descriptor 0x%08x", unsigned(id),
                 unsigned(size), unsigned(desc));
      if (!guest_range_ok(addr, size))   // the whole buffer, not only its first byte
        hle_stop("GetConfigInfoBlk2 buffer 0x%08x", unsigned(addr));
      if (!guest_range_writable(addr, size))   // the copy below would fault
        hle_stop("GetConfigInfoBlk2 buffer 0x%08x: read-only memory", unsigned(addr));
      if (block->data == &g_language) need_title("GetConfigInfoBlk2 language");
      memcpy(reinterpret_cast<void*>(addr), block->data, size);
      cmd[0] = ipc_header(0x1, 1, 0);
      cmd[1] = 0;  // result
      return;
    }
    case 0x00020000: {  // SecureInfoGetRegion (3dbrew "Cfg:SecureInfoGetRegion")
      // No request words. Reply: header, result, word 2 the u8 region (SecureInfo offset
      // 0x100; values: 3dbrew "Nandrw/sys/SecureInfo_A", "SecureInfo Region Values").
      need_title("SecureInfoGetRegion");
      cmd[0] = ipc_header(0x2, 2, 0);
      cmd[1] = 0;  // result
      cmd[2] = g_region;
      return;
    }
    default:
      hle_stop("service cfg:u command 0x%08x", unsigned(cmd[0]));
  }
}
