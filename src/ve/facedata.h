// ViceEditor - recorded faces: the numbers a face is shaped from (facetrack.h), per
// person and sample, and how they are kept in a clip. Nothing here touches the game.
//
// A value is matched by its id, never by its place: a stand-in's frame can be laid
// out another way. The block comes last in the file, where 0.1.4 and older stop reading.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ve::face {

constexpr uint16_t kRest = 0xFFFF; // not set: the game's own default
constexpr size_t kMostIds = 256;

// 16-bit floats: a value's range isn't known, and they keep three digits anywhere.
inline uint16_t pack(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  if (u == 0xFFFFFFFFu) return kRest;
  const uint32_t sign = u >> 16 & 0x8000u;
  if (!(f == f)) return kRest;
  const float a = std::fabs(f);
  if (a >= 65504.f) return uint16_t(sign | 0x7BFFu);
  if (a < 6.1035156e-5f) return uint16_t(sign | uint32_t(a * 16777216.f + 0.5f)); // tiny ones
  u &= 0x7FFFFFFFu;
  u += 0x1000u; // rounded
  return uint16_t(sign | ((u - 0x38000000u) >> 13));
}
inline float unpack(uint16_t h) {
  uint32_t u = 0xFFFFFFFFu;
  float f;
  if (h != kRest) {
    const uint32_t e = h >> 10 & 31u, m = h & 1023u;
    if (!e) {
      f = float(m) / 16777216.f;
      return h & 0x8000u ? -f : f;
    }
    u = uint32_t(h & 0x8000u) << 16 | (e + 112u) << 23 | m << 13;
  }
  memcpy(&f, &u, 4);
  return f;
}

struct Id {
  uint32_t id = 0;
  uint8_t second = 0, floats = 1; // of the second kind; 1 or 2 numbers
  uint16_t pad = 0;
  bool operator==(const Id &o) const { return id == o.id && second == o.second && floats == o.floats; }
};
static_assert(sizeof(Id) == 8, "in the file");

inline size_t width(const std::vector<Id> &ids) {
  size_t n = 0;
  for (const Id &i : ids) n += i.floats;
  return n;
}

// One moment of one face.
struct Now {
  std::vector<Id> ids;
  std::vector<uint16_t> v;
};

// Someone's face over time, while it is made up of the same ids.
struct Track {
  uint16_t entity = 0;
  std::vector<Id> ids;
  std::vector<float> t;
  std::vector<uint16_t> v; // width(ids) for each time
};

// Adds a sample. One that says the same as the last is left out; a hold keeps the
// next change from being drawn out over the gap.
class Recorder {
public:
  void clear() { m_tracks.clear(); m_open.clear(); }
  void add(uint16_t entity, float t, const Now &now) {
    const size_t w = width(now.ids);
    if (!w || now.v.size() != w) return;
    Open *o = nullptr;
    for (Open &x : m_open)
      if (x.entity == entity) o = &x;
    if (!o) {
      m_open.push_back({entity, SIZE_MAX, 0.f, false});
      o = &m_open.back();
    }
    if (o->track == SIZE_MAX || !(m_tracks[o->track].ids == now.ids)) {
      o->track = m_tracks.size();
      o->held = false;
      m_tracks.push_back({entity, now.ids, {}, {}});
    }
    Track &k = m_tracks[o->track];
    if (!k.t.empty() && memcmp(&k.v[k.v.size() - w], now.v.data(), w * 2) == 0) {
      o->last = t;
      o->held = true;
      return;
    }
    if (o->held) {
      k.t.push_back(o->last);
      const std::vector<uint16_t> same(k.v.end() - ptrdiff_t(w), k.v.end());
      k.v.insert(k.v.end(), same.begin(), same.end());
      o->held = false;
    }
    k.t.push_back(t);
    k.v.insert(k.v.end(), now.v.begin(), now.v.end());
  }
  const std::vector<Track> &tracks() const { return m_tracks; }

private:
  struct Open { uint16_t entity; size_t track; float last; bool held; };
  std::vector<Track> m_tracks;
  std::vector<Open> m_open;
};

// The face at t, between two samples. False: none known then.
inline bool at(const std::vector<Track> &tracks, uint16_t entity, float t, Now &out) {
  const Track *k = nullptr;
  for (const Track &x : tracks)
    if (x.entity == entity && !x.t.empty() && (!k || x.t.front() <= t + 1e-4f)) k = &x; // in time order
  if (!k) return false;
  const size_t w = width(k->ids);
  size_t b = size_t(std::upper_bound(k->t.begin(), k->t.end(), t) - k->t.begin()), a = b ? b - 1 : 0;
  if (b >= k->t.size()) b = k->t.size() - 1;
  out.ids = k->ids;
  out.v.assign(k->v.begin() + ptrdiff_t(a * w), k->v.begin() + ptrdiff_t((a + 1) * w));
  const float gap = k->t[b] - k->t[a];
  if (gap <= 0.f) return true;
  const float f = (t - k->t[a]) / gap;
  for (size_t i = 0; i < w; ++i) {
    const uint16_t x = out.v[i], y = k->v[b * w + i];
    if (x == y) continue;
    if (x == kRest || y == kRest) out.v[i] = f < 0.5f ? x : y; // nothing between set and not set
    else out.v[i] = pack(unpack(x) + (unpack(y) - unpack(x)) * f);
  }
  return true;
}

// In the file, after "FAC1" and its size: u16 version, u16 id lists, each u16 count,
// u16 0, ids; u32 tracks, each u16 entity, u16 list, u32 samples, each f32 time, a bit
// for every number that changed, those numbers.
constexpr uint16_t kVersion = 1;
inline std::vector<uint8_t> write(const std::vector<Track> &tracks) {
  std::vector<uint8_t> o;
  auto put = [&](const void *p, size_t n) { o.insert(o.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n); };
  auto u16 = [&](size_t v) { const uint16_t x = uint16_t(v); put(&x, 2); };
  auto u32 = [&](size_t v) { const uint32_t x = uint32_t(v); put(&x, 4); };
  std::vector<const std::vector<Id> *> lists;
  std::vector<size_t> which;
  for (const Track &k : tracks) {
    size_t l = 0;
    while (l < lists.size() && !(*lists[l] == k.ids)) ++l;
    if (l == lists.size()) lists.push_back(&k.ids);
    which.push_back(l);
  }
  if (lists.size() > 0xFFFF) return {};
  u16(kVersion);
  u16(lists.size());
  for (const auto *l : lists) {
    u16(l->size());
    u16(0);
    put(l->data(), l->size() * sizeof(Id));
  }
  u32(tracks.size());
  for (size_t i = 0; i < tracks.size(); ++i) {
    const Track &k = tracks[i];
    const size_t w = width(k.ids);
    u16(k.entity);
    u16(which[i]);
    u32(k.t.size());
    std::vector<uint16_t> last(w, 0);
    std::vector<uint8_t> mask((w + 7) / 8);
    for (size_t s = 0; s < k.t.size(); ++s) {
      const uint16_t *v = &k.v[s * w];
      std::fill(mask.begin(), mask.end(), uint8_t(0));
      for (size_t n = 0; n < w; ++n)
        if (v[n] != last[n]) mask[n / 8] |= uint8_t(1u << (n % 8));
      put(&k.t[s], 4);
      put(mask.data(), mask.size());
      for (size_t n = 0; n < w; ++n)
        if (v[n] != last[n]) put(&v[n], 2), last[n] = v[n];
    }
  }
  return o;
}
inline bool read(const uint8_t *p, size_t size, std::vector<Track> &out) {
  out.clear();
  const uint8_t *const end = p + size;
  auto get = [&](void *to, size_t n) {
    if (size_t(end - p) < n) return false;
    memcpy(to, p, n);
    p += n;
    return true;
  };
  auto fail = [&] { out.clear(); return false; };
  uint16_t version = 0, lists = 0;
  if (!get(&version, 2) || version != kVersion || !get(&lists, 2)) return fail();
  std::vector<std::vector<Id>> ids(lists);
  for (auto &l : ids) {
    uint16_t n = 0, pad = 0;
    if (!get(&n, 2) || !get(&pad, 2) || !n || n > kMostIds) return fail();
    l.resize(n);
    if (!get(l.data(), n * sizeof(Id))) return fail();
    for (const Id &i : l)
      if (i.floats < 1 || i.floats > 2) return fail();
  }
  uint32_t tracks = 0;
  if (!get(&tracks, 4)) return fail();
  for (uint32_t i = 0; i < tracks; ++i) {
    uint16_t entity = 0, list = 0;
    uint32_t samples = 0;
    if (!get(&entity, 2) || !get(&list, 2) || !get(&samples, 4) || list >= lists) return fail();
    Track k;
    k.entity = entity;
    k.ids = ids[list];
    const size_t w = width(k.ids);
    std::vector<uint16_t> last(w, 0);
    std::vector<uint8_t> mask((w + 7) / 8);
    if (uint64_t(samples) * (4 + mask.size()) > uint64_t(end - p)) return fail(); // more than there is
    for (uint32_t s = 0; s < samples; ++s) {
      float t = 0;
      if (!get(&t, 4) || !get(mask.data(), mask.size()) || !(t == t) || (!k.t.empty() && t < k.t.back())) return fail();
      for (size_t n = 0; n < w; ++n)
        if (mask[n / 8] >> (n % 8) & 1)
          if (!get(&last[n], 2)) return fail();
      k.t.push_back(t);
      k.v.insert(k.v.end(), last.begin(), last.end());
    }
    out.push_back(std::move(k));
  }
  return true;
}

} // namespace ve::face
