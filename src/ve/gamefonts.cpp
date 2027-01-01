// ViceEditor - the game's own UI typefaces (see gamefonts.h).
#include "gamefonts.h"
#include "paths.h"
#include "../runner.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <tuple>

namespace ve::gamefonts {
namespace {

// ---- Inflate (RFC 1950 / 1951), written for this file -----------------------

struct BitIn {
  const uint8_t *p;
  size_t n, pos = 0;
  uint32_t buf = 0;
  int cnt = 0;
  bool err = false;
  BitIn(const uint8_t *d, size_t len) : p(d), n(len) {}
  uint32_t bits(int k) { // LSB first
    uint32_t v = buf;
    while (cnt < k) {
      if (pos >= n) { err = true; return 0; }
      v |= uint32_t(p[pos++]) << cnt;
      cnt += 8;
    }
    buf = v >> k;
    cnt -= k;
    return v & ((1u << k) - 1u);
  }
};

struct Huff {
  short count[16];
  short symbol[320];
};

bool build(Huff &h, const short *len, int n) {
  memset(h.count, 0, sizeof(h.count));
  for (int i = 0; i < n; ++i) h.count[len[i]]++;
  short offs[16];
  offs[1] = 0;
  for (int l = 1; l < 15; ++l) offs[l + 1] = short(offs[l] + h.count[l]);
  for (int i = 0; i < n; ++i)
    if (len[i]) h.symbol[offs[len[i]]++] = short(i);
  return true;
}

int decode(BitIn &s, const Huff &h) {
  int code = 0, first = 0, index = 0;
  for (int l = 1; l <= 15; ++l) {
    code |= int(s.bits(1));
    int count = h.count[l];
    if (code - count < first) return h.symbol[index + (code - first)];
    index += count;
    first += count;
    first <<= 1;
    code <<= 1;
    if (s.err) return -1;
  }
  return -1;
}

const short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                             193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(BitIn &s, std::vector<uint8_t> &out, const Huff &lit, const Huff &dist, size_t limit) {
  for (;;) {
    int sym = decode(s, lit);
    if (sym < 0 || s.err) return false;
    if (sym < 256) {
      out.push_back(uint8_t(sym));
    } else if (sym == 256) {
      return true;
    } else {
      sym -= 257;
      if (sym >= 29) return false;
      size_t len = size_t(kLenBase[sym]) + s.bits(kLenExtra[sym]);
      int ds = decode(s, dist);
      if (ds < 0 || ds >= 30) return false;
      size_t d = size_t(kDistBase[ds]) + s.bits(kDistExtra[ds]);
      if (s.err || d > out.size()) return false;
      size_t from = out.size() - d;
      for (size_t i = 0; i < len; ++i) out.push_back(out[from + i]);
    }
    if (out.size() > limit) return false;
  }
}

// One zlib stream: inflated bytes into out; *used = compressed bytes (with the
// 2-byte header and 4-byte Adler trailer).
bool zinflate(const uint8_t *in, size_t n, std::vector<uint8_t> &out, size_t *used, size_t limit) {
  if (n < 6 || (in[0] & 0x0F) != 8 || ((in[0] << 8) | in[1]) % 31 != 0 || (in[1] & 0x20)) return false;
  BitIn s(in + 2, n - 2);
  out.clear();
  int last;
  do {
    last = int(s.bits(1));
    int type = int(s.bits(2));
    if (s.err) return false;
    if (type == 0) {
      s.buf = 0;
      s.cnt = 0; // to a byte boundary
      if (s.pos + 4 > s.n) return false;
      unsigned len = s.p[s.pos] | (s.p[s.pos + 1] << 8);
      unsigned nlen = s.p[s.pos + 2] | (s.p[s.pos + 3] << 8);
      s.pos += 4;
      if (len != (~nlen & 0xFFFFu) || s.pos + len > s.n) return false;
      out.insert(out.end(), s.p + s.pos, s.p + s.pos + len);
      s.pos += len;
    } else if (type == 1) {
      static Huff lit, dist;
      static bool ready = false;
      if (!ready) {
        short l[288];
        int i = 0;
        for (; i < 144; ++i) l[i] = 8;
        for (; i < 256; ++i) l[i] = 9;
        for (; i < 280; ++i) l[i] = 7;
        for (; i < 288; ++i) l[i] = 8;
        build(lit, l, 288);
        for (i = 0; i < 30; ++i) l[i] = 5;
        build(dist, l, 30);
        ready = true;
      }
      if (!codes(s, out, lit, dist, limit)) return false;
    } else if (type == 2) {
      static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      int nlen = int(s.bits(5)) + 257, ndist = int(s.bits(5)) + 1, ncode = int(s.bits(4)) + 4;
      if (nlen > 286 || ndist > 30) return false;
      short lengths[320] = {};
      for (int i = 0; i < ncode; ++i) lengths[order[i]] = short(s.bits(3));
      Huff lencode, lit, dist;
      build(lencode, lengths, 19);
      int idx = 0;
      while (idx < nlen + ndist) {
        int sym = decode(s, lencode);
        if (sym < 0 || s.err) return false;
        if (sym < 16) {
          lengths[idx++] = short(sym);
        } else {
          short val = 0;
          int rep;
          if (sym == 16) {
            if (idx == 0) return false;
            val = lengths[idx - 1];
            rep = 3 + int(s.bits(2));
          } else if (sym == 17) {
            rep = 3 + int(s.bits(3));
          } else {
            rep = 11 + int(s.bits(7));
          }
          if (idx + rep > nlen + ndist) return false;
          while (rep--) lengths[idx++] = val;
        }
      }
      build(lit, lengths, nlen);
      build(dist, lengths + nlen, ndist);
      if (!codes(s, out, lit, dist, limit)) return false;
    } else {
      return false;
    }
  } while (!last);
  *used = 2 + s.pos + 4;
  return *used <= n;
}

// ---- SWF bit reader (MSB first) and DefineFont3 ----------------------------

struct Bits {
  const uint8_t *b;
  size_t n, p; // p in bits
  Bits(const uint8_t *d, size_t len, size_t byte) : b(d), n(len), p(byte * 8) {}
  uint32_t u(int k) {
    uint32_t v = 0;
    for (int i = 0; i < k; ++i) {
      size_t by = p >> 3;
      uint32_t bit = by < n ? (b[by] >> (7 - (p & 7))) & 1u : 0u;
      v = (v << 1) | bit;
      ++p;
    }
    return v;
  }
  int32_t sg(int k) {
    uint32_t v = u(k);
    if (k && (v & (1u << (k - 1)))) return int32_t(v) - int32_t(1u << k);
    return int32_t(v);
  }
  size_t byte() const { return (p + 7) >> 3; }
};

struct Pt {
  int x, y;
  bool on;
};
using Contour = std::vector<Pt>;

std::vector<Contour> parseShape(const uint8_t *d, size_t n, size_t pos) {
  Bits bt(d, n, pos);
  int nf = int(bt.u(4)), nl = int(bt.u(4));
  std::vector<Contour> cs;
  Contour *cur = nullptr;
  int x = 0, y = 0;
  for (int guard = 0; guard < 100000; ++guard) {
    if (bt.byte() > n) break;
    if (bt.u(1) == 0) {
      uint32_t flags = bt.u(5);
      if (flags == 0) break;
      if (flags & 1) {
        int k = int(bt.u(5));
        x = bt.sg(k);
        y = bt.sg(k);
        cs.push_back({{x, y, true}});
        cur = &cs.back();
      }
      if (flags & 2) bt.u(nf);
      if (flags & 4) bt.u(nf);
      if (flags & 8) bt.u(nl);
      if (flags & 16) break; // new styles: not in font glyphs
    } else {
      if (!cur) {
        cs.push_back({{x, y, true}});
        cur = &cs.back();
      }
      if (bt.u(1)) { // straight
        int k = int(bt.u(4)) + 2;
        int dx = 0, dy = 0;
        if (bt.u(1)) {
          dx = bt.sg(k);
          dy = bt.sg(k);
        } else if (bt.u(1)) {
          dy = bt.sg(k);
        } else {
          dx = bt.sg(k);
        }
        x += dx;
        y += dy;
        cur->push_back({x, y, true});
      } else { // curved
        int k = int(bt.u(4)) + 2;
        int cx = x + bt.sg(k), cy = y + bt.sg(k);
        x = cx + bt.sg(k);
        y = cy + bt.sg(k);
        cur->push_back({cx, cy, false});
        cur->push_back({x, y, true});
      }
    }
  }
  std::vector<Contour> out;
  for (Contour &c : cs) {
    if (c.size() > 1 && c.front().x == c.back().x && c.front().y == c.back().y) c.pop_back();
    if (c.size() >= 3) out.push_back(std::move(c));
  }
  return out;
}

struct Font3 {
  std::string name;
  bool bold = false, italic = false;
  std::vector<std::vector<Contour>> glyphs;
  std::vector<uint16_t> codes;
  std::vector<float> adv; // em units (1024)
  float ascent = 800, descent = 224, leading = 0;
  struct Kern {
    uint16_t a, b;
    float v;
  };
  std::vector<Kern> kern;
};

template <class T> T rd(const uint8_t *d, size_t p) {
  T v;
  memcpy(&v, d + p, sizeof(T));
  return v;
}

bool parseFont3(const uint8_t *d, size_t total, size_t body, size_t len, Font3 &f) {
  size_t end = body + len;
  if (end > total || len < 8) return false;
  uint8_t fl = d[body + 2];
  uint8_t nl = d[body + 4];
  size_t p = body + 5;
  f.name.assign(reinterpret_cast<const char *>(d + p), nl);
  while (!f.name.empty() && f.name.back() == '\0') f.name.pop_back();
  p += nl;
  uint16_t ng = rd<uint16_t>(d, p);
  p += 2;
  bool wide = (fl & 8) != 0;
  size_t base = p, sz = wide ? 4 : 2;
  auto off = [&](size_t i) -> size_t { return wide ? rd<uint32_t>(d, p + i * 4) : rd<uint16_t>(d, p + i * 2); };
  if (p + ng * sz + sz > end) return false;
  std::vector<size_t> offs(ng);
  for (size_t i = 0; i < ng; ++i) offs[i] = off(i);
  size_t codeoff = ng ? off(ng) : 0;
  f.glyphs.resize(ng);
  for (size_t i = 0; i < ng; ++i) {
    size_t s = base + offs[i];
    if (s >= end) return false;
    f.glyphs[i] = parseShape(d, end, s);
  }
  size_t q = base + codeoff;
  for (size_t i = 0; i < ng; ++i) {
    if (fl & 4) {
      f.codes.push_back(rd<uint16_t>(d, q));
      q += 2;
    } else {
      f.codes.push_back(d[q]);
      q += 1;
    }
  }
  f.bold = fl & 1;
  f.italic = (fl & 2) != 0;
  f.adv.assign(ng, 512.f);
  if (fl & 0x80) {
    f.ascent = rd<uint16_t>(d, q) / 20.f;
    f.descent = rd<uint16_t>(d, q + 2) / 20.f;
    f.leading = rd<int16_t>(d, q + 4) / 20.f;
    q += 6;
    for (size_t i = 0; i < ng; ++i) f.adv[i] = rd<int16_t>(d, q + i * 2) / 20.f;
    q += 2 * ng;
    for (size_t i = 0; i < ng; ++i) { // bounds RECTs
      Bits bt(d, end, q);
      int k = int(bt.u(5));
      for (int j = 0; j < 4; ++j) bt.sg(k);
      q = bt.byte();
    }
    if (q + 2 <= end) {
      uint16_t kc = rd<uint16_t>(d, q);
      q += 2;
      for (size_t i = 0; i < kc && q < end; ++i) {
        Font3::Kern k;
        if (fl & 4) {
          k.a = rd<uint16_t>(d, q);
          k.b = rd<uint16_t>(d, q + 2);
          k.v = rd<int16_t>(d, q + 4) / 20.f;
          q += 6;
        } else {
          k.a = d[q];
          k.b = d[q + 1];
          k.v = rd<int16_t>(d, q + 2) / 20.f;
          q += 4;
        }
        f.kern.push_back(k);
      }
    }
  }
  return true;
}

// ---- TrueType writer ---------------------------------------------------------

struct Be {
  std::vector<uint8_t> b;
  void u8(uint32_t v) { b.push_back(uint8_t(v)); }
  void u16(uint32_t v) { u8(v >> 8); u8(v); }
  void i16(int v) { u16(uint32_t(uint16_t(int16_t(v)))); }
  void u32(uint32_t v) { u16(v >> 16); u16(v & 0xFFFF); }
  void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32(uint32_t(v)); }
  void raw(const void *p, size_t n) { b.insert(b.end(), (const uint8_t *)p, (const uint8_t *)p + n); }
  void pad4() { while (b.size() % 4) b.push_back(0); }
};

double area(const Contour &c) {
  double a = 0;
  for (size_t i = 0; i < c.size(); ++i) {
    const Pt &p = c[i], &q = c[(i + 1) % c.size()];
    a += double(p.x) * q.y - double(q.x) * p.y;
  }
  return a / 2;
}

bool inside(int x, int y, const Contour &c) {
  bool in = false;
  for (size_t i = 0; i < c.size(); ++i) {
    double x1 = c[i].x, y1 = c[i].y, x2 = c[(i + 1) % c.size()].x, y2 = c[(i + 1) % c.size()].y;
    if ((y1 > y) != (y2 > y)) {
      double dy = (y2 - y1) != 0 ? (y2 - y1) : 1e-9;
      if (x < (x2 - x1) * (y - y1) / dy + x1) in = !in;
    }
  }
  return in;
}

int roundHalfEven(double v) { return int(std::nearbyint(v)); } // Python's round()

std::vector<Contour> toTT(const std::vector<Contour> &src) {
  std::vector<Contour> cs;
  for (const Contour &c : src) {
    Contour t;
    for (const Pt &p : c) t.push_back({roundHalfEven(p.x / 20.0), roundHalfEven(-p.y / 20.0), p.on});
    if (t.size() >= 3) cs.push_back(std::move(t));
  }
  std::vector<Contour> out;
  for (size_t i = 0; i < cs.size(); ++i) {
    int depth = 0;
    for (size_t j = 0; j < cs.size(); ++j)
      if (j != i && inside(cs[i][0].x, cs[i][0].y, cs[j])) ++depth;
    bool wantCw = depth % 2 == 0;
    Contour c = cs[i];
    if ((area(c) < 0) != wantCw) std::reverse(c.begin() + 1, c.end());
    out.push_back(std::move(c));
  }
  return out;
}

uint32_t checksum(const std::vector<uint8_t> &b) {
  uint32_t s = 0;
  for (size_t i = 0; i < b.size(); i += 4) {
    uint32_t v = 0;
    for (size_t k = 0; k < 4; ++k) v = (v << 8) | (i + k < b.size() ? b[i + k] : 0);
    s += v;
  }
  return s;
}

std::string titleCase(const std::string &s) {
  std::string o;
  bool start = true;
  for (char ch : s) {
    char c = ch == '_' ? ' ' : ch;
    bool alpha = isalpha(static_cast<unsigned char>(c)) != 0;
    o += alpha ? char(start ? toupper(static_cast<unsigned char>(c)) : tolower(static_cast<unsigned char>(c))) : c;
    start = !alpha;
  }
  return o;
}

std::vector<uint8_t> nameTable(const std::string &family, const std::string &style) {
  std::string ps;
  for (char c : family + "-" + style)
    if (isalnum(static_cast<unsigned char>(c)) || c == '-') ps += c;
  const std::pair<int, std::string> recs[] = {{1, family},
                                              {2, style},
                                              {3, family + " " + style + " (in memory)"},
                                              {4, family + " " + style},
                                              {6, ps}};
  Be entries, strs;
  for (const auto &r : recs) {
    size_t at = strs.b.size();
    for (char c : r.second) strs.u16(static_cast<unsigned char>(c));
    entries.u16(3); entries.u16(1); entries.u16(0x409); entries.u16(r.first);
    entries.u16(uint32_t(strs.b.size() - at)); entries.u16(uint32_t(at));
  }
  Be t;
  t.u16(0); t.u16(5); t.u16(6 + 12 * 5);
  t.raw(entries.b.data(), entries.b.size());
  t.raw(strs.b.data(), strs.b.size());
  return t.b;
}

std::vector<uint8_t> cmap4(const std::map<uint32_t, uint32_t> &m) {
  std::vector<std::pair<uint32_t, uint32_t>> segs;
  for (const auto &kv : m) {
    uint32_t c = kv.first;
    if (c >= 0xFFFF) continue;
    if (!segs.empty() && c == segs.back().second + 1 && kv.second == m.at(segs.back().second) + 1) segs.back().second = c;
    else segs.push_back({c, c});
  }
  segs.push_back({0xFFFF, 0xFFFF});
  uint32_t n = uint32_t(segs.size());
  uint32_t es = 0;
  while ((2u << es) <= n) ++es; // floor(log2(n))
  uint32_t sr = 2u * (1u << es);
  Be body;
  body.u16(2 * n); body.u16(sr); body.u16(es); body.u16(2 * n - sr);
  for (auto &s : segs) body.u16(s.second);
  body.u16(0);
  for (auto &s : segs) body.u16(s.first);
  for (auto &s : segs) body.u16(s.first != 0xFFFF ? ((m.at(s.first) - s.first) & 0xFFFF) : 1);
  for (size_t i = 0; i < n; ++i) body.u16(0);
  Be t;
  t.u16(0); t.u16(1); t.u16(3); t.u16(1); t.u32(12);
  t.u16(4); t.u16(uint32_t(6 + body.b.size())); t.u16(0);
  t.raw(body.b.data(), body.b.size());
  return t.b;
}

std::vector<uint8_t> writeTtf(const Font3 &f) {
  size_t ng = f.glyphs.size();
  Be glyf;
  std::vector<uint32_t> loca{0};
  int bbox[4] = {0, 0, 0, 0};
  uint32_t maxPts = 0, maxCs = 0;
  std::vector<std::pair<int, int>> hm;
  for (size_t gi = 0; gi <= ng; ++gi) { // .notdef first
    std::vector<Contour> cs = gi ? toTT(f.glyphs[gi - 1]) : std::vector<Contour>{};
    int lsb = 0;
    if (!cs.empty()) {
      int mnx = INT32_MAX, mny = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN;
      uint32_t npt = 0;
      for (auto &c : cs)
        for (auto &p : c) {
          mnx = std::min(mnx, p.x); mny = std::min(mny, p.y);
          mxx = std::max(mxx, p.x); mxy = std::max(mxy, p.y);
          ++npt;
        }
      glyf.i16(int(cs.size()));
      glyf.i16(mnx); glyf.i16(mny); glyf.i16(mxx); glyf.i16(mxy);
      uint32_t e = 0;
      for (auto &c : cs) {
        e += uint32_t(c.size());
        glyf.u16(e - 1);
      }
      glyf.u16(0); // no instructions
      for (auto &c : cs)
        for (auto &p : c) glyf.u8(p.on ? 1 : 0);
      int px = 0, py = 0;
      for (auto &c : cs)
        for (auto &p : c) { glyf.i16(p.x - px); px = p.x; }
      for (auto &c : cs)
        for (auto &p : c) { glyf.i16(p.y - py); py = p.y; }
      glyf.pad4();
      maxPts = std::max(maxPts, npt);
      maxCs = std::max(maxCs, uint32_t(cs.size()));
      bbox[0] = std::min(bbox[0], mnx); bbox[1] = std::min(bbox[1], mny);
      bbox[2] = std::max(bbox[2], mxx); bbox[3] = std::max(bbox[3], mxy);
      lsb = mnx;
    }
    loca.push_back(uint32_t(glyf.b.size()));
    hm.push_back({gi ? std::max(0, roundHalfEven(f.adv[gi - 1])) : 512, lsb});
  }
  int asc = roundHalfEven(f.ascent), desc = roundHalfEven(f.descent);
  std::map<std::string, std::vector<uint8_t>> t;
  {
    Be h;
    h.u32(0x10000); h.u32(0x10000); h.u32(0); h.u32(0x5F0F3CF5); h.u16(0x000B); h.u16(1024);
    h.u64(0); h.u64(0);
    for (int v : bbox) h.i16(v);
    h.u16((f.bold ? 1 : 0) | (f.italic ? 2 : 0)); h.u16(8); h.i16(2); h.i16(1); h.i16(0);
    t["head"] = h.b;
  }
  {
    int maxAdv = 0, minLsb = INT32_MAX;
    for (auto &x : hm) { maxAdv = std::max(maxAdv, x.first); minLsb = std::min(minLsb, x.second); }
    Be h;
    h.u32(0x10000); h.i16(asc); h.i16(-desc); h.i16(roundHalfEven(f.leading)); h.u16(uint32_t(maxAdv));
    h.i16(minLsb); h.i16(0); h.i16(bbox[2]); h.i16(1); h.i16(0); h.i16(0);
    for (int i = 0; i < 4; ++i) h.i16(0);
    h.i16(0); h.u16(uint32_t(hm.size()));
    t["hhea"] = h.b;
  }
  {
    Be h;
    h.u32(0x10000); h.u16(uint32_t(ng + 1)); h.u16(maxPts); h.u16(maxCs);
    h.u16(0); h.u16(0); h.u16(2);
    for (int i = 0; i < 8; ++i) h.u16(0);
    t["maxp"] = h.b;
  }
  {
    Be h;
    for (auto &x : hm) { h.u16(uint32_t(x.first)); h.i16(x.second); }
    t["hmtx"] = h.b;
  }
  {
    Be h;
    for (uint32_t v : loca) h.u32(v);
    t["loca"] = h.b;
  }
  t["glyf"] = glyf.b.empty() ? std::vector<uint8_t>(4, 0) : glyf.b;
  std::map<uint32_t, uint32_t> cm;
  for (size_t i = 0; i < f.codes.size(); ++i) cm.emplace(f.codes[i], uint32_t(i + 1));
  t["cmap"] = cmap4(cm);
  t["name"] = nameTable(titleCase(f.name), "Regular");
  {
    Be h;
    h.u32(0x30000); h.u32(0); h.i16(-100); h.i16(50);
    for (int i = 0; i < 5; ++i) h.u32(0);
    t["post"] = h.b;
  }
  {
    bool heavy = f.bold || f.name.find("bold") != std::string::npos || f.name.find("heavy") != std::string::npos;
    uint32_t first = 32, last = 32;
    if (!f.codes.empty()) {
      first = *std::min_element(f.codes.begin(), f.codes.end());
      last = std::min<uint32_t>(*std::max_element(f.codes.begin(), f.codes.end()), 0xFFFF);
    }
    Be h;
    h.u16(1); h.i16(500); h.u16(heavy ? 700 : 400); h.u16(5); h.u16(0);
    h.i16(200); h.i16(200); h.i16(0); h.i16(100); h.i16(200); h.i16(200); h.i16(0); h.i16(300);
    h.i16(50); h.i16(250); h.i16(0);
    for (int i = 0; i < 10; ++i) h.u8(0);
    h.u32(1); h.u32(0); h.u32(0); h.u32(0);
    h.raw("XTRC", 4);
    h.u16(0x40); h.u16(first); h.u16(last); h.i16(asc); h.i16(-desc); h.i16(0);
    h.u16(uint32_t(asc)); h.u16(uint32_t(desc)); h.u32(1); h.u32(0);
    t["OS/2"] = h.b;
  }
  if (!f.kern.empty()) {
    std::vector<std::tuple<uint32_t, uint32_t, int>> pairs;
    for (auto &k : f.kern) {
      auto a = cm.find(k.a), b = cm.find(k.b);
      if (a != cm.end() && b != cm.end()) pairs.emplace_back(a->second, b->second, roundHalfEven(k.v));
    }
    std::sort(pairs.begin(), pairs.end());
    uint32_t n = uint32_t(pairs.size()), es = 0, sr = 0;
    if (n) {
      while ((2u << es) <= n) ++es;
      sr = 6u * (1u << es);
    }
    Be sub;
    sub.u16(n); sub.u16(sr); sub.u16(es); sub.u16(6 * n - sr);
    for (auto &p : pairs) { sub.u16(std::get<0>(p)); sub.u16(std::get<1>(p)); sub.i16(std::get<2>(p)); }
    Be h;
    h.u16(0); h.u16(1); h.u16(0); h.u16(uint32_t(6 + sub.b.size())); h.u16(1);
    h.raw(sub.b.data(), sub.b.size());
    t["kern"] = h.b;
  }

  uint32_t n = uint32_t(t.size()), es = 0;
  while ((2u << es) <= n) ++es;
  uint32_t sr = 16u * (1u << es);
  Be font;
  font.u32(0x10000); font.u16(n); font.u16(sr); font.u16(es); font.u16(16 * n - sr);
  uint32_t off = 12 + 16 * n;
  size_t headOff = 0;
  for (auto &kv : t) {
    font.raw(kv.first.data(), 4);
    font.u32(checksum(kv.second));
    font.u32(off);
    font.u32(uint32_t(kv.second.size()));
    if (kv.first == "head") headOff = off;
    off += uint32_t((kv.second.size() + 3) & ~size_t(3));
  }
  for (auto &kv : t) {
    font.raw(kv.second.data(), kv.second.size());
    font.pad4();
  }
  uint32_t adj = 0xB1B0AFBAu - checksum(font.b);
  font.b[headOff + 8] = uint8_t(adj >> 24);
  font.b[headOff + 9] = uint8_t(adj >> 16);
  font.b[headOff + 10] = uint8_t(adj >> 8);
  font.b[headOff + 11] = uint8_t(adj);
  return font.b;
}

// ---- data.rpf -----------------------------------------------------------------

std::wstring dirOf(const std::wstring &path) {
  size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? path : path.substr(0, slash);
}

bool hasRpf(const std::wstring &dir) {
  return !dir.empty() && GetFileAttributesW((dir + L"\\data.rpf").c_str()) != INVALID_FILE_ATTRIBUTES;
}

// "\Device\HarddiskVolume3\x\y" -> "G:\x\y".
std::wstring dosPath(const std::wstring &dev) {
  wchar_t drive[3] = L"A:", target[512];
  for (wchar_t d = L'A'; d <= L'Z'; ++d) {
    drive[0] = d;
    if (!QueryDosDeviceW(drive, target, 512)) continue;
    size_t n = wcslen(target);
    if (n && dev.size() > n && _wcsnicmp(dev.c_str(), target, n) == 0 && dev[n] == L'\\')
      return std::wstring(drive) + dev.substr(n);
  }
  return L"";
}

std::wstring wide(const std::string &s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  return w;
}

// "gameDir" of a launcher's settings, or "".
std::wstring recordedFolder(const std::wstring &cfg) {
  HANDLE h = CreateFileW(cfg.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return L"";
  char text[16384];
  DWORD got = 0;
  ReadFile(h, text, sizeof(text) - 1, &got, nullptr);
  CloseHandle(h);
  text[got] = 0;
  std::string dir;
  if (const char *k = strstr(text, "\"gameDir\"")) {
    const char *q = strchr(k + 9, '"');
    for (const char *c = q ? q + 1 : nullptr; c && *c && *c != '"'; ++c) {
      if (*c == '\\' && c[1]) ++c; // JSON escape
      dir += *c;
    }
  }
  return wide(dir);
}

// "game = '...'" or "game = \"...\"" in WingVIn's config.toml, or "".
std::wstring wingvinConfigFolder(const std::wstring &cfg) {
  HANDLE h = CreateFileW(cfg.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return L"";
  char text[32768];
  DWORD got = 0;
  ReadFile(h, text, sizeof(text) - 1, &got, nullptr);
  CloseHandle(h);
  text[got] = 0;
  for (const char *p = text; *p;) {
    while (*p == ' ' || *p == '\t') ++p;
    if (strncmp(p, "game", 4) == 0 && (p[4] == ' ' || p[4] == '\t' || p[4] == '=')) {
      const char *q = p + 4;
      while (*q == ' ' || *q == '\t') ++q;
      if (*q == '=') {
        ++q;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q == '\'' || *q == '"') {
          const char quote = *q++;
          std::string dir;
          for (; *q && *q != quote && *q != '\r' && *q != '\n'; ++q) {
            if (quote == '"' && *q == '\\' && q[1]) ++q;
            dir += *q;
          }
          if (*q == quote && !dir.empty()) return wide(dir);
        }
      }
    }
    while (*p && *p != '\n') ++p;
    if (*p == '\n') ++p;
  }
  return L"";
}

// The game folder. VODKA hosts the game in vodka.exe, so the process's own
// exe is in VODKA's folder: look for the mapped game image instead.
std::wstring gameFolder() {
  std::string ini = paths::iniString("GameFolder", "");
  if (!ini.empty()) return wide(ini);
  wchar_t buf[1024];
  // Tequila tells its game process.
  DWORD n = GetEnvironmentVariableW(L"LARP_GAME_DIR", buf, 1024);
  if (n && n < 1024 && hasRpf(buf)) return buf;
  // WingVIn records it in config.toml beside WingVIn.exe.
  if (GetModuleFileNameW(nullptr, buf, 1024)) {
    std::wstring exeDir = dirOf(buf);
    std::wstring dir = wingvinConfigFolder(exeDir + L"\\config.toml");
    if (hasRpf(dir)) return dir;
  }
  // The launchers record it: %APPDATA%\<launcher>\launcher-config.json, "gameDir".
  n = GetEnvironmentVariableW(L"APPDATA", buf, 1024);
  if (n && n < 1024)
    for (const wchar_t *launcher : {L"app.skuza.vodka", L"app.tequila.launcher"}) {
      std::wstring dir = recordedFolder(std::wstring(buf) + L"\\" + launcher + L"\\launcher-config.json");
      if (hasRpf(dir)) return dir;
    }
  if (HMODULE m = GetModuleHandleW(L"game_scarlett_master.exe"))
    if (GetModuleFileNameW(m, buf, 1024)) {
      std::wstring d = dirOf(buf);
      if (hasRpf(d)) return d;
    }
  // Every image mapped in the process, by its backing file (skipped on PengVIn,
  // which maps the Xbox image as MEM_PRIVATE across millions of sparse pages).
  if (!isPengvin()) {
    MEMORY_BASIC_INFORMATION mbi;
    size_t steps = 0;
    for (uint8_t *a = nullptr; steps < 65536 && VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi);
         a = static_cast<uint8_t *>(mbi.BaseAddress) + mbi.RegionSize, ++steps) {
      if (mbi.Type == MEM_IMAGE && mbi.BaseAddress == mbi.AllocationBase &&
          GetMappedFileNameW(GetCurrentProcess(), mbi.BaseAddress, buf, 1024)) {
        std::wstring name = buf;
        size_t slash = name.find_last_of(L"\\");
        std::wstring file = slash == std::wstring::npos ? name : name.substr(slash + 1);
        if (_wcsicmp(file.c_str(), L"game_scarlett_master.exe") == 0) {
          std::wstring d = dirOf(dosPath(name));
          if (hasRpf(d)) return d;
        }
      }
      uint8_t *next = static_cast<uint8_t *>(mbi.BaseAddress) + mbi.RegionSize;
      if (next < a || reinterpret_cast<uintptr_t>(next) >= 0x7FFFFFFF0000ull) break;
    }
  }
  if (GetModuleFileNameW(nullptr, buf, 1024)) return dirOf(buf);
  return L"";
}

// The font library as a run of zlib chunks (each inflating to 64 KiB but the
// last) at 16-byte alignment, starting at `offset` in data.rpf.
bool readFontLib(const std::wstring &rpf, uint64_t offset, std::vector<uint8_t> &gfx, std::string &why) {
  HANDLE h = CreateFileW(rpf.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    why = "data.rpf not found (set GameFolder in the ini)";
    return false;
  }
  std::vector<uint8_t> raw(4u << 20);
  LARGE_INTEGER li;
  li.QuadPart = LONGLONG(offset);
  DWORD got = 0;
  bool ok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && ReadFile(h, raw.data(), DWORD(raw.size()), &got, nullptr);
  CloseHandle(h);
  if (!ok || got < 64) {
    why = "data.rpf could not be read";
    return false;
  }
  raw.resize(got);
  gfx.clear();
  size_t o = 0, want = 0;
  std::vector<uint8_t> part;
  for (int chunk = 0; chunk < 256; ++chunk) {
    size_t used = 0;
    if (o >= raw.size() || !zinflate(raw.data() + o, raw.size() - o, part, &used, 1u << 20)) {
      why = chunk ? "a font chunk did not inflate" : "no font library at that offset (another game build?)";
      return false;
    }
    if (chunk == 0) {
      if (part.size() < 8 || memcmp(part.data(), "GFX", 3) != 0) {
        why = "no font library at that offset (another game build?)";
        return false;
      }
      want = rd<uint32_t>(part.data(), 4);
      if (want < 16 || want > (64u << 20)) return false;
    }
    gfx.insert(gfx.end(), part.begin(), part.end());
    if (gfx.size() >= want || part.size() != 65536) break;
    o = (o + used + 15) & ~size_t(15);
  }
  if (gfx.size() < want) {
    why = "the font library ended early";
    return false;
  }
  gfx.resize(want);
  return true;
}

} // namespace

bool load(std::vector<Face> &out, std::string &why, const char *filter) {
  out.clear();
  std::wstring rpf = gameFolder() + L"\\data.rpf";
  // gfxfontlib_efigs.gfx on 1.0.2.1 (typography.md); FontLibOffset (hex) for other builds.
  std::string offs = paths::iniString("FontLibOffset", "ADF3000");
  uint64_t offset = strtoull(offs.c_str(), nullptr, 16);
  std::vector<uint8_t> gfx;
  if (!readFontLib(rpf, offset, gfx, why)) return false;

  // RECT, frame rate, frame count, then tags.
  Bits bt(gfx.data(), gfx.size(), 8);
  int k = int(bt.u(5));
  for (int i = 0; i < 4; ++i) bt.sg(k);
  size_t p = bt.byte() + 4;
  while (p + 2 <= gfx.size()) {
    uint16_t hdr = rd<uint16_t>(gfx.data(), p);
    p += 2;
    uint32_t code = hdr >> 6, len = hdr & 0x3F;
    if (len == 0x3F) {
      if (p + 4 > gfx.size()) break;
      len = rd<uint32_t>(gfx.data(), p);
      p += 4;
    }
    if (p + len > gfx.size()) break;
    if (code == 75) { // DefineFont3
      Font3 f;
      if (parseFont3(gfx.data(), gfx.size(), p, len, f) && (!filter || f.name.find(filter) != std::string::npos))
        out.push_back({f.name, writeTtf(f)});
    }
    p += len;
    if (code == 0) break;
  }
  if (out.empty()) why = "the font library holds no matching faces";
  return !out.empty();
}

} // namespace ve::gamefonts
