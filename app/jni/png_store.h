// A PNG file of RGB pixels without a compressor (the in-game menu's screenshot, app.cpp): the
// image data goes into deflate's stored blocks ("non-compressed blocks", BTYPE 00) inside a zlib
// stream, so the file is as large as its pixels and any viewer opens it. The formats are the
// PNG specification's (signature, IHDR, IDAT, IEND, the CRC of each chunk, filter type 0 per
// scanline), RFC 1950 (the zlib header and the Adler-32 of the data) and RFC 1951 (a stored
// block: one header byte, LEN and its one's complement as 16-bit little-endian, the bytes).
// Pure but for the file it writes; tests/app/t_menu.cpp reads one back.
#ifndef APP_JNI_PNG_STORE_H
#define APP_JNI_PNG_STORE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace png_store {

inline uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
  crc = ~crc;
  for (size_t i = 0; i < n; ++i) {
    crc ^= p[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}
inline uint32_t adler32(uint32_t adler, const uint8_t* p, size_t n) {
  uint32_t a = adler & 0xFFFF, b = adler >> 16;
  for (size_t i = 0; i < n; ++i) {
    a = (a + p[i]) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}
inline void be32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
inline bool chunk(FILE* f, const char type[4], const uint8_t* data, uint32_t n) {
  uint8_t head[8], tail[4];
  be32(head, n);
  memcpy(head + 4, type, 4);
  be32(tail, crc32(crc32(0, head + 4, 4), data, n));
  return fwrite(head, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n) &&
         fwrite(tail, 1, 4, f) == 4;
}

// Writes `rgb` (width x height pixels, 3 bytes each, the top row first) to `path`.
inline bool write(const char* path, const uint8_t* rgb, uint32_t width, uint32_t height) {
  if (width == 0 || height == 0) return false;
  const size_t line = 1 + size_t(width) * 3, raw = line * height;  // a filter byte, then the row
  const size_t blocks = (raw + 65534) / 65535;
  const size_t zsize = 2 + raw + blocks * 5 + 4;
  if (zsize > 0x7FFFFFFFu) return false;
  uint8_t* z = static_cast<uint8_t*>(malloc(zsize));
  uint8_t* scan = static_cast<uint8_t*>(malloc(raw));
  if (z == nullptr || scan == nullptr) {
    free(z), free(scan);
    return false;
  }
  for (uint32_t y = 0; y < height; ++y) {
    scan[y * line] = 0;  // filter type 0: none
    memcpy(scan + y * line + 1, rgb + size_t(y) * width * 3, size_t(width) * 3);
  }
  size_t at = 0;
  z[at++] = 0x78, z[at++] = 0x01;  // deflate, a 32 K window; the check bits make it a multiple of 31
  for (size_t done = 0; done < raw;) {
    const size_t n = raw - done > 65535 ? 65535 : raw - done;
    z[at++] = done + n == raw ? 1 : 0;  // BFINAL, BTYPE 00
    z[at++] = uint8_t(n), z[at++] = uint8_t(n >> 8);
    z[at++] = uint8_t(~n), z[at++] = uint8_t(~n >> 8);
    memcpy(z + at, scan + done, n);
    at += n, done += n;
  }
  be32(z + at, adler32(1, scan, raw));
  at += 4;
  free(scan);
  FILE* f = fopen(path, "wb");
  bool ok = f != nullptr;
  if (ok) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint8_t ihdr[13];
    be32(ihdr, width), be32(ihdr + 4, height);
    ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = 0, ihdr[11] = 0, ihdr[12] = 0;  // 8 bits, RGB
    ok = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) &&
         chunk(f, "IDAT", z, uint32_t(at)) && chunk(f, "IEND", nullptr, 0);
    ok = (fclose(f) == 0) && ok;
  }
  free(z);
  return ok;
}

}  // namespace png_store

#endif  // APP_JNI_PNG_STORE_H
