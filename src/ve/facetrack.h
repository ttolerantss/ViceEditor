// ViceEditor - the face in a ped's animation frame. Up close a face is shaped from
// numbers in the frame, not from bones: float tracks named facialTranslation. The
// frame's layout has a table of its tracks. Reading only what the layout allows;
// callers guard the memory (SEH), so nothing here has a destructor.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ve::facetrack {

constexpr uint32_t kFacial = 0x364D3BDBu, kSecond = 0x833288FBu; // the second kind's name isn't known
constexpr size_t kMax = 256;
constexpr uint32_t kUnset = 0xFFFFFFFFu;

struct Track { uint32_t id; uint16_t at; uint8_t floats, second; };

template <class T> T get(const uint8_t *p, size_t off) { T v; memcpy(&v, p + off, sizeof(T)); return v; }

inline uint64_t signature(const uint8_t *layout) { return get<uint64_t>(layout, 0x28); }
inline uint32_t frameFloats(const uint8_t *layout) { return get<uint32_t>(layout, 0x34) / 4u; }

// The facial tracks of a layout: how many, into out (at most kMax).
inline size_t find(const uint8_t *layout, Track *out) {
  const uint8_t *table = get<const uint8_t *>(layout, 0);
  const uint32_t count = get<uint32_t>(layout, 0x30), floats = frameFloats(layout);
  if (!table || !count || count > 65536u || !floats || floats > 65536u) return 0;
  size_t n = 0;
  for (uint32_t i = 0; i < count && n < kMax; ++i) {
    const uint8_t *e = table + size_t(i) * 12;
    const uint64_t key = get<uint64_t>(e, 0);
    const uint32_t track = uint32_t(key >> 32);
    if (track != kFacial && track != kSecond) continue;
    const uint8_t type = e[8], width = type == 4 ? 1 : type == 3 ? 2 : 0;
    const uint16_t at = get<uint16_t>(e, 10);
    if (!width || uint32_t(at) + width > floats) continue;
    out[n++] = {uint32_t(key), at, width, uint8_t(track == kSecond)};
  }
  return n;
}

} // namespace ve::facetrack
