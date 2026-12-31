// ViceEditor - recorded clips (see clip.h).
#include "clip.h"
#include "radiofile.h"
#include "sound.h"
#include "thumbs.h"
#include "paths.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace ve {

size_t Clip::frameAt(float t) const {
  if (frames.empty()) return 0;
  auto it = std::upper_bound(frames.begin(), frames.end(), t,
                             [](float v, const ClipFrame &f) { return v < f.t; });
  if (it == frames.begin()) return 0;
  return size_t(it - frames.begin()) - 1;
}

std::string clipFolder() { return paths::sub("Clips"); }

// ---- Writer ---------------------------------------------------------------

bool ClipWriter::open(const std::string &path, const ClipHeader &h) {
  FILE *f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
  m_file = f;
  m_header = h;
  m_header.magic = kClipMagic;
  m_header.version = kClipVersion;
  m_header.reserved[0] |= 1; // looks hold clothes
  m_header.frameCount = 0;
  m_header.entityCount = 0;
  m_header.createdUnix = int64_t(time(nullptr));
  m_entities.clear();
  m_mods.clear();
  m_looks.clear();
  m_layouts.clear();
  m_faces.clear();
  m_events.clear(); // was missing: every clip after the first carried the earlier clips' events
  setvbuf(f, nullptr, _IOFBF, 1 << 20);
  fwrite(&m_header, sizeof(m_header), 1, f);
  return true;
}

uint32_t ClipWriter::addEntity(EntityKind kind, uint64_t model, uint32_t poseBones) {
  ClipEntity e;
  e.id = uint32_t(m_entities.size());
  e.kind = uint8_t(kind);
  e.model = model;
  e.firstFrame = e.lastFrame = m_header.frameCount;
  e.poseBones = poseBones;
  m_entities.push_back(e);
  return e.id;
}

void ClipWriter::writeFrame(float t, const std::vector<Sample> &samples, const std::vector<PoseFrame> &poses) {
  if (!m_file) return;
  m_buf.clear();
  auto put = [&](const void *p, size_t n) {
    const uint8_t *b = static_cast<const uint8_t *>(p);
    m_buf.insert(m_buf.end(), b, b + n);
  };
  uint32_t bytes = 0;
  put(&bytes, 4); // patched below
  put(&t, 4);
  uint16_t count = uint16_t(std::min<size_t>(samples.size(), 0xFFFF));
  uint16_t pad = 0;
  put(&count, 2);
  put(&pad, 2);
  for (uint16_t i = 0; i < count; ++i) {
    Sample s = samples[i];
    const PoseFrame *pose = i < poses.size() ? &poses[i] : nullptr;
    s.poseBones = pose ? uint16_t(std::min<size_t>(pose->bones.size(), kMaxPoseBones)) : 0;
    put(&s, sizeof(s));
    if (s.poseBones) put(pose->bones.data(), s.poseBones * sizeof(PoseBone));
    if (ClipEntity *e = entity(s.entity)) e->lastFrame = m_header.frameCount;
  }
  // Bone sizes, after everything older versions read. Most are full size or at rest.
  bool tagged = false;
  std::vector<uint8_t> full;
  for (uint16_t i = 0; i < count && i < poses.size(); ++i) {
    const PoseFrame &p = poses[i];
    const uint16_t n = uint16_t(std::min<size_t>(p.bones.size(), kMaxPoseBones));
    if (!n || p.sizes.size() < n) continue;
    if (!tagged) put("SIZ1", 4);
    tagged = true;
    full.assign((size_t(n) + 7) / 8, 0);
    uint16_t others = 0;
    auto rest = [](const PoseSize &z) { return z.s[0] == kSizeAtRest; };
    auto one = [](const PoseSize &z) { return z.s[0] == kSizeOne && z.s[1] == kSizeOne && z.s[2] == kSizeOne; };
    for (uint16_t b = 0; b < n; ++b) {
      if (one(p.sizes[b])) full[b / 8] |= uint8_t(1u << (b % 8));
      else others += !rest(p.sizes[b]);
    }
    put(&i, 2);
    put(&n, 2);
    put(full.data(), full.size());
    put(&others, 2);
    for (uint16_t b = 0; b < n; ++b)
      if (!one(p.sizes[b]) && !rest(p.sizes[b])) {
        put(&b, 2);
        put(&p.sizes[b], sizeof(PoseSize));
      }
  }
  bytes = uint32_t(m_buf.size());
  memcpy(m_buf.data(), &bytes, 4);
  fwrite(m_buf.data(), 1, m_buf.size(), static_cast<FILE *>(m_file));
  ++m_header.frameCount;
}

void ClipWriter::setMods(uint32_t id, const std::vector<uint32_t> &items) {
  if (m_mods.size() <= id) m_mods.resize(id + 1);
  m_mods[id] = items;
}

void ClipWriter::setLook(uint32_t id, const PedLook &look) {
  if (m_looks.size() <= id) m_looks.resize(id + 1);
  m_looks[id] = look;
}

bool ClipWriter::close(float duration) {
  FILE *f = static_cast<FILE *>(m_file);
  if (!f) return false;
  m_header.duration = duration;
  m_header.entityCount = uint32_t(m_entities.size());
  m_header.entityTableOffset = uint64_t(_ftelli64(f));
  if (!m_entities.empty()) fwrite(m_entities.data(), sizeof(ClipEntity), m_entities.size(), f);
  uint32_t withMods = 0;
  for (const auto &m : m_mods) withMods += !m.empty();
  if (withMods) {
    fwrite("VMD1", 1, 4, f);
    fwrite(&withMods, 4, 1, f);
    for (uint32_t id = 0; id < m_mods.size(); ++id) {
      if (m_mods[id].empty()) continue;
      uint32_t n = uint32_t(m_mods[id].size());
      fwrite(&id, 4, 1, f);
      fwrite(&n, 4, 1, f);
      fwrite(m_mods[id].data(), 4, n, f);
    }
  }
  uint32_t withLooks = 0;
  for (const auto &l : m_looks) withLooks += !l.items.empty() || l.outfit;
  uint32_t zero = 0;
  const std::vector<uint8_t> faces = m_faces.tracks().empty() ? std::vector<uint8_t>() : face::write(m_faces.tracks());
  bool events = !m_events.empty() || !m_layouts.empty() || !faces.empty();
  if ((withLooks || events) && !withMods) { // keep the block order: VMD1 (maybe empty), PLK1, EVT1
    fwrite("VMD1", 1, 4, f);
    fwrite(&zero, 4, 1, f);
  }
  if (events && !withLooks) {
    fwrite("PLK1", 1, 4, f);
    fwrite(&zero, 4, 1, f);
  }
  if (withLooks) {
    fwrite("PLK1", 1, 4, f);
    fwrite(&withLooks, 4, 1, f);
    for (uint32_t id = 0; id < m_looks.size(); ++id) {
      const PedLook &l = m_looks[id];
      if (l.items.empty() && !l.outfit) continue;
      uint32_t n = uint32_t(l.items.size());
      fwrite(&id, 4, 1, f);
      fwrite(&l.outfit, 4, 1, f);
      fwrite(&n, 4, 1, f);
      fwrite(l.items.data(), 8, n, f);
    }
  }
  if (events) {
    uint32_t n = uint32_t(m_events.size());
    fwrite("EVT1", 1, 4, f);
    fwrite(&n, 4, 1, f);
    fwrite(m_events.data(), sizeof(ClipEvent), n, f);
  }
  if (!m_layouts.empty() || !faces.empty()) {
    uint32_t n = uint32_t(m_layouts.size());
    fwrite("PLY1", 1, 4, f);
    fwrite(&n, 4, 1, f);
    for (const PoseLayout &l : m_layouts) {
      uint32_t g = uint32_t(l.groups.size());
      fwrite(&l.t, 4, 1, f);
      fwrite(&l.entity, 4, 1, f);
      fwrite(&g, 4, 1, f);
      fwrite(l.groups.data(), sizeof(PoseGroup), g, f);
    }
  }
  if (!faces.empty()) { // last: older versions stop reading before it
    uint32_t n = uint32_t(faces.size());
    fwrite("FAC1", 1, 4, f);
    fwrite(&n, 4, 1, f);
    fwrite(faces.data(), 1, n, f);
  }
  _fseeki64(f, 0, SEEK_SET);
  fwrite(&m_header, sizeof(m_header), 1, f);
  bool ok = ferror(f) == 0;
  fclose(f);
  m_file = nullptr;
  return ok;
}

// ---- Events ---------------------------------------------------------------

void Clip::indexEvents() {
  m_tracks.clear();
  for (uint32_t i = 0; i < events.size(); ++i) {
    uint32_t key = uint32_t(events[i].kind) << 16 | events[i].entity;
    auto it = std::find_if(m_tracks.begin(), m_tracks.end(), [key](const auto &p) { return p.first == key; });
    if (it == m_tracks.end()) {
      m_tracks.push_back({key, {}});
      it = m_tracks.end() - 1;
    }
    it->second.push_back(i);
  }
  for (auto &tr : m_tracks) // recorded in order, but be safe
    std::stable_sort(tr.second.begin(), tr.second.end(),
                     [this](uint32_t a, uint32_t b) { return events[a].t < events[b].t; });
}

const std::vector<uint32_t> *Clip::track(uint8_t kind, uint16_t entity) const {
  uint32_t key = uint32_t(kind) << 16 | entity;
  for (const auto &p : m_tracks)
    if (p.first == key) return &p.second;
  return nullptr;
}

const ClipEvent *Clip::eventAt(uint8_t kind, uint16_t entity, float t) const {
  const std::vector<uint32_t> *tr = track(kind, entity);
  if (!tr || tr->empty()) return nullptr;
  auto it = std::upper_bound(tr->begin(), tr->end(), t, [this](float v, uint32_t i) { return v < events[i].t; });
  if (it == tr->begin()) return &events[tr->front()]; // before the first: hold the first
  return &events[*(it - 1)];
}

const ClipEvent *Clip::eventAfter(uint8_t kind, uint16_t entity, float t) const {
  const std::vector<uint32_t> *tr = track(kind, entity);
  if (!tr) return nullptr;
  auto it = std::upper_bound(tr->begin(), tr->end(), t, [this](float v, uint32_t i) { return v < events[i].t; });
  return it == tr->end() ? nullptr : &events[*it];
}

const PoseLayout *Clip::layoutAt(uint32_t entity, float t) const {
  const PoseLayout *found = nullptr;
  for (const PoseLayout &l : layouts) {
    if (l.entity != entity) continue;
    if (found && l.t > t + 1e-4f) break;
    found = &l; // before the first: the first
  }
  return found;
}

bool Clip::cameraAt(float t, float pos[3], float rot[3], float &fov) const {
  const std::vector<uint32_t> *tr = track(kEvCamera, 0xFFFF);
  if (!tr || tr->empty()) return false;
  auto it = std::upper_bound(tr->begin(), tr->end(), t, [this](float v, uint32_t i) { return v < events[i].t; });
  const ClipEvent &a = events[it == tr->begin() ? tr->front() : *(it - 1)];
  const ClipEvent &b = events[it == tr->end() ? tr->back() : *it];
  float k = b.t > a.t ? (t - a.t) / (b.t - a.t) : 0.f;
  k = k < 0 ? 0 : (k > 1 ? 1 : k);
  for (int i = 0; i < 3; ++i) {
    pos[i] = a.v[i] + (b.v[i] - a.v[i]) * k;
    float d = fmodf(b.v[3 + i] - a.v[3 + i] + 540.f, 360.f) - 180.f; // shortest way round
    rot[i] = a.v[3 + i] + d * k;
  }
  fov = a.v[6] + (b.v[6] - a.v[6]) * k;
  return true;
}

// ---- Reader ---------------------------------------------------------------

bool Clip::nearestTime(uint32_t entity, float t, float &out) const {
  if (frames.empty()) return false;
  auto in = [&](size_t f) {
    for (const Sample &s : frames[f].samples)
      if (s.entity == entity) return true;
    return false;
  };
  const size_t n = frames.size(), i = frameAt(t);
  if (in(i) || (i + 1 < n && in(i + 1))) {
    out = t;
    return true;
  }
  for (size_t d = 1; d < n; ++d) {
    if (d <= i && in(i - d)) { out = frames[i - d].t; return true; }
    if (i + 1 + d < n && in(i + 1 + d)) { out = frames[i + 1 + d].t; return true; }
  }
  return false;
}

bool loadClip(const std::string &path, Clip &out, bool headerOnly) {
  out = Clip{};
  out.path = path;
  size_t slash = path.find_last_of("\\/");
  std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
  size_t dot = file.find_last_of('.');
  out.name = dot == std::string::npos ? file : file.substr(0, dot);

  FILE *f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
  bool ok = fread(&out.header, sizeof(out.header), 1, f) == 1 && out.header.magic == kClipMagic &&
            out.header.version == kClipVersion && out.header.entityTableOffset >= sizeof(ClipHeader) &&
            out.header.entityCount < 0x10000;
  if (ok) {
    out.entities.resize(out.header.entityCount);
    ok = _fseeki64(f, int64_t(out.header.entityTableOffset), SEEK_SET) == 0 &&
         (out.entities.empty() ||
          fread(out.entities.data(), sizeof(ClipEntity), out.entities.size(), f) == out.entities.size());
    // Vehicle mod items, when the clip has them (older clips end at the table).
    char tag[4];
    uint32_t count = 0;
    out.mods.assign(out.entities.size(), {});
    if (ok && fread(tag, 1, 4, f) == 4 && memcmp(tag, "VMD1", 4) == 0 && fread(&count, 4, 1, f) == 1) {
      for (uint32_t i = 0; i < count && i < 0x10000; ++i) {
        uint32_t id = 0, n = 0;
        if (fread(&id, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n > 4096) break;
        std::vector<uint32_t> items(n);
        if (n && fread(items.data(), 4, n, f) != n) break;
        if (id < out.mods.size()) out.mods[id] = std::move(items);
      }
      // Ped looks, when the clip has them.
      out.looks.assign(out.entities.size(), {});
      if (fread(tag, 1, 4, f) == 4 && memcmp(tag, "PLK1", 4) == 0 && fread(&count, 4, 1, f) == 1) {
        for (uint32_t i = 0; i < count && i < 0x10000; ++i) {
          uint32_t id = 0, outfit = 0, n = 0;
          if (fread(&id, 4, 1, f) != 1 || fread(&outfit, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n > 4096) break;
          PedLook l;
          l.outfit = outfit;
          l.items.resize(n);
          if (n && fread(l.items.data(), 8, n, f) != n) break;
          if (id < out.looks.size()) out.looks[id] = std::move(l);
        }
        // Events (camera, clock, car state, weapons), when the clip has them.
        if (fread(tag, 1, 4, f) == 4 && memcmp(tag, "EVT1", 4) == 0 && fread(&count, 4, 1, f) == 1 &&
            count < (16u << 20)) {
          out.events.resize(count);
          if (count && fread(out.events.data(), sizeof(ClipEvent), count, f) != count) out.events.clear();
          // Clips recorded before that fix hold the session's earlier clips' events
          // first. Events are written in time order, so the clip's own start after
          // the last jump back in time.
          size_t own = 0;
          for (size_t i = 1; i < out.events.size(); ++i)
            if (out.events[i].t < out.events[i - 1].t - 0.5f) own = i;
          if (own) out.events.erase(out.events.begin(), out.events.begin() + ptrdiff_t(own));
          if (fread(tag, 1, 4, f) == 4 && memcmp(tag, "PLY1", 4) == 0 && fread(&count, 4, 1, f) == 1) {
            for (uint32_t i = 0; i < count && i < 0x100000; ++i) {
              PoseLayout l;
              uint32_t n = 0;
              if (fread(&l.t, 4, 1, f) != 1 || fread(&l.entity, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n > 64) break;
              l.groups.resize(n);
              if (n && fread(l.groups.data(), sizeof(PoseGroup), n, f) != n) break;
              out.layouts.push_back(std::move(l));
            }
            if (!headerOnly && fread(tag, 1, 4, f) == 4 && memcmp(tag, "FAC1", 4) == 0 && fread(&count, 4, 1, f) == 1 && count < (512u << 20)) {
              std::vector<uint8_t> body;
              const int64_t here = _ftelli64(f);
              _fseeki64(f, 0, SEEK_END);
              const int64_t left = _ftelli64(f) - here;
              _fseeki64(f, here, SEEK_SET);
              if (int64_t(count) <= left) body.resize(count);
              if (!body.empty() && fread(body.data(), 1, count, f) == count) face::read(body.data(), count, out.faces);
            }
          }
        }
      }
    }
    out.indexEvents();
    if (out.looks.size() != out.entities.size()) out.looks.assign(out.entities.size(), {});
  }
  if (ok && !headerOnly) {
    _fseeki64(f, sizeof(ClipHeader), SEEK_SET);
    out.frames.reserve(out.header.frameCount);
    std::vector<uint8_t> buf;
    for (uint32_t i = 0; i < out.header.frameCount && ok; ++i) {
      uint32_t bytes = 0;
      if (fread(&bytes, 4, 1, f) != 1 || bytes < 12 || bytes > (64u << 20)) { ok = false; break; }
      buf.resize(bytes - 4);
      if (fread(buf.data(), 1, buf.size(), f) != buf.size()) { ok = false; break; }
      const uint8_t *p = buf.data(), *end = buf.data() + buf.size();
      ClipFrame fr;
      memcpy(&fr.t, p, 4);
      uint16_t count = 0;
      memcpy(&count, p + 4, 2);
      p += 8;
      fr.samples.reserve(count);
      fr.poses.resize(count);
      for (uint16_t s = 0; s < count; ++s) {
        if (p + sizeof(Sample) > end) { ok = false; break; }
        Sample smp;
        memcpy(&smp, p, sizeof(Sample));
        p += sizeof(Sample);
        if (smp.poseBones) {
          size_t n = size_t(smp.poseBones) * sizeof(PoseBone);
          if (smp.poseBones > kMaxPoseBones || p + n > end) { ok = false; break; }
          fr.poses[s].bones.resize(smp.poseBones);
          memcpy(fr.poses[s].bones.data(), p, n);
          p += n;
        }
        fr.samples.push_back(smp);
      }
      if (ok && end - p >= 4 && memcmp(p, "SIZ1", 4) == 0) {
        p += 4;
        while (end - p >= 4) {
          uint16_t at = 0, n = 0, others = 0;
          memcpy(&at, p, 2);
          memcpy(&n, p + 2, 2);
          const ptrdiff_t bits = (ptrdiff_t(n) + 7) / 8;
          if (at >= fr.poses.size() || n != fr.poses[at].bones.size() || end - p < 4 + bits + 2) break;
          const uint8_t *full = p + 4;
          memcpy(&others, full + bits, 2);
          p = full + bits + 2;
          if (end - p < ptrdiff_t(others) * 8) break;
          std::vector<PoseSize> &z = fr.poses[at].sizes;
          z.resize(n);
          for (uint16_t b = 0; b < n; ++b) {
            const int16_t v = full[b / 8] >> (b % 8) & 1 ? kSizeOne : kSizeAtRest;
            z[b] = {{v, v, v}};
          }
          for (uint16_t k = 0; k < others; ++k, p += 8) {
            uint16_t b = 0;
            memcpy(&b, p, 2);
            if (b < n) memcpy(&z[b], p + 2, sizeof(PoseSize));
          }
        }
      }
      out.frames.push_back(std::move(fr));
    }
  }
  fclose(f);
  out.loaded = ok && !headerOnly;
  return ok;
}

std::vector<Clip> listClips() {
  std::vector<Clip> clips;
  std::string folder = clipFolder();
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((folder + "\\*.veclip").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return clips;
  do {
    Clip c;
    if (loadClip(folder + "\\" + fd.cFileName, c, true)) clips.push_back(std::move(c));
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  std::sort(clips.begin(), clips.end(),
            [](const Clip &a, const Clip &b) { return a.header.createdUnix > b.header.createdUnix; });
  return clips;
}

bool deleteClip(const std::string &path) {
  // To the Recycle Bin, not a hard delete: a lost take can come back.
  std::string from = path;
  from.push_back('\0');
  const std::string wav = sound::fileFor(path);
  if (GetFileAttributesA(wav.c_str()) != INVALID_FILE_ATTRIBUTES) { // its sound goes with it
    from += wav;
    from.push_back('\0');
  }
  const std::string jpg = thumbs::fileFor(path); // and its picture
  if (GetFileAttributesA(jpg.c_str()) != INVALID_FILE_ATTRIBUTES) {
    from += jpg;
    from.push_back('\0');
  }
  for (const std::string &f : radio::files(path)) { // and its radio
    from += f;
    from.push_back('\0');
  }
  SHFILEOPSTRUCTA op{};
  op.wFunc = FO_DELETE;
  op.pFrom = from.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
  return SHFileOperationA(&op) == 0;
}

bool renameClip(const std::string &path, const std::string &newName) {
  size_t slash = path.find_last_of("\\/");
  std::string dir = slash == std::string::npos ? "." : path.substr(0, slash);
  std::string to = dir + "\\" + paths::safeFileName(newName) + ".veclip";
  if (!MoveFileExA(path.c_str(), to.c_str(), 0)) return false;
  MoveFileExA(sound::fileFor(path).c_str(), sound::fileFor(to).c_str(), 0); // its sound, when it has any
  MoveFileExA(thumbs::fileFor(path).c_str(), thumbs::fileFor(to).c_str(), 0); // and its picture
  radio::rename(path, to);
  return true;
}

} // namespace ve
