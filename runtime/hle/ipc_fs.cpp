// The file system service "fs:USER", the RomFS file sessions it opens, the SaveData archive,
// save-file sessions and directory sessions.
// Request and reply layouts: 3dbrew "FS:InitializeWithSdkVersion"
// (https://www.3dbrew.org/wiki/FS:InitializeWithSdkVersion), "FS:SetPriority"
// (https://www.3dbrew.org/wiki/FS:SetPriority), "FS:GetPriority"
// (https://www.3dbrew.org/wiki/FS:GetPriority), "FS:OpenFileDirectly"
// (https://www.3dbrew.org/wiki/FS:OpenFileDirectly), "FS:OpenArchive"
// (https://www.3dbrew.org/wiki/FS:OpenArchive), "FS:CloseArchive"
// (https://www.3dbrew.org/wiki/FS:CloseArchive), "FS:CreateDirectory"
// (https://www.3dbrew.org/wiki/FS:CreateDirectory), "FS:OpenDirectory"
// (https://www.3dbrew.org/wiki/FS:OpenDirectory), "FS:OpenFile"
// (https://www.3dbrew.org/wiki/FS:OpenFile), "FS:DeleteFile"
// (https://www.3dbrew.org/wiki/FS:DeleteFile), "FS:DeleteDirectory"
// (https://www.3dbrew.org/wiki/FS:DeleteDirectory), "FS:FormatSaveData"
// (https://www.3dbrew.org/wiki/FS:FormatSaveData), "FS:ControlArchive"
// (https://www.3dbrew.org/wiki/FS:ControlArchive), "FSDir:Read"
// (https://www.3dbrew.org/wiki/FSDir:Read), "FSDir:Close"
// (https://www.3dbrew.org/wiki/FSDir:Close), "FSFile:Read"
// (https://www.3dbrew.org/wiki/FSFile:Read), "FSFile:GetSize"
// (https://www.3dbrew.org/wiki/FSFile:GetSize), "FSFile:Write"
// (https://www.3dbrew.org/wiki/FSFile:Write), "FSFile:SetSize"
// (https://www.3dbrew.org/wiki/FSFile:SetSize), "FSFile:SetPriority"
// (https://www.3dbrew.org/wiki/FSFile:SetPriority), "FSFile:Close"
// (https://www.3dbrew.org/wiki/FSFile:Close), "Filesystem services"
// (https://www.3dbrew.org/wiki/Filesystem_services) and "RomFS"
// (https://www.3dbrew.org/wiki/RomFS). These pages are listed in
// docs/reference/SOURCES.md.
// Reply headers: the FS:OpenFile page gives 0x08020042 for the success reply, the FSDir:Read
// page gives 0x08010080 and the FS:CreateDirectory page gives 0x08090040; the other FS pages
// only say "Header code" or list response words without a header value (FS:OpenDirectory lists
// indices 0, 1 and 3). Such a reply uses the request's
// command id with one normal word per non-handle reply field and the translate count of its moved
// handles (0 when none; 2 for OpenFileDirectly, OpenFile and OpenDirectory's handles), as srv:
// does (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC); flips if a saved page or the game shows
// another header.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "handles.h"
#include "ipc.h"
#include "state.h"
#include "svc_handlers.h"

namespace {

// The RomFS level-3 image: a byte range of the user's file, read in place. Set once from the
// --romfs argument; -1 while none was given.
int g_romfs_fd = -1;
uint64_t g_romfs_offset = 0;
uint64_t g_romfs_size = 0;
char g_romfs_spec[4096];

// The accepted priority and whether SetPriority answered; GetPriority stops before it because
// no saved page gives a default.
uint32_t g_priority = 0;
bool g_priority_set = false;

// The host directory of the save data and the SaveData archive's open handles.
char g_save_dir[4096] = "build/save";
// ASSUMPTION: the SaveData archive's file cap is 0x100000 bytes (the reference's cap; no saved
// page gives one); flips if a saved page or the game shows another.
constexpr uint32_t kSaveFileMax = 0x100000;
constexpr uint32_t kSaveArchives = 16;
uint64_t g_archives[kSaveArchives];
uint64_t g_archive_next = 1;
bool g_archive_changed = false;
constexpr size_t kHostPathSize = 4096 + 16 + 256;

// A save file session's name (KObject::p) and the priority FSFile:SetPriority set on it.
struct SaveFile {
  uint32_t priority;
  char name[0x100];
};

SaveFile* save_file_new(const char* name) {
  SaveFile* file = static_cast<SaveFile*>(malloc(sizeof *file));
  if (file == nullptr) return nullptr;
  file->priority = 0;
  const int n = snprintf(file->name, sizeof file->name, "%s", name);
  if (n < 0 || size_t(n) >= sizeof file->name) {
    free(file);
    return nullptr;
  }
  return file;
}

const char* save_file_name(const KObject* o) {
  const SaveFile* file = static_cast<const SaveFile*>(o->p);
  return file != nullptr ? file->name : "";
}

bool parse_u64(const char* text, uint64_t* out) {
  if (*text == 0) return false;
  int base = 10;
  if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    text += 2;
    if (*text == 0) return false;
  }
  uint64_t value = 0;
  for (; *text != 0; ++text) {
    unsigned digit;
    const char c = *text;
    if (c >= '0' && c <= '9')
      digit = unsigned(c - '0');
    else if (base == 16 && c >= 'a' && c <= 'f')
      digit = unsigned(c - 'a' + 10);
    else if (base == 16 && c >= 'A' && c <= 'F')
      digit = unsigned(c - 'A' + 10);
    else
      return false;
    if (digit >= unsigned(base)) return false;
    if (value > (~uint64_t(0) - digit) / unsigned(base)) return false;
    value = value * unsigned(base) + digit;
  }
  *out = value;
  return true;
}

bool ensure_dir(const char* path) {
  if (mkdir(path, 0777) == 0) return true;
  if (errno != EEXIST) return false;
  struct stat64 st;
  return stat64(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool make_dirs(const char* path) {
  char tmp[kHostPathSize];
  const size_t length = strlen(path);
  if (length == 0 || length >= sizeof tmp) return false;
  memcpy(tmp, path, length + 1);
  for (char* p = tmp + 1; *p != 0; ++p) {
    if (*p != '/') continue;
    *p = 0;
    if (!ensure_dir(tmp)) return false;
    *p = '/';
  }
  return ensure_dir(tmp);
}

void savedata_dir(char* out, size_t cap) {
  const int n = snprintf(out, cap, "%s/savedata", g_save_dir);
  if (n < 0 || size_t(n) >= cap) hle_stop("save directory name is too long");
}

void save_host_path(char* out, size_t cap, const char* name) {
  const int n = snprintf(out, cap, "%s/savedata%s", g_save_dir, name);
  if (n < 0 || size_t(n) >= cap) hle_stop("save path is too long");
}

void save_host_subdir_path(char* out, size_t cap, const char* name) {
  const int n = snprintf(out, cap, "%s/savedata/%s", g_save_dir, name);
  if (n < 0 || size_t(n) >= cap) hle_stop("save path is too long");
}

int archive_open(uint64_t handle) {
  if (handle == 0) return -1;
  for (uint32_t i = 0; i < kSaveArchives; ++i)
    if (g_archives[i] == handle) return int(i);
  return -1;
}

void archive_mark_changed() { g_archive_changed = true; }
void archive_clear_changed() { g_archive_changed = false; }

// Decode a UTF-16 save path: type UTF16, an even byte size from `min_size` to 0x200 including
// the NUL, descriptor (size << 14) | 2, and a guest buffer. The first unit is '/', the final
// unit is NUL, and between them are letters, digits, '_', '-', or '.' (not at the start of a
// component), with '/' separating components; any other unit stops with `what` in the message.
// An empty component ("//") stops too, except the first one with `empty_first`: OpenFile's
// "//<dir>/<name>" names "/<dir>/<name>". The game joins the root "/" and a name that begins
// with '/' that way once a save exists (#304; Azahar, unchanged, answers that call with success
// and a file handle, read through its GDB stub at the call's svc). `out` holds the path as sent.
// ASSUMPTION: these UTF-16 path bounds and character rules hold for this title, and an empty
// component occurs only where named above (the game was not seen to send one elsewhere or in
// another command); no saved page lists them; flips if a saved page or the game shows another.
void save_path_text(const char* what, uint32_t type, uint32_t size, uint32_t desc, uint32_t addr,
                    uint32_t min_size, char* out, bool empty_first = false) {
  if (type != 4 || size < min_size || size > 0x200 || size % 2 != 0 ||
      desc != ((size << 14) | 2) || !guest_range_ok(addr, size))
    hle_stop("%s path type %u size %u", what, unsigned(type), unsigned(size));
  const uint32_t chars = size / 2 - 1;
  for (uint32_t i = 0; i <= chars; ++i) {
    uint16_t c;
    memcpy(&c, reinterpret_cast<const char*>(static_cast<uintptr_t>(addr)) + 2 * i, 2);
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
    bool ok;
    if (i == chars)
      ok = c == 0;
    else if (i == 0)
      ok = c == '/';
    else if (c == '/')
      ok = out[i - 1] != '/' || (empty_first && i == 1);
    else
      ok = letter || (c == '.' && out[i - 1] != '/');
    if (!ok)
      hle_stop("%s path character %u of %u: 0x%04x", what, unsigned(i), unsigned(chars),
               unsigned(c));
    out[i] = char(c);
  }
  out[chars] = 0;
}

// True when `name` matches one path component of the UTF16 paths OpenFile reads: 1 to 254
// ASCII letters, digits, '_' or '-', with '.' allowed after the first character.
bool save_name_ok(const char* name) {
  const size_t n = strlen(name);
  if (n == 0 || n > 254) return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = name[i];
    const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!plain && !(c == '.' && i > 0)) return false;
  }
  return true;
}

// The number of non-empty components in a decoded path (root: 0, "/name": 1,
// "/dir/name": 2).
uint32_t save_path_components(const char* path) {
  uint32_t count = 0;
  bool in = false;
  for (const char* p = path + 1;; ++p) {
    if (*p == '/' || *p == 0) {
      if (in) {
        ++count;
        in = false;
      }
      if (*p == 0) break;
    } else {
      in = true;
    }
  }
  return count;
}

// True when a decoded SaveData file path names a file at the root ("/<name>") or one directory
// below it ("/<dir>/<name>"), with each component passing save_name_ok().
bool save_file_path_ok(const char* path) {
  if (path[0] != '/') return false;
  const char* slash = strchr(path + 1, '/');
  if (slash == nullptr) return save_name_ok(path + 1);
  if (strchr(slash + 1, '/') != nullptr) return false;
  char dir[0x100];
  const size_t n = size_t(slash - (path + 1));
  if (n == 0 || n >= sizeof dir) return false;
  memcpy(dir, path + 1, n);
  dir[n] = 0;
  return save_name_ok(dir) && save_name_ok(slash + 1);
}

// True when a decoded SaveData directory path is the root "/" or one directory below it
// ("/<dir>/"). `name` receives the directory component, empty for the root. With `bare`, the
// directory may also come without its last '/' ("/<dir>"), as OpenDirectory gets it when the
// game erases a save slot (played, issue #332).
// ASSUMPTION: "/<dir>" names the same directory as "/<dir>/"; no saved page gives the path
// forms; flips if a saved page or the game shows another answer to "/<dir>".
bool save_dir_path_ok(const char* path, char* name, size_t cap, bool bare = false) {
  const size_t n = strlen(path);
  if (n == 1 && path[0] == '/') {
    if (cap == 0) return false;
    name[0] = 0;
    return true;
  }
  if (n < 2 || path[0] != '/' || cap == 0) return false;
  const bool slash = path[n - 1] == '/';
  if ((!slash && !bare) || (slash && n < 3)) return false;
  const size_t len = n - (slash ? 2 : 1);
  if (memchr(path + 1, '/', len) != nullptr || len >= cap) return false;
  memcpy(name, path + 1, len);
  name[len] = 0;
  return save_name_ok(name);
}

struct FsDirEntry {
  char* name;           // without the leading slash
  uint64_t size;        // host file size at OpenDirectory, 0 for a directory
  uint32_t attributes;  // 0 for a file, 1 (Is Directory) for a directory
};

struct FsDirSnapshot {
  FsDirEntry* entries;
  uint32_t count;
};

void fs_dir_free(FsDirSnapshot* snap) {
  if (snap == nullptr) return;
  for (uint32_t i = 0; i < snap->count; ++i) free(snap->entries[i].name);
  free(snap->entries);
  free(snap);
}

// The entries directly in --save-dir/savedata (the root) or in its subdirectory `subdir` (one
// directory below the root), excluding "." and "..", in the order readdir gives them. The root
// may hold regular files and directories; a subdirectory only regular files. A non-regular
// entry or a name OpenFile's path rules reject stops by name.
// ASSUMPTION: the entries are snapshotted at OpenDirectory and have a fixed order for
// successive reads; no saved page gives an order, so tests look entries up by name rather than
// by position; flips if a saved page or the game shows an order requirement.
FsDirSnapshot* fs_dir_snapshot(const char* subdir) {
  const bool root = subdir == nullptr || subdir[0] == 0;
  char dir[kHostPathSize];
  if (root)
    savedata_dir(dir, sizeof dir);
  else
    save_host_subdir_path(dir, sizeof dir, subdir);
  DIR* d = opendir(dir);
  if (d == nullptr) hle_stop("OpenDirectory: cannot read %s", dir);
  FsDirSnapshot* snap = static_cast<FsDirSnapshot*>(malloc(sizeof *snap));
  if (snap == nullptr) hle_stop("OpenDirectory: out of memory");
  snap->entries = nullptr;
  snap->count = 0;
  uint32_t cap = 0;
  while (const dirent* e = readdir(d)) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    if (!save_name_ok(e->d_name))
      hle_stop("OpenDirectory %s: not a save file name", e->d_name);
    char path[kHostPathSize];
    const int n = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
    if (n < 0 || size_t(n) >= sizeof path)
      hle_stop("OpenDirectory %s: save path is too long", e->d_name);
    struct stat64 st;
    if (lstat64(path, &st) != 0) hle_stop("OpenDirectory %s: cannot stat", e->d_name);
    const bool is_dir = S_ISDIR(st.st_mode);
    if (is_dir && !root)
      hle_stop("OpenDirectory %s: directory inside a sub-directory", e->d_name);
    if (!S_ISREG(st.st_mode) && !(root && is_dir)) {
      if (root)
        hle_stop("OpenDirectory %s is not a regular file or directory", e->d_name);
      hle_stop("OpenDirectory %s is not a regular file", e->d_name);
    }
    if (snap->count == cap) {
      const uint32_t next = cap != 0 ? cap * 2 : 8;
      FsDirEntry* grown =
          static_cast<FsDirEntry*>(realloc(snap->entries, size_t(next) * sizeof *grown));
      if (grown == nullptr) hle_stop("OpenDirectory: out of memory");
      snap->entries = grown;
      cap = next;
    }
    char* name = strdup(e->d_name);
    if (name == nullptr) hle_stop("OpenDirectory: out of memory");
    snap->entries[snap->count].name = name;
    snap->entries[snap->count].size = is_dir ? 0 : uint64_t(st.st_size);
    snap->entries[snap->count].attributes = is_dir ? 1u : 0u;
    ++snap->count;
  }
  closedir(d);
  return snap;
}

// The path of an entry `name` of `sub` (empty: the save directory's root), for a stop line.
const char* format_entry_name(const char* sub, const char* name) {
  static char text[600];
  snprintf(text, sizeof text, "/%s%s%s", sub, sub[0] != 0 ? "/" : "", name);
  return text;
}

// One walk over the directory `fd` for FormatSaveData: the root of the save directory (`sub`
// empty) or its subdirectory `sub`. It names what it finds relative to `fd` and follows no link.
// Without `remove` it only checks: an entry that is neither a regular file nor, in the root, a
// directory stops by name. With `remove` it deletes the checked entries. Takes `fd` over.
void format_walk(int fd, const char* sub, bool remove) {
  DIR* d = fdopendir(fd);
  if (d == nullptr) hle_stop("FormatSaveData: cannot read /%s", sub);
  for (;;) {
    errno = 0;
    const dirent* e = readdir(d);
    if (e == nullptr) {
      if (errno != 0) hle_stop("FormatSaveData: cannot read /%s", sub);
      break;
    }
    const char* name = e->d_name;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
    struct stat64 st;
    if (fstatat64(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW) != 0)
      hle_stop("FormatSaveData: cannot stat %s", format_entry_name(sub, name));
    const bool is_dir = S_ISDIR(st.st_mode);
    // The port makes one directory level, so a deeper one is not its own.
    if (is_dir && sub[0] != 0)
      hle_stop("FormatSaveData %s: directory inside a sub-directory", format_entry_name(sub, name));
    if (!is_dir && !S_ISREG(st.st_mode))
      hle_stop("FormatSaveData %s is not a regular file or directory", format_entry_name(sub, name));
    if (is_dir) {
      const int inner = openat(dirfd(d), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (inner < 0) hle_stop("FormatSaveData: cannot open %s", format_entry_name(sub, name));
      format_walk(inner, name, remove);
    }
    if (remove && unlinkat(dirfd(d), name, is_dir ? AT_REMOVEDIR : 0) != 0)
      hle_stop("FormatSaveData: cannot delete %s", format_entry_name(sub, name));
  }
  closedir(d);
}

// Empties <save-dir>/savedata and keeps the directory. Everything is checked before the first
// entry is deleted, so a stop leaves the saves as they were.
void format_save_directory() {
  char dir[kHostPathSize];
  savedata_dir(dir, sizeof dir);
  for (int pass = 0; pass < 2; ++pass) {
    const int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) hle_stop("FormatSaveData: %s is not a directory", dir);
    format_walk(fd, "", pass == 1);
  }
}

// `n` bytes at `at` of the level-3 image; false when they do not lie inside it.
bool romfs_pread(uint64_t at, void* to, size_t n) {
  if (at > g_romfs_size || n > g_romfs_size - at) return false;
  for (size_t done = 0; done < n;) {
    const ssize_t r = pread64(g_romfs_fd, static_cast<char*>(to) + done, n - done,
                              off64_t(g_romfs_offset + at + done));
    if (r <= 0) return false;
    done += size_t(r);
  }
  return true;
}

// One metadata entry of a table (3dbrew "RomFS", "Directory Metadata Structure", "File Metadata
// Structure"): `words` words at `at` of the table, the last of them the name's length in bytes,
// the name (UTF-16) right after them. True when it lies inside the table and its name is the `n`
// ASCII characters at `name`.
bool romfs_entry(uint32_t table, uint32_t length, uint32_t at, uint32_t* w, uint32_t words,
                 const char* name, size_t n, bool* same) {
  const uint64_t head = uint64_t(words) * 4;
  if (at > length || head > length - at || !romfs_pread(uint64_t(table) + at, w, head))
    return false;
  const uint32_t bytes = w[words - 1];
  if (bytes > length - at - head) return false;
  *same = false;
  if (bytes != 2 * n) return true;
  uint16_t text[255];
  if (!romfs_pread(uint64_t(table) + at + head, text, bytes)) return false;
  for (size_t i = 0; i < n; ++i)
    if (text[i] != uint16_t(static_cast<unsigned char>(name[i]))) return true;
  *same = true;
  return true;
}

}  // namespace

bool fs_romfs_set(const char* spec, const char** why) {
  *why = "the file name is empty";
  const size_t length = strlen(spec);
  if (length == 0) return false;
  *why = "the file name is too long";
  if (length >= sizeof g_romfs_spec) return false;
  memcpy(g_romfs_spec, spec, length + 1);

  char* path = g_romfs_spec;
  uint64_t offset = 0, size = 0;
  bool has_range = false;
  char* size_text = strrchr(g_romfs_spec, ':');
  if (size_text != nullptr) {
    *size_text++ = 0;
    char* offset_text = strrchr(g_romfs_spec, ':');
    if (offset_text == nullptr) {
      *why = "expected <file>:<offset>:<size>";
      return false;
    }
    *offset_text++ = 0;
    if (path[0] == 0) {
      *why = "the file name is empty";
      return false;
    }
    if (!parse_u64(offset_text, &offset) || !parse_u64(size_text, &size) || size == 0) {
      *why = "expected <file>:<offset>:<size>";
      return false;
    }
    has_range = true;
  }
  if (path[0] == 0) {
    *why = "the file name is empty";
    return false;
  }
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    *why = "cannot open the file";
    return false;
  }
  struct stat64 st;
  if (fstat64(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
    close(fd);
    *why = "cannot open the file";
    return false;
  }
  const uint64_t total = uint64_t(st.st_size);
  if (!has_range) {
    size = total;
  } else if (offset > total || size > total - offset) {
    close(fd);
    *why = "the range does not lie inside the file";
    return false;
  }
  g_romfs_fd = fd;
  g_romfs_offset = offset;
  g_romfs_size = size;
  return true;
}

bool fs_romfs_given() { return g_romfs_fd >= 0; }

bool fs_romfs_file(const char* path, uint64_t* offset, uint64_t* size, const char** why) {
  *why = "an \"@ romfs\" anchor needs --romfs";
  if (g_romfs_fd < 0) return false;
  static char text[320];
  snprintf(text, sizeof text, "the RomFS has no file %s with data", path);
  *why = text;
  // 3dbrew "RomFS", "Level 3 Header Format": words 3/4 the directory metadata table's offset and
  // length, 7/8 the file metadata table's, 9 the file data's offset. The root directory is the
  // directory table's first entry (offset 0, its parent "self if Root"); every unused link is
  // 0xFFFFFFFF.
  uint32_t h[10];
  if (*path != '/' || !romfs_pread(0, h, sizeof h)) return false;
  const uint32_t dirs = h[3], dirs_length = h[4], files = h[7], files_length = h[8];
  // Every entry is at least 0x18 bytes: more steps than that is a loop in the links.
  uint32_t steps = (dirs_length + files_length) / 0x18 + 1;
  uint32_t dir = 0;
  for (const char* p = path + 1;;) {
    const char* slash = strchr(p, '/');
    const size_t n = slash != nullptr ? size_t(slash - p) : strlen(p);
    // A directory: parent, next sibling, first child directory, first file, next in the hash
    // bucket, name length. A file: parent, next sibling, the u64 data offset (from the file
    // data's offset), the u64 data size, next in the hash bucket, name length.
    uint32_t d[6], f[8];
    bool same = false;
    if (n == 0 || n > 255 || !romfs_entry(dirs, dirs_length, dir, d, 6, "", 0, &same)) return false;
    uint32_t at = slash != nullptr ? d[2] : d[3];
    for (;; at = slash != nullptr ? d[1] : f[1]) {
      if (at == 0xFFFFFFFFu || steps-- == 0) return false;
      const bool ok = slash != nullptr ? romfs_entry(dirs, dirs_length, at, d, 6, p, n, &same)
                                       : romfs_entry(files, files_length, at, f, 8, p, n, &same);
      if (!ok) return false;
      if (same) break;
    }
    if (slash != nullptr) {
      dir = at;
      p = slash + 1;
      continue;
    }
    const uint64_t begin = uint64_t(h[9]) + (f[2] | uint64_t(f[3]) << 32);
    const uint64_t bytes = f[4] | uint64_t(f[5]) << 32;
    if (bytes == 0 || begin > g_romfs_size || bytes > g_romfs_size - begin) return false;
    *offset = begin;
    *size = bytes;
    return true;
  }
}

bool fs_save_dir_set(const char* dir, const char** why) {
  const size_t length = strlen(dir);
  if (length == 0 || length >= sizeof g_save_dir) {
    *why = "the directory name is empty or too long";
    return false;
  }
  memcpy(g_save_dir, dir, length + 1);
  return true;
}

const char* fs_save_dir() { return g_save_dir; }

void fs_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x08610042:  // InitializeWithSdkVersion (3dbrew "FS:InitializeWithSdkVersion")
      // Word 1 is Version; the game sends 0x0b0502c8 (measured in the scratch run). The page
      // states no accepted Version, so another stops.
      if (cmd[1] != 0x0b0502c8u)
        hle_stop("fs:USER InitializeWithSdkVersion version 0x%08x", unsigned(cmd[1]));
      // Word 2 "Must be value 32 (ProcessId Header)" (the page, Request). The request header
      // 0x08610042 has two translate words: this descriptor in word 2 and the ProcessId in
      // word 3, which this port does not translate and the handler must not check.
      if (cmd[2] != 0x20u)
        hle_stop("fs:USER InitializeWithSdkVersion word 2 0x%08x", unsigned(cmd[2]));
      cmd[0] = ipc_header(0x861, 1, 0);
      cmd[1] = 0;  // result
      return;
    case 0x08620040:  // SetPriority (3dbrew "FS:SetPriority")
      // Word 1 is Priority; the game sends 0 (measured in the scratch run). The page states no
      // range or meaning for Priority.
      if (cmd[1] != 0)
        hle_stop("fs:USER SetPriority priority 0x%08x", unsigned(cmd[1]));
      g_priority = cmd[1];
      g_priority_set = true;
      // ASSUMPTION: priority 0 is the only accepted value and only answers GetPriority because
      // no priority scheduler exists here; flips if a saved page or the game shows another
      // accepted value or effect.
      cmd[0] = ipc_header(0x862, 1, 0);
      cmd[1] = 0;  // result
      return;
    case 0x08630000:  // GetPriority (3dbrew "FS:GetPriority"; header in "Filesystem services")
      if (!g_priority_set) hle_stop("fs:USER GetPriority before SetPriority");
      cmd[0] = ipc_header(0x863, 2, 0);
      cmd[1] = 0;           // result
      cmd[2] = g_priority;  // priority
      return;
    case 0x08030204: {  // OpenFileDirectly (3dbrew "FS:OpenFileDirectly")
      // Words: 1 transaction, 2 archive ID, 3/4 archive path type/size, 5/6 file path type/size,
      // 7 open flags, 8 attributes, 9/10 and 11/12 the two paths' descriptors and pointers.
      // Answered: archive 0x3 SelfNCCH, an EMPTY archive path, and a 0xC-byte BINARY file path
      // of zeros, "the main CXI RomFS", which is the level-3 image; open flags bit 0 Read only
      // (3dbrew "Filesystem services": Archives, PathType, RomFS, OpenFlags). Anything else
      // stops.
      if (cmd[2] != 3) hle_stop("OpenFileDirectly archive 0x%08x", unsigned(cmd[2]));
      if (cmd[3] != 1 || cmd[4] != 1 || cmd[9] != ((1u << 14) | 0x802))
        hle_stop("OpenFileDirectly archive path type %u size %u", unsigned(cmd[3]),
                 unsigned(cmd[4]));
      if (cmd[5] != 2 || cmd[6] != 12 || cmd[11] != ((12u << 14) | 2) ||
          !guest_range_ok(cmd[12], 12))
        hle_stop("OpenFileDirectly file path type %u size %u", unsigned(cmd[5]), unsigned(cmd[6]));
      uint32_t path[3];
      memcpy(path, reinterpret_cast<const void*>(static_cast<uintptr_t>(cmd[12])), sizeof path);
      if ((path[0] | path[1] | path[2]) != 0)
        hle_stop("OpenFileDirectly SelfNCCH file path %08x %08x %08x", unsigned(path[0]),
                 unsigned(path[1]), unsigned(path[2]));
      if (cmd[7] != 1 || cmd[8] != 0)
        hle_stop("OpenFileDirectly open flags 0x%08x attributes 0x%08x", unsigned(cmd[7]),
                 unsigned(cmd[8]));
      if (g_romfs_fd < 0) hle_stop("OpenFileDirectly RomFS: no --romfs was given");
      KObject* file = object_new(ObjKind::session);
      file->a = kServiceFsFile;
      file->b = 1u << 1;   // open flags 1, Read
      // Reply (the page, Response): header, result, word 2, the file session handle. Word 2 is
      // the handle's translate descriptor, 0x10: moved (3dbrew "IPC", Handle Translation).
      cmd[0] = ipc_header(0x803, 1, 2);
      cmd[1] = 0;       // result
      cmd[2] = 0x10;
      cmd[3] = handle_open(file);
      return;
    }
    case 0x080C00C2: {  // OpenArchive (3dbrew "FS:OpenArchive")
      // Words: 1 archive ID, 2/3 path type/size, 4 path descriptor, 5 path pointer. Only
      // archive 4 SaveData with the EMPTY archive path is answered.
      if (cmd[1] != 4) hle_stop("OpenArchive archive 0x%08x", unsigned(cmd[1]));
      if (cmd[2] != 1 || cmd[3] != 1 || cmd[4] != ((1u << 14) | 2))
        hle_stop("OpenArchive SaveData path type %u size %u", unsigned(cmd[2]), unsigned(cmd[3]));
      char dir[kHostPathSize];
      savedata_dir(dir, sizeof dir);
      if (!make_dirs(dir)) hle_stop("OpenArchive SaveData: cannot create %s", dir);
      uint32_t slot = kSaveArchives;
      for (uint32_t i = 0; i < kSaveArchives; ++i)
        if (g_archives[i] == 0) {
          slot = i;
          break;
        }
      if (slot == kSaveArchives) hle_stop("OpenArchive: 16 archives open");
      uint64_t handle = g_archive_next++;
      if (handle == 0) handle = g_archive_next++;
      g_archives[slot] = handle;
      // Reply (the page, Response): header, result, then the u64 archive handle in words 2-3.
      cmd[0] = ipc_header(0x80C, 3, 0);
      cmd[1] = 0;
      cmd[2] = uint32_t(handle);
      cmd[3] = uint32_t(handle >> 32);
      return;
    }
    case 0x080E0080: {  // CloseArchive (3dbrew "FS:CloseArchive")
      const uint64_t handle = uint64_t(cmd[1]) | (uint64_t(cmd[2]) << 32);
      const int slot = archive_open(handle);
      if (slot < 0)
        hle_stop("CloseArchive 0x%llx: not open", (unsigned long long)handle);
      bool last = true;
      for (uint32_t i = 0; i < kSaveArchives; ++i)
        if (uint32_t(slot) != i && g_archives[i] != 0) last = false;
      if (last && g_archive_changed)
        hle_stop("CloseArchive 0x%llx: uncommitted changes", (unsigned long long)handle);
      g_archives[slot] = 0;
      if (last) archive_clear_changed();
      cmd[0] = ipc_header(0x80E, 1, 0);
      cmd[1] = 0;
      return;
    }
    case 0x08090182: {  // CreateDirectory (3dbrew "FS:CreateDirectory")
      // Words: 1 transaction, 2-3 u64 archive handle, 4 path type, 5 path size, 6 attributes,
      // 7 path descriptor, 8 path pointer. Only attributes 0 and one directory below the root
      // ("/<dir>/") are answered.
      const uint64_t archive = uint64_t(cmd[2]) | (uint64_t(cmd[3]) << 32);
      if (archive_open(archive) < 0)
        hle_stop("CreateDirectory archive 0x%llx: not open", (unsigned long long)archive);
      if (cmd[6] != 0)
        hle_stop("CreateDirectory attributes 0x%08x", unsigned(cmd[6]));
      char path[0x100], name[0x100];
      save_path_text("CreateDirectory", cmd[4], cmd[5], cmd[7], cmd[8], 4, path);
      if (!save_dir_path_ok(path, name, sizeof name)) {
        if (save_path_components(path) > 1)
          hle_stop("CreateDirectory path %s: more than one directory level", path);
        hle_stop("CreateDirectory path %s: not a directory path", path);
      }
      if (name[0] == 0)
        hle_stop("CreateDirectory path %s: the archive root already exists", path);
      char host[kHostPathSize];
      save_host_subdir_path(host, sizeof host, name);
      if (mkdir(host, 0777) != 0) {
        if (errno == EEXIST) hle_stop("CreateDirectory %s: already exists", path);
        hle_stop("CreateDirectory: cannot create %s", host);
      }
      archive_mark_changed();
      // Reply (the page, Response): header 0x08090040, result code.
      cmd[0] = ipc_header(0x809, 1, 0);
      cmd[1] = 0;  // result
      return;
    }
    case 0x080B0102: {  // OpenDirectory (3dbrew "FS:OpenDirectory")
      // Words: 1-2 u64 archive handle, 3 path type, 4 path size, 5 path descriptor,
      // 6 path pointer. An open SaveData archive's UTF16 root "/" or one directory below it
      // ("/<dir>/" or "/<dir>") is answered.
      const uint64_t archive = uint64_t(cmd[1]) | (uint64_t(cmd[2]) << 32);
      if (archive_open(archive) < 0)
        hle_stop("OpenDirectory archive 0x%llx: not open", (unsigned long long)archive);
      char path[0x100], name[0x100];
      save_path_text("OpenDirectory", cmd[3], cmd[4], cmd[5], cmd[6], 4, path);
      if (!save_dir_path_ok(path, name, sizeof name, true)) {
        if (save_path_components(path) > 1)
          hle_stop("OpenDirectory path %s: more than one directory level", path);
        hle_stop("OpenDirectory path %s: not a directory path", path);
      }
      FsDirSnapshot* snap = nullptr;
      if (name[0] == 0) {
        snap = fs_dir_snapshot(nullptr);
      } else {
        char host[kHostPathSize];
        save_host_subdir_path(host, sizeof host, name);
        struct stat64 st;
        if (lstat64(host, &st) != 0) {
          if (errno != ENOENT) hle_stop("OpenDirectory: cannot stat %s", host);
          // ASSUMPTION: 0xC8804478, the code of a missing file; the game checks only the sign
          // (docs/titles/msr.md, section 13); flips if a saved page or the game shows another
          // code.
          cmd[0] = ipc_header(0x80b, 1, 0);
          cmd[1] = 0xC8804478u;
          return;
        }
        if (!S_ISDIR(st.st_mode)) hle_stop("OpenDirectory %s: not a directory", name);
        snap = fs_dir_snapshot(name);
      }
      KObject* dir = object_new(ObjKind::session);
      dir->a = kServiceFsDir;
      dir->b = 0;
      dir->c = 0;
      dir->p = snap;
      // ASSUMPTION: the FS:OpenDirectory page lists only response indices 0, 1 and 3, so word 2
      // = 0x10 and header 0x080b0042 follow the saved FS:OpenFile reply shape; flips if a saved
      // page or the game shows another.
      cmd[0] = ipc_header(0x80b, 1, 2);
      cmd[1] = 0;       // result
      cmd[2] = 0x10;
      cmd[3] = handle_open(dir);
      return;
    }
    case 0x080201C2: {  // OpenFile (3dbrew "FS:OpenFile")
      // Words: 1 transaction, 2-3 archive handle, 4/5 path type/size, 6 open flags, 7
      // attributes, 8 path descriptor, 9 path pointer. Only flags 1 Read and 6 Write|Create are
      // answered.
      const uint64_t archive = uint64_t(cmd[2]) | (uint64_t(cmd[3]) << 32);
      if (archive_open(archive) < 0)
        hle_stop("OpenFile archive 0x%llx: not open", (unsigned long long)archive);
      const uint32_t flags = cmd[6];
      if ((flags != 1 && flags != 6) || cmd[7] != 0)
        hle_stop("OpenFile open flags 0x%x attributes 0x%x", unsigned(flags),
                 unsigned(cmd[7]));
      char sent[0x100];
      save_path_text("OpenFile", cmd[4], cmd[5], cmd[8], cmd[9], 6, sent, true);
      // An empty first component names nothing: the file, its host path, the open-file record
      // and the anchor all use the path without it.
      const char* name = sent[1] == '/' ? sent + 1 : sent;
      if (!save_file_path_ok(name)) {
        if (save_path_components(name) > 2)
          hle_stop("OpenFile path %s: more than one directory level", name);
        hle_stop("OpenFile path %s: not a file path", name);
      }
      hid_input_open_seen(name);   // an "@ open" anchor of --input-script
      char path[kHostPathSize];
      save_host_path(path, sizeof path, name);
      const int mode = flags == 1 ? O_RDONLY : O_WRONLY | O_CREAT;
      struct stat64 st;
      const bool exists = lstat64(path, &st) == 0;
      const int fd = open(path, mode | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
      if (fd < 0) {
        if (errno != ENOENT) hle_stop("OpenFile: cannot open %s", path);
        // ASSUMPTION: 0xC8804478 is the result of opening a missing save file; no saved page
        // gives the code and the imported test uses it; flips if a saved page or the game
        // shows another code.
        cmd[0] = ipc_header(0x802, 1, 0);
        cmd[1] = 0xC8804478u;
        return;
      }
      if (fstat64(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        hle_stop("OpenFile: %s is not a file", path);
      }
      if (flags == 6 && !exists) archive_mark_changed();
      KObject* file = object_new(ObjKind::session);
      file->a = kServiceFsFile;
      file->b = flags << 1;
      file->c = uint32_t(fd) + 1;
      file->p = save_file_new(name);
      if (file->p == nullptr) {
        close(fd);
        hle_stop("OpenFile: out of memory");
      }
      cmd[0] = ipc_header(0x802, 1, 2);
      cmd[1] = 0;
      cmd[2] = 0x10;
      cmd[3] = handle_open(file);
      return;
    }
    case 0x08040142: {  // DeleteFile (3dbrew "FS:DeleteFile")
      const uint64_t archive = uint64_t(cmd[2]) | (uint64_t(cmd[3]) << 32);
      if (archive_open(archive) < 0)
        hle_stop("DeleteFile archive 0x%llx: not open", (unsigned long long)archive);
      char name[0x100];
      save_path_text("DeleteFile", cmd[4], cmd[5], cmd[6], cmd[7], 6, name);
      if (!save_file_path_ok(name)) {
        if (save_path_components(name) > 2)
          hle_stop("DeleteFile path %s: more than one directory level", name);
        hle_stop("DeleteFile path %s: not a file path", name);
      }
      for (const KObject* o = objects_first(); o != nullptr; o = o->live_next)
        if (o->kind == ObjKind::session && o->a == kServiceFsFile && o->c != 0 &&
            (o->b & 1) == 0 && o->p != nullptr && strcmp(save_file_name(o), name) == 0)
          hle_stop("DeleteFile %s: still open as a file", name);
      char path[kHostPathSize];
      save_host_path(path, sizeof path, name);
      struct stat64 st;
      if (lstat64(path, &st) != 0) {
        if (errno == ENOENT) hle_stop("DeleteFile %s: no such file", name);
        hle_stop("DeleteFile: cannot stat %s", path);
      }
      if (!S_ISREG(st.st_mode)) hle_stop("DeleteFile: %s is not a file", path);
      if (unlink(path) != 0) hle_stop("DeleteFile: cannot unlink %s", path);
      archive_mark_changed();
      cmd[0] = ipc_header(0x804, 1, 0);
      cmd[1] = 0;
      return;
    }
    case 0x08060142: {  // DeleteDirectory (3dbrew "FS:DeleteDirectory")
      // Words: 1 transaction, 2-3 u64 archive handle, 4 path type, 5 path size, 6 path
      // descriptor, 7 path pointer. Only an empty directory one level below the root is
      // answered; the game sends it after it has deleted a save slot's files.
      const uint64_t archive = uint64_t(cmd[2]) | (uint64_t(cmd[3]) << 32);
      if (archive_open(archive) < 0)
        hle_stop("DeleteDirectory archive 0x%llx: not open", (unsigned long long)archive);
      char path[0x100], name[0x100];
      save_path_text("DeleteDirectory", cmd[4], cmd[5], cmd[6], cmd[7], 4, path);
      if (!save_dir_path_ok(path, name, sizeof name, true) || name[0] == 0)
        hle_stop("DeleteDirectory path %s: not a directory below the root", path);
      char host[kHostPathSize];
      save_host_subdir_path(host, sizeof host, name);
      // rmdir follows no link and takes only an empty directory. The page gives no result
      // codes and the game was seen to delete only what is there and empty, so the rest stops.
      if (rmdir(host) != 0) {
        if (errno == ENOENT) hle_stop("DeleteDirectory %s: no such directory", path);
        if (errno == ENOTEMPTY || errno == EEXIST)
          hle_stop("DeleteDirectory %s: not empty", path);
        if (errno == ENOTDIR) hle_stop("DeleteDirectory %s: not a directory", path);
        hle_stop("DeleteDirectory: cannot delete %s", host);
      }
      archive_mark_changed();
      // Reply (the page, Response): header, result code.
      cmd[0] = ipc_header(0x806, 1, 0);
      cmd[1] = 0;  // result
      return;
    }
    case 0x084C0242: {  // FormatSaveData (3dbrew "FS:FormatSaveData")
      // Words: 1 archive ID, 2/3 path type/size, 4 block size, 5 directories, 6 files, 7/8
      // directory/file bucket counts, 9 (u8) duplicate data, 10 path descriptor, 11 path
      // pointer. Only archive 4 SaveData with the EMPTY path is answered, with the block size
      // and the two maximums the game sends; the port keeps no limits, so others stop. The
      // bucket counts (9 and 0x43) shape the console's hash tables only and are not looked at.
      // The duplicate flag is 0 from the script function at 0x0022f9ac, which only the
      // game's debug menu calls, and 1 from its mount error path (read in its code); only the
      // low byte of word 9 is written. The words were measured by calling the game's own format
      // function under gdb (issue #332).
      if (cmd[1] != 4) hle_stop("FormatSaveData archive 0x%08x", unsigned(cmd[1]));
      if (cmd[2] != 1 || cmd[3] != 1 || cmd[10] != ((1u << 14) | 2))
        hle_stop("FormatSaveData path type %u size %u", unsigned(cmd[2]), unsigned(cmd[3]));
      if (cmd[4] != 0x200 || cmd[5] != 8 || cmd[6] != 0x40 || (cmd[9] & 0xFF) > 1)
        hle_stop("FormatSaveData block size 0x%x directories %u files %u duplicate %u",
                 unsigned(cmd[4]), unsigned(cmd[5]), unsigned(cmd[6]), unsigned(cmd[9] & 0xFF));
      // ASSUMPTION: a file or directory session is not open across a format; no saved page
      // says what becomes of one; flips if the game is seen to keep one open here.
      for (const KObject* o = objects_first(); o != nullptr; o = o->live_next) {
        if (o->kind != ObjKind::session || (o->b & 1) != 0) continue;
        if (o->a == kServiceFsFile && o->c != 0)
          hle_stop("FormatSaveData: %s still open as a file", save_file_name(o));
        if (o->a == kServiceFsDir) hle_stop("FormatSaveData: a directory is still open");
      }
      // The open archive handles stay as they are: the game formats with its SaveData archive
      // open, its own mount call afterwards is refused as already mounted (its code), and it
      // goes on with that handle.
      format_save_directory();
      // ASSUMPTION: a format takes effect at once and leaves nothing to commit, so the changes
      // before it are no longer pending; flips if a saved page or the game shows otherwise.
      archive_clear_changed();
      // Reply (the page, Response): header, result code.
      cmd[0] = ipc_header(0x84C, 1, 0);
      cmd[1] = 0;  // result
      return;
    }
    case 0x080D0144: {  // ControlArchive (3dbrew "FS:ControlArchive")
      // Words: 1-2 archive handle, 3 action, 4/5 input/output sizes, 6/7 input descriptor and
      // pointer, 8/9 output descriptor and pointer. Action 0 commits save data changes.
      const uint64_t handle = uint64_t(cmd[1]) | (uint64_t(cmd[2]) << 32);
      if (archive_open(handle) < 0)
        hle_stop("ControlArchive 0x%llx: not open", (unsigned long long)handle);
      if (cmd[3] != 0 || cmd[4] != 1 || cmd[5] != 1 || cmd[6] != 0x1Au || cmd[8] != 0x1Cu)
        hle_stop("ControlArchive action %u input 0x%x output 0x%x", unsigned(cmd[3]),
                 unsigned(cmd[4]), unsigned(cmd[5]));
      archive_clear_changed();
      cmd[0] = ipc_header(0x80D, 1, 0);
      cmd[1] = 0;
      return;
    }
    default:
      hle_stop("service fs:USER command 0x%08x", unsigned(cmd[0]));
  }
}

// A directory session opened by OpenDirectory. KObject::b bit 0 is set once the game has sent
// Close; KObject::p is its FsDirSnapshot; KObject::c is the read cursor.
void fs_dir_request(KObject* dir, uint32_t* cmd) {
  if ((dir->b & 1) != 0) hle_stop("directory command 0x%08x after Close", unsigned(cmd[0]));
  switch (cmd[0]) {
    case 0x08010042: {  // Read (3dbrew "FSDir:Read")
      // Words: 1 Entry Count, 2 descriptor of an (Entry Count * 0x228)-byte write-only buffer,
      // 3 Entry Output Pointer. The saved FSFile:Read page's buffer descriptor is
      // (Size << 4) | 0xC, and this title's FSDir:Read wrapper builds the same
      // (docs/titles/msr.md, section 13). The descriptor holds the byte count in bits 4-31.
      const uint32_t count = cmd[1];
      if (count > 0xFFFFFFFFu / 0x228u)
        hle_stop("FSDir Read entry count 0x%08x: 0x228-byte product overflows", unsigned(count));
      const uint32_t bytes = count * 0x228u;
      if (bytes > 0x0FFFFFFFu || cmd[2] != ((bytes << 4) | 0xCu))
        hle_stop("FSDir Read descriptor 0x%08x for 0x%x bytes", unsigned(cmd[2]),
                 unsigned(bytes));
      if (!guest_range_ok(cmd[3], bytes))
        hle_stop("FSDir Read into 0x%08x, 0x%x bytes: not guest memory", unsigned(cmd[3]),
                 unsigned(bytes));
      if (!guest_range_writable(cmd[3], bytes))
        hle_stop("FSDir Read into 0x%08x, 0x%x bytes: read-only memory", unsigned(cmd[3]),
                 unsigned(bytes));
      FsDirSnapshot* snap = static_cast<FsDirSnapshot*>(dir->p);
      if (snap == nullptr) hle_stop("FSDir Read: directory has no snapshot");
      if (dir->c > snap->count)
        hle_stop("FSDir Read: cursor 0x%08x past %u entries", unsigned(dir->c),
                 unsigned(snap->count));
      const uint32_t remaining = snap->count - dir->c;
      const uint32_t actual = count < remaining ? count : remaining;
      // DirectoryEntry (3dbrew "Filesystem services", DirectoryEntry): 0x0 0x20C UTF-16 Entry
      // Name, 0x20C 0xA short filename name, 0x216 4 short filename extension, 0x21A 1 Always 1,
      // 0x21B 1 Reserved, 0x21C 4 Attributes (bit 0 Is Directory, 1 Is Hidden, 2 Is Archive,
      // 3 Is Read-Only), 0x220 8 Entry Size.
      // ASSUMPTION: the 8.3 short filename name/extension at +0x20C/+0x216 are zero, and
      // Attributes at +0x21C are zero for regular SaveData files and 1 (Is Directory) for a
      // directory; the page gives the offsets and bit names but not which 8.3 names or other
      // attribute bits SaveData entries carry; flips if a saved page or the game shows
      // otherwise.
      for (uint32_t i = 0; i < actual; ++i) {
        const FsDirEntry& e = snap->entries[dir->c + i];
        uint8_t* out =
            reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(cmd[3])) + size_t(i) * 0x228;
        memset(out, 0, 0x228);
        const size_t length = strlen(e.name);
        for (size_t k = 0; k < length; ++k) {
          const uint16_t unit = uint16_t(static_cast<unsigned char>(e.name[k]));
          memcpy(out + 2 * k, &unit, 2);
        }
        out[0x21A] = 1;
        memcpy(out + 0x21C, &e.attributes, sizeof e.attributes);
        memcpy(out + 0x220, &e.size, sizeof e.size);
      }
      dir->c += actual;
      cmd[0] = ipc_header(0x801, 2, 0);
      cmd[1] = 0;       // result
      cmd[2] = actual;  // actual entry count
      return;
    }
    case 0x08020000:  // Close (3dbrew "FSDir:Close")
      dir->b |= 1;
      fs_dir_free(static_cast<FsDirSnapshot*>(dir->p));
      dir->p = nullptr;
      dir->c = 0;
      // ASSUMPTION: the FSDir:Close page gives only "Header code" and "Result code", so the
      // header value follows the existing FS reply pattern; flips if a saved page or the game
      // shows another.
      cmd[0] = ipc_header(0x802, 1, 0);
      cmd[1] = 0;  // result
      return;
    default:
      hle_stop("service fs:USER directory command 0x%08x", unsigned(cmd[0]));
  }
}

// A file session opened by OpenFileDirectly (RomFS) or OpenFile (SaveData). KObject::b: bit 0 is
// set once the game has sent Close (the handle itself goes with CloseHandle), bits 1-3 are the
// open flags. KObject::c: 0 for a RomFS file, else the host descriptor plus 1. KObject::p: for a
// save file, its priority and "/name" (SaveFile).
void fs_file_request(KObject* file, uint32_t* cmd) {
  if ((file->b & 1) != 0) hle_stop("file command 0x%08x after Close", unsigned(cmd[0]));
  const uint32_t flags = file->b >> 1;
  const bool save = file->c != 0;
  if ((cmd[0] == 0x080200C2 && (flags & 1) == 0) ||
      ((cmd[0] == 0x08050080 || cmd[0] == 0x08030102) && (flags & 2) == 0))
    hle_stop("file command 0x%08x on a file opened with flags 0x%x", unsigned(cmd[0]),
             unsigned(flags));
  switch (cmd[0]) {
    case 0x080200C2: {  // Read (3dbrew "FSFile:Read")
      // Words 1-2 the u64 file offset, 3 the size, 4 "(Size << 4) | 0xC" (a buffer mapping
      // the server writes, 3dbrew "IPC", Buffer Mapping Translation), 5 the buffer.
      const uint64_t offset = cmd[1] | uint64_t(cmd[2]) << 32;
      const uint32_t size = cmd[3];
      if (size > 0x0FFFFFFF || cmd[4] != ((size << 4) | 0xC))
        hle_stop("FSFile Read descriptor 0x%08x for 0x%x bytes", unsigned(cmd[4]), unsigned(size));
      int fd = g_romfs_fd;
      uint64_t base = g_romfs_offset;
      uint64_t total = g_romfs_size;
      if (save) {
        fd = int(file->c) - 1;
        base = 0;
        struct stat64 st;
        if (fstat64(fd, &st) != 0)
          hle_stop("FSFile Read: the save file cannot be read");
        total = uint64_t(st.st_size);
      }
      if (offset > total || size > total - offset)
        hle_stop("FSFile Read 0x%x bytes at 0x%llx beyond the %s (0x%llx bytes)", unsigned(size),
                 (unsigned long long)offset, save ? "save file" : "RomFS image",
                 (unsigned long long)total);
      if (!guest_range_ok(cmd[5], size))
        hle_stop("FSFile Read into 0x%08x, 0x%x bytes: not guest memory", unsigned(cmd[5]),
                 unsigned(size));
      if (!guest_range_writable(cmd[5], size))
        hle_stop("FSFile Read into 0x%08x, 0x%x bytes: read-only memory", unsigned(cmd[5]),
                 unsigned(size));
      char* to = reinterpret_cast<char*>(static_cast<uintptr_t>(cmd[5]));
      // --capture's write tracking: the kernel writes the bytes, so no fault marks them.
      const uint64_t t0 = capture_measure_clock();
      capture_will_write(cmd[5], size);
      const uint64_t t1 = capture_measure_clock();
      for (uint32_t done = 0; done < size;) {
        const ssize_t n = pread64(fd, to + done, size - done,
                                  off64_t(base + offset + done));
        if (n <= 0)
          hle_stop("FSFile Read: the %s gave no data at 0x%llx",
                   save ? "save file" : "RomFS file", (unsigned long long)(offset + done));
        done += uint32_t(n);
      }
      capture_measure_read(size, t0, t1);
      if (!save) hid_input_romfs_read_seen(offset, size);   // an "@ romfs" anchor of --input-script
      // Reply (the page, Response): header, result, "Total read data".
      cmd[0] = ipc_header(0x802, 2, 0);
      cmd[1] = 0;  // result
      cmd[2] = size;
      return;
    }
    case 0x08040000: {  // GetSize (3dbrew "FSFile:GetSize"): no request words
      // The game asks a save file it has just opened read-only (#304); on the RomFS it was not
      // seen, so it stops there.
      if (!save) hle_stop("FSFile GetSize on a RomFS file");
      struct stat64 st;
      if (fstat64(int(file->c) - 1, &st) != 0)
        hle_stop("FSFile GetSize: the save file cannot be read");
      const uint64_t size = uint64_t(st.st_size);
      // Reply (the page, Response): header, result, then the u64 file size in words 2-3.
      cmd[0] = ipc_header(0x804, 3, 0);
      cmd[1] = 0;  // result
      cmd[2] = uint32_t(size);
      cmd[3] = uint32_t(size >> 32);
      return;
    }
    case 0x08050080: {  // SetSize (3dbrew "FSFile:SetSize")
      const uint64_t size = uint64_t(cmd[1]) | (uint64_t(cmd[2]) << 32);
      if (size > kSaveFileMax)
        hle_stop("FSFile SetSize 0x%llx: above 0x%llx", (unsigned long long)size,
                 (unsigned long long)kSaveFileMax);
      const int fd = int(file->c) - 1;
      if (ftruncate64(fd, off64_t(size)) != 0)
        hle_stop("FSFile SetSize: the save file cannot be resized");
      archive_mark_changed();
      cmd[0] = ipc_header(0x805, 1, 0);
      cmd[1] = 0;
      return;
    }
    case 0x08030102: {  // Write (3dbrew "FSFile:Write")
      // Words 1-2 offset, 3 size, 4 write option, 5 "(Size << 4) | 0xA", 6 data pointer.
      // WriteOption 0x101 sets Flush and Update Time Stamp, and 0x10001 sets Flush and the
      // reserved byte 2 (3dbrew "Filesystem services", WriteOption); the game sends 0x10001
      // (measured in the scratch run) as well as 0x101. The host write is made at once.
      // ASSUMPTION: reserved byte 2 changes nothing; flips if a saved page or the game shows
      // otherwise.
      const uint64_t offset = uint64_t(cmd[1]) | (uint64_t(cmd[2]) << 32);
      const uint32_t size = cmd[3];
      const int fd = int(file->c) - 1;
      if (size > 0x0FFFFFFF || cmd[5] != ((size << 4) | 0xA))
        hle_stop("FSFile Write descriptor 0x%08x for 0x%x bytes", unsigned(cmd[5]),
                 unsigned(size));
      if (cmd[4] != 0x101u && cmd[4] != 0x10001u)
        hle_stop("FSFile Write option 0x%x", unsigned(cmd[4]));
      struct stat64 st;
      if (fstat64(fd, &st) != 0)
        hle_stop("FSFile Write: the save file cannot be read");
      const uint64_t total = uint64_t(st.st_size);
      if (offset > total)
        hle_stop("FSFile Write 0x%x bytes at 0x%llx beyond the save file (0x%llx bytes)",
                 unsigned(size), (unsigned long long)offset, (unsigned long long)total);
      // ASSUMPTION: a SaveData file opened with Write grows on a write past its end; the game
      // writes into a new file of size 0 without SetSize (3 files at the title menu); flips if
      // a saved page or the game shows a fixed size.
      if (!guest_range_ok(cmd[6], size))
        hle_stop("FSFile Write from 0x%08x, 0x%x bytes: not guest memory", unsigned(cmd[6]),
                 unsigned(size));
      const char* from = reinterpret_cast<const char*>(static_cast<uintptr_t>(cmd[6]));
      for (uint32_t done = 0; done < size;) {
        const ssize_t n = pwrite64(fd, from + done, size - done, off64_t(offset + done));
        if (n <= 0)
          hle_stop("FSFile Write: the save file took no data at 0x%llx",
                   (unsigned long long)(offset + done));
        done += uint32_t(n);
      }
      archive_mark_changed();
      cmd[0] = ipc_header(0x803, 2, 0);
      cmd[1] = 0;
      cmd[2] = size;
      return;
    }
    case 0x080A0040: {  // SetPriority (3dbrew "FSFile:SetPriority")
      // Word 1 is Priority; the reply has the header and result only.
      if (!save || file->p == nullptr) hle_stop("FSFile SetPriority on a RomFS file");
      static_cast<SaveFile*>(file->p)->priority = cmd[1];
      // ASSUMPTION: the priority changes no result; flips if a saved page says otherwise.
      cmd[0] = ipc_header(0x80A, 1, 0);
      cmd[1] = 0;  // result
      return;
    }
    case 0x08080000:  // Close (3dbrew "FSFile:Close"): header and result
      file->b |= 1;
      if (save) {
        close(int(file->c) - 1);
        file->c = 0;
      }
      free(file->p);
      file->p = nullptr;
      cmd[0] = ipc_header(0x808, 1, 0);
      cmd[1] = 0;  // result
      return;
    default:
      hle_stop("service fs:USER file command 0x%08x", unsigned(cmd[0]));
  }
}

// --- savestates (state.h) ---------------------------------------------------------------------
// Stored: the open archives and the next archive handle; each open save file's priority and name
// (its session is an OBJECT record: flags in b; its host descriptor is not stored). The save
// files themselves are copied into the state (<dir>/savedata/, state.cpp), and a load copies
// them into its own --save-dir, which must not hold any yet, and reopens every open save file
// by its name with its flags. The RomFS image is the loading run's own --romfs.
namespace {
char g_fs_why[512];
bool state_name_ok(const char* name) {
  return memchr(name, '\0', 256) != nullptr && fs_save_name_ok(name);
}
}  // namespace

const char* fs_savedata_dir() {
  static char dir[kHostPathSize];
  savedata_dir(dir, sizeof dir);
  return dir;
}

bool fs_save_name_ok(const char* name) {
  return name != nullptr && strlen(name) <= 255 && save_file_path_ok(name);
}

void fs_state_save(StateFs* s) {
  *s = StateFs{};
  for (uint32_t i = 0; i < 16; ++i) s->archives[i] = g_archives[i];
  s->archive_next = g_archive_next;
  s->priority = g_priority;
  s->priority_set = g_priority_set ? 1 : 0;
  s->archive_changed = g_archive_changed ? 1 : 0;
}

uint32_t fs_state_files(StateFsFile* out, uint32_t max) {
  uint32_t n = 0;
  for (const KObject* o = objects_first(); o != nullptr && n < max; o = o->live_next) {
    if (o->kind != ObjKind::session || o->a != kServiceFsFile || o->c == 0 || (o->b & 1) != 0) continue;
    StateFsFile& f = out[n++];
    f = StateFsFile{};
    f.object = o->index;
    f.priority = o->p != nullptr ? static_cast<const SaveFile*>(o->p)->priority : 0;
    snprintf(f.name, sizeof f.name, "%s", save_file_name(o));
  }
  return n;
}

const char* fs_state_check(const StateFs& s, const StateFsFile* files, uint32_t files_n,
                           const StateObject* objects, uint32_t n) {
  // Archive handles: OpenArchive hands out g_archive_next and counts up from 1, so every open
  // one is below the next, and none twice. SetPriority accepts only 0; the two flags are 0 or 1.
  // A change can be pending after the last archive closed while an open save file session still
  // exists (or after it closes), so the archive-changed flag needs no open archive and survives
  // a load.
  bool ok = s.archive_next >= 1;
  for (uint32_t i = 0; ok && i < 16; ++i) {
    ok = s.archives[i] < s.archive_next;
    for (uint32_t j = 0; ok && j < i; ++j) ok = s.archives[i] == 0 || s.archives[i] != s.archives[j];
  }
  if (!ok || s.priority != 0 || s.priority_set > 1 || s.archive_changed > 1 || s.pad != 0)
    return "the fs:USER record is malformed";
  for (uint32_t k = 0; k < files_n; ++k) {
    const StateFsFile& f = files[k];
    const StateObject* o = f.object < n ? &objects[f.object] : nullptr;
    if (o == nullptr || o->kind != uint32_t(ObjKind::session) || o->a != kServiceFsFile || o->c == 0 ||
        (o->b & 1) != 0 || !state_name_ok(f.name))
      return "an FSFILE record is malformed";
    for (uint32_t j = 0; j < k; ++j)
      if (files[j].object == f.object) return "an FSFILE record is malformed";
  }
  // Every file session as OpenFileDirectly (RomFS: c 0, Read) or OpenFile (c the descriptor + 1,
  // Read or Write|Create) makes it, bit 0 set by Close; an open save file has its FSFILE record.
  // A directory session (OpenDirectory) is stored only once FSDir:Close has set bit 0 and
  // cleared its c (an open one holds its snapshot pointer, refused at the save).
  for (uint32_t i = 0; i < n; ++i) {
    const StateObject& o = objects[i];
    if (o.kind != uint32_t(ObjKind::session)) continue;
    if (o.a == kServiceFsDir) {
      if (o.b != 1 || o.c != 0) {
        snprintf(g_fs_why, sizeof g_fs_why,
                 "object %u is an fs:USER directory no OpenDirectory could have left", unsigned(i));
        return g_fs_why;
      }
      continue;
    }
    if (o.a != kServiceFsFile) continue;
    const uint32_t flags = o.b >> 1;
    bool named = false;
    for (uint32_t k = 0; k < files_n; ++k) named |= files[k].object == i;
    snprintf(g_fs_why, sizeof g_fs_why, "object %u is an fs:USER file no OpenFile could have left", unsigned(i));
    if (flags != 1 && flags != 6) return g_fs_why;
    if (o.c != 0) {
      if ((o.b & 1) == 0 && !named) return g_fs_why;
    } else if (named) {
      return g_fs_why;
    } else if (flags == 6) {
      if ((o.b & 1) == 0) return g_fs_why;
    } else if ((o.b & 1) == 0) {
      if (!fs_romfs_given()) return "the state has the RomFS open: give --romfs";
    }
  }
  return nullptr;
}

const char* fs_state_load(const StateFs& s, const StateFsFile* files, uint32_t files_n,
                          KObject* const* objects, uint32_t n) {
  for (uint32_t i = 0; i < 16; ++i) g_archives[i] = s.archives[i];
  g_archive_next = s.archive_next;
  g_priority = s.priority;
  g_priority_set = s.priority_set != 0;
  g_archive_changed = s.archive_changed != 0;
  for (uint32_t i = 0; i < n; ++i) {
    KObject* o = objects[i];
    if (o->kind == ObjKind::session && o->a == kServiceFsFile) {
      o->c = 0;
      o->p = nullptr;
    }
  }
  char base[kHostPathSize];
  savedata_dir(base, sizeof base);
  for (uint32_t k = 0; k < files_n; ++k) {
    KObject* o = objects[files[k].object];
    char path[kHostPathSize];
    const int written = snprintf(path, sizeof path, "%s%.*s", base, int(sizeof files[k].name), files[k].name);
    if (written < 0 || size_t(written) >= sizeof path) return "save path is too long";
    const int mode = (o->b >> 1) == 1 ? O_RDONLY : O_WRONLY | O_CREAT;
    const int fd = open(path, mode | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
    struct stat64 st;
    if (fd < 0 || fstat64(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
      if (fd >= 0) close(fd);
      snprintf(g_fs_why, sizeof g_fs_why, "cannot reopen the save file %s", path);
      return g_fs_why;
    }
    SaveFile* info = save_file_new(files[k].name);
    if (info == nullptr) {
      close(fd);
      return "out of memory";
    }
    info->priority = files[k].priority;
    o->c = uint32_t(fd) + 1;
    o->p = info;
  }
  return nullptr;
}
