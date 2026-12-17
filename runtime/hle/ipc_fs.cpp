// The file system service "fs:USER" and the RomFS file sessions it opens.
// Request and reply layouts: 3dbrew "FS:InitializeWithSdkVersion"
// (https://www.3dbrew.org/wiki/FS:InitializeWithSdkVersion), "FS:SetPriority"
// (https://www.3dbrew.org/wiki/FS:SetPriority), "FS:GetPriority"
// (https://www.3dbrew.org/wiki/FS:GetPriority), "FS:OpenFileDirectly"
// (https://www.3dbrew.org/wiki/FS:OpenFileDirectly), "FSFile:Read"
// (https://www.3dbrew.org/wiki/FSFile:Read), "FSFile:Close"
// (https://www.3dbrew.org/wiki/FSFile:Close), and "Filesystem services"
// (https://www.3dbrew.org/wiki/Filesystem_services). These pages are listed in
// docs/reference/SOURCES.md.
// ASSUMPTION: the FS pages do not give a reply header value, so a reply uses the request's
// command id with one normal word per non-handle reply field and the translate count of its
// moved handles (0 when none; 2 for OpenFileDirectly's file handle), as srv: does (3dbrew "IPC",
// https://www.3dbrew.org/wiki/IPC); flips if a saved page or the game shows another header.
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "handles.h"
#include "ipc.h"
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

// One number of --romfs's range, decimal or 0x-hex; the whole text, nothing after it.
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
    default:
      hle_stop("service fs:USER command 0x%08x", unsigned(cmd[0]));
  }
}

// A RomFS file session opened by OpenFileDirectly. KObject::b: bit 0 is set once the game has
// sent Close (the handle itself goes with CloseHandle), bits 1-3 are the open flags.
void fs_file_request(KObject* file, uint32_t* cmd) {
  if ((file->b & 1) != 0) hle_stop("file command 0x%08x after Close", unsigned(cmd[0]));
  const uint32_t flags = file->b >> 1;
  if (cmd[0] == 0x080200C2 && (flags & 1) == 0)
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
      // How the server answers a read past the end is not on a saved page: that stops.
      if (offset > g_romfs_size || size > g_romfs_size - offset)
        hle_stop("FSFile Read 0x%x bytes at 0x%llx beyond the RomFS image (0x%llx bytes)",
                 unsigned(size), (unsigned long long)offset, (unsigned long long)g_romfs_size);
      if (!guest_range_ok(cmd[5], size))
        hle_stop("FSFile Read into 0x%08x, 0x%x bytes: not guest memory", unsigned(cmd[5]),
                 unsigned(size));
      if (!guest_range_writable(cmd[5], size))
        hle_stop("FSFile Read into 0x%08x, 0x%x bytes: read-only memory", unsigned(cmd[5]),
                 unsigned(size));
      char* to = reinterpret_cast<char*>(static_cast<uintptr_t>(cmd[5]));
      for (uint32_t done = 0; done < size;) {
        const ssize_t n = pread64(g_romfs_fd, to + done, size - done,
                                  off64_t(g_romfs_offset + offset + done));
        if (n <= 0)
          hle_stop("FSFile Read: the RomFS file gave no data at 0x%llx",
                   (unsigned long long)(offset + done));
        done += uint32_t(n);
      }
      // Reply (the page, Response): header, result, "Total read data".
      cmd[0] = ipc_header(0x802, 2, 0);
      cmd[1] = 0;  // result
      cmd[2] = size;
      return;
    }
    case 0x08080000:  // Close (3dbrew "FSFile:Close"): header and result
      file->b |= 1;
      cmd[0] = ipc_header(0x808, 1, 0);
      cmd[1] = 0;  // result
      return;
    default:
      hle_stop("service fs:USER file command 0x%08x", unsigned(cmd[0]));
  }
}
