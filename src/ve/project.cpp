// ViceEditor - projects (see project.h).
//
// File format: UTF-8 text, one "key value..." per line, sections opened by
// "clip", "key" and "light" lines and closed by the next one. Unknown keys are
// skipped, so newer files still open in older builds.
#include "project.h"
#include "film.h"
#include "thumbs.h"
#include "paths.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sstream>

namespace ve {

const char *transitionName(Transition t) {
  static const char *n[] = {"Cut", "Linear", "Smooth", "Ease In", "Ease Out", "Spline"};
  return n[int(t) < int(Transition::Count) ? int(t) : 0];
}
const char *camModeName(CamMode m) {
  static const char *n[] = {"Free", "Look At", "Follow", "Chase", "Mounted"};
  return n[int(m) < int(CamMode::Count) ? int(m) : 0];
}
const char *lightModeName(LightMode m) {
  static const char *n[] = {"Fixed", "Track Target", "Camera"};
  return n[int(m) < int(LightMode::Count) ? int(m) : 0];
}

Settings lerpSettings(const Settings &a, const Settings &b, float k) {
  Settings o = k >= 1.0f ? b : a;
  auto L = [&](float x, float y) { return x + (y - x) * k; };
  o.fov = L(a.fov, b.fov);
  o.roll = L(a.roll, b.roll);
  o.focusDistance = expf(L(logf(fmaxf(a.focusDistance, 0.05f)), logf(fmaxf(b.focusDistance, 0.05f))));
  o.aperture = L(a.aperture, b.aperture);
  o.shutter = L(a.shutter, b.shutter);
  o.shake = L(a.shake, b.shake);
  o.filterIntensity = L(a.filterIntensity, b.filterIntensity);
  o.exposure = L(a.exposure, b.exposure);
  o.contrast = L(a.contrast, b.contrast);
  o.saturation = L(a.saturation, b.saturation);
  o.gamma = L(a.gamma, b.gamma);
  o.shadows = L(a.shadows, b.shadows);
  o.highlights = L(a.highlights, b.highlights);
  o.temperature = L(a.temperature, b.temperature);
  o.tint = L(a.tint, b.tint);
  o.vignette = L(a.vignette, b.vignette);
  o.grain = L(a.grain, b.grain);
  o.bloom = L(a.bloom, b.bloom);
  o.lensFlare = L(a.lensFlare, b.lensFlare);
  o.chromatic = L(a.chromatic, b.chromatic);
  return o;
}

float passSlope(float d0, float h0, float d1, float h1) {
  if (d0 * d1 <= 0.f) return 0.f;
  const float m = (d0 * h1 + d1 * h0) / (h0 + h1), most = 3.f * fminf(fabsf(d0), fabsf(d1)); // or it would overshoot
  return fmaxf(-most, fminf(most, m));
}

float hermite(float a, float b, float slopeA, float slopeB, float h, float u) {
  const float u2 = u * u, u3 = u2 * u;
  return a * (2.f * u3 - 3.f * u2 + 1.f) + b * (3.f * u2 - 2.f * u3) + h * (slopeA * (u3 - 2.f * u2 + u) + slopeB * (u3 - u2));
}

Settings glideSettings(const Settings *a, const Settings &b, const Settings &c, const Settings *d, const float h[3], float u) {
  static float Settings::*const kValues[] = {
      &Settings::fov, &Settings::roll, &Settings::focusDistance, &Settings::aperture, &Settings::shutter, &Settings::shake,
      &Settings::filterIntensity, &Settings::exposure, &Settings::contrast, &Settings::saturation, &Settings::gamma,
      &Settings::shadows, &Settings::highlights, &Settings::temperature, &Settings::tint, &Settings::vignette,
      &Settings::grain, &Settings::bloom, &Settings::lensFlare, &Settings::chromatic};
  Settings o = u >= 1.f ? c : b; // switches and lists
  for (float Settings::*v : kValues) {
    const bool far_ = v == &Settings::focusDistance; // by ratio: 1 to 2 m is as far as 10 to 20
    auto get = [&](const Settings &s) { return far_ ? logf(fmaxf(s.*v, 0.05f)) : s.*v; };
    const float p = get(b), q = get(c), slope = (q - p) / h[1];
    const float in = a ? passSlope((p - get(*a)) / h[0], h[0], slope, h[1]) : 0.f;
    const float out = d ? passSlope(slope, h[1], (get(*d) - q) / h[2], h[2]) : 0.f;
    const float r = hermite(p, q, in, out, h[1], u);
    o.*v = far_ ? expf(r) : r;
  }
  return o;
}

void applyLook(Settings &to, const Settings &look) {
  Settings s = look;
  s.fov = to.fov;
  s.roll = to.roll;
  s.focusDistance = to.focusDistance;
  s.grid = to.grid;
  to = s;
}

uint32_t newClipId() {
  static uint32_t s_last = 0;
  return ++s_last;
}

void sortKeys(ProjectClip &c) {
  std::stable_sort(c.keys.begin(), c.keys.end(), [](const Keyframe &a, const Keyframe &b) { return a.t < b.t; });
}

int keyAt(const ProjectClip &c, float t, float tol) {
  for (size_t i = 0; i < c.keys.size(); ++i)
    if (fabsf(c.keys[i].t - t) <= tol) return int(i);
  return -1;
}

std::string projectPath(const std::string &name) {
  return paths::sub("Projects") + "\\" + paths::safeFileName(name) + ".veproj";
}

// ---- Writing -----------------------------------------------------------------

static void writeSettings(FILE *f, const Settings &s) {
  fprintf(f, "  fov %g\n  roll %g\n  dof %d %g %g\n  shutter %g\n  shake %g\n  aspect %d\n  grid %d\n", s.fov,
          s.roll, s.dof ? 1 : 0, s.focusDistance, s.aperture, s.shutter, s.shake, s.aspect, s.grid ? 1 : 0);
  fprintf(f, "  filter %d %g\n  exposure %g\n  contrast %g\n  saturation %g\n  gamma %g\n", s.filter, s.filterIntensity,
          s.exposure, s.contrast, s.saturation, s.gamma);
  fprintf(f, "  shadows %g\n  highlights %g\n  temperature %g\n  tint %g\n  vignette %g\n  grain %g\n", s.shadows,
          s.highlights, s.temperature, s.tint, s.vignette, s.grain);
  fprintf(f, "  bloom %g\n  flare %g\n  chromatic %g\n  mirror %d\n", s.bloom, s.lensFlare, s.chromatic,
          s.mirror ? 1 : 0);
}

bool Project::save() {
  if (path.empty()) path = projectPath(name);
  std::string tmp = path + ".tmp";
  FILE *f = nullptr;
  if (fopen_s(&f, tmp.c_str(), "wb") != 0 || !f) return false;
  modified = int64_t(time(nullptr));
  fprintf(f, "viceeditor-project 1\nname %s\nmodified %lld\n", name.c_str(), (long long)modified);
  for (const ProjectClip &c : clips) {
    fprintf(f, "clip %s\n name %s\n trim %g %g\n speed %g\n ambient %d\n weather %lld\n time %d %d\n", c.path.c_str(),
            c.name.c_str(), c.in, c.out, c.speed, c.hideAmbient ? 1 : 0, static_cast<long long>(c.weather), c.hour, c.minute);
    fprintf(f, " volume %g\n", c.volume);
    fprintf(f, " radio %lld %g\n", static_cast<long long>(c.radio), c.radioVolume);
    if (c.fadeIn > 0 || c.fadeOut > 0 || c.cross > 0) fprintf(f, " fades %g %g %g\n", c.fadeIn, c.fadeOut, c.cross);
    for (const SpeedPoint &r : c.ramp) fprintf(f, " ramp %.9g %g\n", r.t, r.speed);
    if (c.hasView)
      fprintf(f, " view %d %d %d %g %g %g %g %g %g %g %g\n", c.viewGame ? 1 : 0, int(c.view.mode), c.view.target, c.view.pos[0],
              c.view.pos[1], c.view.pos[2], c.view.rot[0], c.view.rot[1], c.view.rot[2], c.view.s.fov, c.view.s.roll);
    fprintf(f, " look\n");
    writeSettings(f, c.look);
    for (const Keyframe &k : c.keys) {
      fprintf(f, " key %g\n  pos %g %g %g\n  rot %g %g %g\n  mode %d %d\n  transition %d\n", k.t, k.pos[0], k.pos[1],
              k.pos[2], k.rot[0], k.rot[1], k.rot[2], int(k.mode), k.target, int(k.transition));
      writeSettings(f, k.s);
    }
    for (const Light &l : c.lights) {
      fprintf(f, " light %d %d %d %g %g %g %d %d %d %g %g %d %d %g %g %d %d %g %g\n", l.on ? 1 : 0, int(l.mode),
              l.target, l.pos[0], l.pos[1], l.pos[2], l.rgb[0], l.rgb[1], l.rgb[2], l.intensity, l.range, l.preset,
              l.customColour ? 1 : 0, l.power, l.softness, l.shadows ? 1 : 0, l.aimAtTarget ? 1 : 0, l.aim[0], l.aim[1]);
      fprintf(f, " studio %d %g %d %d %g %g %g %g %g %g %g %g %g\n", l.level, l.rotation, l.type, l.shadowMode,
              l.inner, l.outer, l.areaW, l.areaH, l.rectH, l.rectV, l.hsv[0], l.hsv[1], l.hsv[2]);
      if (l.aimRides) fprintf(f, " rides 1\n");
    }
  }
  bool ok = ferror(f) == 0;
  fclose(f);
  if (!ok) return false;
  return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// ---- Reading -----------------------------------------------------------------

bool loadProject(const std::string &path, Project &out) {
  out = Project{};
  out.path = path;
  FILE *f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
  char line[1024];
  bool header = false;
  ProjectClip *clip = nullptr;
  Keyframe *key = nullptr;
  bool look = false; // reading the clip's own look
  while (fgets(line, sizeof(line), f)) {
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    const char *p = line;
    while (*p == ' ') ++p;
    char word[32] = {};
    int used = 0;
    if (sscanf_s(p, "%31s%n", word, unsigned(sizeof(word)), &used) != 1) continue;
    const char *rest = p + used;
    while (*rest == ' ') ++rest;
    std::string w = word;
    if (w == "viceeditor-project") { header = true; continue; }
    if (!header) break;
    if (w == "name" && !clip) out.name = rest;
    else if (w == "modified") out.modified = _atoi64(rest);
    else if (w == "clip") {
      out.clips.emplace_back();
      clip = &out.clips.back();
      clip->path = rest;
      key = nullptr;
      look = false;
    } else if (!clip) continue;
    else if (w == "name" && !key) clip->name = rest;
    else if (w == "trim") sscanf_s(rest, "%f %f", &clip->in, &clip->out);
    else if (w == "speed") clip->speed = float(atof(rest));
    else if (w == "fades") {
      sscanf_s(rest, "%f %f %f", &clip->fadeIn, &clip->fadeOut, &clip->cross);
      for (float *v : {&clip->fadeIn, &clip->fadeOut, &clip->cross}) *v = *v > 0.f ? fminf(*v, 10.f) : 0.f; // nan too
    } else if (w == "ramp") {
      SpeedPoint r;
      if (sscanf_s(rest, "%f %f", &r.t, &r.speed) == 2 && r.t >= 0.f && r.speed > 0.f) clip->ramp.push_back({r.t, film::legal(r.speed)});
    } else if (w == "ambient") clip->hideAmbient = atoi(rest) != 0;
    else if (w == "weather") clip->weather = atoll(rest);
    else if (w == "time") sscanf_s(rest, "%d %d", &clip->hour, &clip->minute);
    else if (w == "volume") clip->volume = fminf(1.f, fmaxf(0.f, float(atof(rest))));
    else if (w == "radio") {
      long long station = -1;
      float v = 0.7f;
      sscanf_s(rest, "%lld %f", &station, &v);
      clip->radio = station < -1 || station > 0xFFFFFFFFll ? -1 : station;
      clip->radioVolume = v > 0.f ? fminf(1.f, v) : 0.f; // nan too
    } else if (w == "view") {
      int game = 0, m = 0;
      Keyframe &v = clip->view;
      clip->hasView = sscanf_s(rest, "%d %d %d %f %f %f %f %f %f %f %f", &game, &m, &v.target, &v.pos[0], &v.pos[1], &v.pos[2],
                               &v.rot[0], &v.rot[1], &v.rot[2], &v.s.fov, &v.s.roll) == 11;
      clip->viewGame = game != 0;
      v.mode = CamMode(std::min(std::max(m, 0), int(CamMode::Count) - 1));
    } else if (w == "light") {
      Light l;
      int on = 1, mode = 1, r = 255, g = 255, b = 255, cc = 0, sh = 1, at = 1;
      // Older projects end after the range: the rest keeps its defaults.
      sscanf_s(rest, "%d %d %d %f %f %f %d %d %d %f %f %d %d %f %f %d %d %f %f", &on, &mode, &l.target, &l.pos[0],
               &l.pos[1], &l.pos[2], &r, &g, &b, &l.intensity, &l.range, &l.preset, &cc, &l.power, &l.softness, &sh, &at,
               &l.aim[0], &l.aim[1]);
      l.customColour = cc != 0;
      l.shadows = sh != 0;
      l.aimAtTarget = at != 0;
      l.on = on != 0;
      l.mode = LightMode(std::min(std::max(mode, 0), int(LightMode::Count) - 1));
      l.rgb[0] = uint8_t(r); l.rgb[1] = uint8_t(g); l.rgb[2] = uint8_t(b);
      // Before the Photo Studio rows: power 0..2 maps to the 0..100 slider, shadows off stays off.
      l.level = int(std::min(std::max(l.power * 50.f, 0.f), 100.f) + 0.5f);
      l.shadowMode = l.shadows ? -1 : 0;
      clip->lights.push_back(l);
    } else if (w == "studio" && !clip->lights.empty()) {
      Light &l = clip->lights.back();
      sscanf_s(rest, "%d %f %d %d %f %f %f %f %f %f %f %f %f", &l.level, &l.rotation, &l.type, &l.shadowMode, &l.inner,
               &l.outer, &l.areaW, &l.areaH, &l.rectH, &l.rectV, &l.hsv[0], &l.hsv[1], &l.hsv[2]);
    } else if (w == "rides" && !clip->lights.empty()) {
      clip->lights.back().aimRides = atoi(rest) != 0;
    } else if (w == "key") {
      clip->keys.emplace_back();
      key = &clip->keys.back();
      key->t = float(atof(rest));
    } else if (w == "look") {
      key = nullptr;
      look = true;
    } else if (!key && !look) continue;
    else if (key && w == "pos") sscanf_s(rest, "%f %f %f", &key->pos[0], &key->pos[1], &key->pos[2]);
    else if (key && w == "rot") sscanf_s(rest, "%f %f %f", &key->rot[0], &key->rot[1], &key->rot[2]);
    else if (key && w == "mode") {
      int m = 0;
      sscanf_s(rest, "%d %d", &m, &key->target);
      key->mode = CamMode(std::min(std::max(m, 0), int(CamMode::Count) - 1));
    } else if (key && w == "transition") key->transition = Transition(std::min(std::max(atoi(rest), 0), int(Transition::Count) - 1));
    else {
      Settings &s = key ? key->s : clip->look;
      int i = 0;
      if (w == "fov") s.fov = float(atof(rest));
      else if (w == "roll") s.roll = float(atof(rest));
      else if (w == "dof") { sscanf_s(rest, "%d %f %f", &i, &s.focusDistance, &s.aperture); s.dof = i != 0; }
      else if (w == "shutter") s.shutter = float(atof(rest));
      else if (w == "shake") s.shake = float(atof(rest));
      else if (w == "aspect") s.aspect = atoi(rest);
      else if (w == "grid") s.grid = atoi(rest) != 0;
      else if (w == "filter") sscanf_s(rest, "%d %f", &s.filter, &s.filterIntensity);
      else if (w == "exposure") s.exposure = float(atof(rest));
      else if (w == "contrast") s.contrast = float(atof(rest));
      else if (w == "saturation") s.saturation = float(atof(rest));
      else if (w == "gamma") s.gamma = float(atof(rest));
      else if (w == "shadows") s.shadows = float(atof(rest));
      else if (w == "highlights") s.highlights = float(atof(rest));
      else if (w == "temperature") s.temperature = float(atof(rest));
      else if (w == "tint") s.tint = float(atof(rest));
      else if (w == "vignette") s.vignette = float(atof(rest));
      else if (w == "grain") s.grain = float(atof(rest));
      else if (w == "bloom") s.bloom = float(atof(rest));
      else if (w == "flare") s.lensFlare = float(atof(rest));
      else if (w == "chromatic") s.chromatic = float(atof(rest));
      else if (w == "mirror") s.mirror = atoi(rest) != 0;
    }
  }
  fclose(f);
  for (ProjectClip &c : out.clips) {
    sortKeys(c);
    film::sortSpeedPoints(c);
  }
  if (out.name.empty()) {
    size_t slash = path.find_last_of("\\/"), dot = path.find_last_of('.');
    out.name = path.substr(slash + 1, dot - slash - 1);
  }
  return header;
}

std::vector<Project> listProjects() {
  std::vector<Project> list;
  std::string dir = paths::sub("Projects");
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((dir + "\\*.veproj").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return list;
  do {
    Project p;
    p.path = dir + "\\" + fd.cFileName;
    std::string file = fd.cFileName;
    p.name = file.substr(0, file.size() - 7);
    ULARGE_INTEGER t;
    t.LowPart = fd.ftLastWriteTime.dwLowDateTime;
    t.HighPart = fd.ftLastWriteTime.dwHighDateTime;
    p.modified = int64_t(t.QuadPart / 10000000ull - 11644473600ull);
    list.push_back(std::move(p));
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  std::sort(list.begin(), list.end(), [](const Project &a, const Project &b) { return a.modified > b.modified; });
  return list;
}

bool deleteProject(const std::string &path) {
  std::string from = path;
  from.push_back('\0');
  const std::string jpg = thumbs::fileFor(path); // its picture goes with it
  if (GetFileAttributesA(jpg.c_str()) != INVALID_FILE_ATTRIBUTES) {
    from += jpg;
    from.push_back('\0');
  }
  SHFILEOPSTRUCTA op{};
  op.wFunc = FO_DELETE;
  op.pFrom = from.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
  return SHFileOperationA(&op) == 0;
}

} // namespace ve
