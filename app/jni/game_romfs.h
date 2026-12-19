// The imported game: the import screen copies the player's ROM's RomFS into
// <files>/game/romfs.bin (romcore::import_romfs), and the guest reads it whole,
// "--romfs <files>/game/romfs.bin:0:<size>". Invariant: that path is exactly the app's own files
// directory (Main.java takes it from the system, getFilesDir()) plus "/game/romfs.bin", the
// offset is 0 and the size a plain decimal number above 0 that fits in 63 bits - never a path
// an intent extra gives (plain_name() stays the rule for those). The image beside it is
// <files>/game/code.elf, made by app.cpp from the same directory; no packaged APK game exists.
#pragma once

#include <stdio.h>
#include <string.h>

inline bool game_romfs_ok(const char* spec, const char* files) {
  if (spec == nullptr || files == nullptr || files[0] != '/') return false;
  char path[1200];
  if (size_t(snprintf(path, sizeof path, "%s/game/romfs.bin", files)) >= sizeof path) return false;
  const size_t plen = strlen(path);
  if (strncmp(spec, path, plen) != 0 || strncmp(spec + plen, ":0:", 3) != 0) return false;
  const char* size = spec + plen + 3;
  if (*size == '\0' || strlen(size) > 18) return false;
  bool any = false;
  for (const char* p = size; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return false;
    any = any || *p != '0';
  }
  return any;
}
