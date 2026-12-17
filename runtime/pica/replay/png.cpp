// PNG writer and reader for 8-bit RGBA with stored deflate blocks (png.h). The PNG and
// zlib/deflate format facts are marked ASSUMPTION where used: png.h for the CRC-32 and writer or
// reader layout, and kSignature, kStored, adler32(), raw_size(), chunks(), inflate_stored() and
// write() below.
#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace png {
namespace {

// ASSUMPTION: the PNG signature is the 8 bytes 137, 80, 78, 71, 13, 10, 26, 10; no saved page
// here covers PNG. Flips if a PNG from another implementation (tests/pica/make-png.py) has
// another signature or rejects this one.
constexpr uint8_t kSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
constexpr uint32_t kMaxSide = 16384;  // our own bound, so that sizes cannot overflow
// ASSUMPTION: a deflate stored block's LEN and NLEN are 16-bit little-endian complements, so the
// largest stored block holds 65535 bytes; no saved page here covers deflate. Flips if a stored
// block from Python's zlib (tests/pica/make-png.py at level 0) or another implementation violates
// this size or header layout.
constexpr uint32_t kStored = 65535;

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
void put_be32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}

// ASSUMPTION: zlib's Adler-32 of the uncompressed data is the two sums modulo 65521 (`a` from 1,
// `b` from 0), returned as b << 16 | a; no saved page here covers zlib. Flips if a stored stream
// from Python's zlib (tests/pica/make-png.py) has an Adler-32 this function does not match.
uint32_t adler32(const uint8_t* p, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n; ++i) {
    a = (a + p[i]) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

// The filtered scanlines: per row a filter type byte 0 (None), then the row's pixels.
// ASSUMPTION: PNG scanlines are each one filter-type byte followed by the row's pixel bytes, and
// filter type 0 (None) leaves them unchanged; no saved page here covers PNG. Flips if a PNG from
// another implementation (tests/pica/make-png.py writes filter 0 rows) has another row layout.
size_t raw_size(uint32_t w, uint32_t h) { return size_t(h) * (1 + size_t(w) * 4); }

bool chunk(FILE* f, const char type[4], const uint8_t* data, uint32_t size) {
  uint8_t head[8], tail[4];
  put_be32(head, size);
  memcpy(head + 4, type, 4);
  put_be32(tail, crc32(data, size, crc32(head + 4, 4)));
  return fwrite(head, 1, 8, f) == 8 && (size == 0 || fwrite(data, 1, size, f) == size) &&
         fwrite(tail, 1, 4, f) == 4;
}

// The whole file, at most 1 GiB. Returns nullptr or what failed.
const char* load(const char* path, uint8_t** file, size_t* size) {
  FILE* f = fopen(path, "rb");
  if (f == nullptr) return "cannot open the file";
  long end = -1;
  if (fseek(f, 0, SEEK_END) == 0) end = ftell(f);
  if (end > 0 && end < (1L << 30) && fseek(f, 0, SEEK_SET) == 0) {
    *file = static_cast<uint8_t*>(malloc(size_t(end)));
    if (*file != nullptr && fread(*file, 1, size_t(end), f) == size_t(end)) *size = size_t(end);
  }
  fclose(f);
  if (*size == 0) {
    free(*file);
    *file = nullptr;
    return "cannot read the file";
  }
  return nullptr;
}

// The chunks: IHDR first, the IDAT data concatenated into `z`, IEND last; ancillary chunks
// (first letter lower case) are skipped, any other critical chunk is refused.
// ASSUMPTION: a PNG chunk is a big-endian length, 4-byte type, data and CRC over type and data;
// a type with an upper-case first letter is critical; IHDR is 13 bytes with width, height, bit
// depth 8, colour type 6 (RGBA) and compression, filter and interlace 0; concatenated IDAT data
// is the zlib stream and IEND ends the file. No saved page here covers PNG; flips if a PNG from
// another implementation (tests/pica/make-png.py) has another chunk layout or this reader
// refuses it.
const char* chunks(const uint8_t* file, size_t size, uint32_t* w, uint32_t* h, uint8_t* z,
                   size_t* zsize) {
  if (size < 8 || memcmp(file, kSignature, 8) != 0) return "not a PNG file (signature)";
  for (size_t at = 8;;) {
    if (size - at < 12 || be32(file + at) > size - at - 12) return "a chunk runs past the end of the file";
    const uint32_t n = be32(file + at);
    const uint8_t* type = file + at + 4;
    const uint8_t* data = type + 4;
    if (crc32(type, 4 + size_t(n)) != be32(data + n)) return "a chunk's CRC does not match";
    at += 12 + size_t(n);
    if (type == file + 12) {
      if (memcmp(type, "IHDR", 4) != 0 || n != 13 || data[8] != 8 || data[9] != 6 ||
          data[10] != 0 || data[11] != 0 || data[12] != 0)
        return "not 8-bit RGBA without interlace (IHDR)";
      *w = be32(data), *h = be32(data + 4);
      if (*w == 0 || *h == 0 || *w > kMaxSide || *h > kMaxSide)
        return "the image is empty or larger than 16384 pixels on a side";
    } else if (memcmp(type, "IDAT", 4) == 0) {
      memcpy(z + *zsize, data, n);
      *zsize += n;
    } else if (memcmp(type, "IEND", 4) == 0) {
      return nullptr;
    } else if (type[0] >= 'A' && type[0] <= 'Z') {
      return "a critical chunk other than IHDR, IDAT, IEND";
    }
  }
}

// The zlib stream: deflate without a preset dictionary, stored blocks only, then Adler-32 of
// exactly `raw` bytes of scanlines.
// ASSUMPTION: a zlib stream starts with CMF (low nibble 8, deflate) and FLG such that
// CMF * 256 + FLG is a multiple of 31 and bit 0x20 is clear (no preset dictionary); each stored
// deflate block starts with BFINAL in bit 0 and BTYPE 00 in bits 1-2, then little-endian LEN,
// its complement NLEN and the block's bytes, and a final big-endian Adler-32 follows. No saved
// page here covers zlib or deflate; flips if a stored stream from Python's zlib
// (tests/pica/make-png.py) has another header or block layout.
const char* inflate_stored(const uint8_t* z, size_t zsize, uint8_t* scan, size_t raw) {
  if (zsize < 6 || (z[0] & 0x0F) != 8 || (z[0] * 256 + z[1]) % 31 != 0 || (z[1] & 0x20) != 0)
    return "not a zlib stream of deflate data without a dictionary";
  size_t got = 0;
  for (size_t p = 2;;) {
    if (p >= zsize || ((z[p] >> 1) & 3) != 0)
      return "a compressed deflate block: only stored blocks are read";
    const bool last = z[p] & 1;
    if (zsize - p < 5 || (z[p + 1] | z[p + 2] << 8) != (~(z[p + 3] | z[p + 4] << 8) & 0xFFFF))
      return "a stored block is cut or its LEN and NLEN disagree";
    const size_t n = z[p + 1] | z[p + 2] << 8;
    if (zsize - p - 5 < n || raw - got < n) return "the image data is larger than the image";
    memcpy(scan + got, z + p + 5, n);
    got += n, p += 5 + n;
    if (last) {
      if (got != raw) return "the image data is smaller than the image";
      if (zsize - p < 4 || be32(z + p) != adler32(scan, got))
        return "the Adler-32 checksum is missing or does not match";
      return nullptr;
    }
  }
}

}  // namespace

void release(Image* image) {
  free(image->rgba);
  *image = Image{};
}

uint32_t crc32(const uint8_t* bytes, size_t size, uint32_t crc) {
  static uint32_t table[256];
  if (table[1] == 0) {
    for (uint32_t n = 0; n < 256; ++n) {
      uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[n] = c;
    }
  }
  crc = ~crc;
  for (size_t i = 0; i < size; ++i) crc = table[(crc ^ bytes[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

bool write(const char* path, const Image& image, const char** why) {
  const uint32_t w = image.width, h = image.height;
  *why = "the image is empty or larger than 16384 pixels on a side";
  if (w == 0 || h == 0 || w > kMaxSide || h > kMaxSide) return false;
  // The scanlines, then the zlib stream around them: CMF 0x78 (deflate, 32K window), FLG 0x01
  // (CMF * 256 + FLG is a multiple of 31, no dictionary), stored blocks, Adler-32.
  // ASSUMPTION: this CMF/FLG header, the stored-block header (BFINAL/BTYPE, little-endian LEN
  // and NLEN) and the big-endian Adler-32 are as this writer emits and inflate_stored() reads;
  // no saved page here covers zlib/deflate. Flips if another zlib or PNG implementation rejects
  // the files this writer emits.
  const size_t raw = raw_size(w, h), blocks = (raw + kStored - 1) / kStored;
  const size_t zsize = 2 + raw + 5 * blocks + 4;
  uint8_t* scan = static_cast<uint8_t*>(malloc(raw));
  uint8_t* z = static_cast<uint8_t*>(malloc(zsize));
  *why = "out of memory";
  if (scan == nullptr || z == nullptr) {
    free(scan), free(z);
    return false;
  }
  for (uint32_t y = 0; y < h; ++y) {
    scan[size_t(y) * (1 + w * 4)] = 0;
    memcpy(scan + size_t(y) * (1 + w * 4) + 1, image.rgba + size_t(y) * w * 4, size_t(w) * 4);
  }
  size_t at = 0;
  z[at++] = 0x78, z[at++] = 0x01;
  for (size_t done = 0; done < raw;) {
    const uint32_t n = uint32_t(raw - done < kStored ? raw - done : kStored);
    z[at++] = done + n == raw ? 1 : 0;  // BFINAL, BTYPE 00 (no compression)
    z[at++] = uint8_t(n), z[at++] = uint8_t(n >> 8);
    z[at++] = uint8_t(~n), z[at++] = uint8_t(~n >> 8);
    memcpy(z + at, scan + done, n);
    at += n, done += n;
  }
  put_be32(z + at, adler32(scan, raw));
  at += 4;
  uint8_t ihdr[13];
  put_be32(ihdr, w), put_be32(ihdr + 4, h);
  ihdr[8] = 8, ihdr[9] = 6, ihdr[10] = 0, ihdr[11] = 0, ihdr[12] = 0;  // 8-bit truecolour+alpha
  FILE* f = fopen(path, "wb");
  bool ok = f != nullptr && fwrite(kSignature, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) &&
            chunk(f, "IDAT", z, uint32_t(at)) && chunk(f, "IEND", nullptr, 0);
  if (f != nullptr && fclose(f) != 0) ok = false;
  free(scan), free(z);
  *why = "cannot write the file";
  return ok;
}

bool read(const char* path, Image* image, const char** why) {
  uint8_t* file = nullptr;
  size_t size = 0;
  *why = load(path, &file, &size);
  if (*why != nullptr) return false;
  uint8_t* z = static_cast<uint8_t*>(malloc(size));  // the IDAT data is smaller than the file
  size_t zsize = 0;
  uint32_t w = 0, h = 0;
  *why = z == nullptr ? "out of memory" : chunks(file, size, &w, &h, z, &zsize);
  free(file);
  const size_t raw = raw_size(w, h);
  uint8_t* scan = *why == nullptr ? static_cast<uint8_t*>(malloc(raw)) : nullptr;
  if (*why == nullptr) *why = scan == nullptr ? "out of memory" : inflate_stored(z, zsize, scan, raw);
  free(z);
  uint8_t* rgba = *why == nullptr ? static_cast<uint8_t*>(malloc(raw - h)) : nullptr;
  if (*why == nullptr && rgba == nullptr) *why = "out of memory";
  for (uint32_t y = 0; *why == nullptr && y < h; ++y) {
    const uint8_t* row = scan + size_t(y) * (1 + w * 4);
    if (row[0] != 0) *why = "a row filter other than 0 (None)";
    else memcpy(rgba + size_t(y) * w * 4, row + 1, size_t(w) * 4);
  }
  free(scan);
  if (*why != nullptr) {
    free(rgba);
    return false;
  }
  image->width = w, image->height = h, image->rgba = rgba;
  return true;
}

}  // namespace png
