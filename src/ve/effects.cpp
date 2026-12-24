// ViceEditor - Photo Studio's effects (see effects.h).
#include "effects.h"
#include "nat.h"

#include <cmath>
#include <unordered_map>
#include <vector>

namespace ve::effects {
namespace {

struct Var {
  const char *name;
  float value;
};
struct Filter {
  const char *label;
  std::vector<Var> vars;
};

// Values from TC_mods_APFX.xml (scratch dump tc_photomode.txt). The game's
// names for the filters are not in the text tables we could read, so they are
// labelled by look.
const std::vector<Filter> &filters() {
  static const std::vector<Filter> f = {
      {"None", {}},
      {"Local Contrast", {{"postfx_local_exposure_sh_contrast", 0.25f}, {"postfx_local_exposure_hl_contrast", 0.75f},
                          {"postfx_local_exposure_dt_contrast", 2.0f}, {"postfx_local_exposure_blur_lum_amount", 1.0f}}},
      {"Local Contrast Bright", {{"postfx_exposure", 2.0f}, {"postfx_local_exposure_dt_contrast", 2.0f},
                                 {"postfx_local_exposure_blur_lum_amount", 0.6f}, {"postfx_local_exposure_hl_contrast", 0.75f},
                                 {"postfx_local_exposure_sh_contrast", 0.25f}}},
      {"Fisheye", {{"lens_dist_coeff", 0.75f}, {"lens_dist_use_auto_scaling", 1.0f},
                   {"postfx_local_exposure_sh_contrast", 0.5f}, {"postfx_local_exposure_hl_contrast", 0.75f}}},
      {"Detail", {{"postfx_local_exposure_blur_lum_amount", 0.75f}, {"postfx_local_exposure_dt_contrast", 2.0f},
                  {"postfx_local_exposure_sh_contrast", 0.5f}, {"postfx_exposure", 1.0f}}},
      {"Detail Bright", {{"postfx_exposure", 2.0f}, {"postfx_local_exposure_blur_lum_amount", 0.75f},
                         {"postfx_local_exposure_sh_contrast", 0.5f}, {"postfx_local_exposure_dt_contrast", 2.0f}}},
      {"Crisp", {{"postfx_local_exposure_hl_contrast", 0.75f}, {"postfx_local_exposure_blur_lum_amount", 0.75f},
                 {"postfx_local_exposure_sh_contrast", 0.5f}, {"postfx_local_exposure_dt_contrast", 2.0f}}},
      {"Crisp Bright", {{"postfx_exposure", 1.0f}, {"postfx_local_exposure_hl_contrast", 0.75f},
                        {"postfx_local_exposure_sh_contrast", 0.25f}, {"postfx_local_exposure_dt_contrast", 2.0f},
                        {"postfx_local_exposure_blur_lum_amount", 0.75f}}},
      {"Soft", {{"postfx_local_exposure_sh_contrast", 0.75f}, {"postfx_local_exposure_hl_contrast", 0.75f}}},
      {"Soft Bright", {{"postfx_local_exposure_sh_contrast", 0.25f}, {"postfx_local_exposure_hl_contrast", 0.75f},
                       {"postfx_exposure", 1.0f}}},
      {"Flat", {{"postfx_local_exposure_sh_contrast", 0.75f}, {"postfx_local_exposure_hl_contrast", 0.75f},
                {"postfx_desaturation", 1.1f}}},
  };
  return f;
}

// Variables we hold this frame (name hash -> value) and last frame.
std::unordered_map<uint32_t, float> g_now, g_held;

void hold(const char *name, float v) { g_now[nat::joaat(name)] = v; }
// The game's own value of a variable, read before we first override it and
// kept while we hold it (reading it back would return our own override).
std::unordered_map<uint32_t, float> g_gameVals;
float gameValue(const char *name) {
  uint32_t h = nat::joaat(name);
  auto it = g_gameVals.find(h);
  if (it != g_gameVals.end() && g_held.count(h)) return it->second;
  float v = nat::tcvGet(h);
  if (std::isnan(v)) v = 0.f;
  g_gameVals[h] = v;
  return v;
}
float lerp(float a, float b, float k) { return a + (b - a) * k; }
// A signed slider -1..1 to the Min..Max pair, 0 = neutral.
float signedTo(float s, float min, float neutral, float max) { return s < 0 ? lerp(neutral, min, -s) : lerp(neutral, max, s); }

} // namespace

int filterCount() { return int(filters().size()); }
const char *filterName(int i) { return i >= 0 && i < filterCount() ? filters()[size_t(i)].label : "None"; }

void apply(const Settings &s, int cam) {
  g_now.clear();
  bool grade = s.exposure != 0 || s.saturation != 0 || s.gamma != 0 || s.shadows != 0 || s.highlights != 0 ||
               s.contrast != 0;
  if (grade) {
    hold("postfx_color_grading_alt_enabled", 1.0f);
    hold("postfx_color_grading_alt_global_gain_a", signedTo(s.exposure, 0.0f, 1.0f, 2.0f));
    hold("postfx_color_grading_alt_global_saturation_a", signedTo(s.saturation, 0.0f, 1.0f, 2.0f));
    hold("postfx_color_grading_alt_global_gamma_a", signedTo(s.gamma, 0.5f, 1.0f, 2.0f));
    // Contrast: shadows down and highlights up together (Photo Studio's Contrast slider).
    float sh = fmaxf(-1.f, fminf(1.f, s.shadows - s.contrast));
    float hl = fmaxf(-1.f, fminf(1.f, s.highlights + s.contrast));
    hold("postfx_color_grading_alt_shadows_offset_a", signedTo(sh, -0.1f, 0.0f, 0.1f));
    hold("postfx_color_grading_alt_shadows_gain_a", signedTo(sh, 0.0f, 1.0f, 2.0f));
    hold("postfx_color_grading_alt_highlights_offset_a", signedTo(hl, -0.1f, 0.0f, 0.1f));
    hold("postfx_color_grading_alt_highlights_gain_a", signedTo(hl, 0.0f, 1.0f, 2.0f));
  }
  if (s.temperature != 0) {
    float game = gameValue("postfx_white_balance_dst_color_temp");
    if (game < 1000.f) game = 6500.f;
    hold("postfx_white_balance_dst_color_temp", signedTo(s.temperature, 2500.f, game, 8000.f));
  }
  if (s.tint != 0) hold("postfx_white_balance_src_color_tint", s.tint);
  if (s.vignette > 0) hold("postfx_vignette_intensity", s.vignette);
  if (s.grain > 0) hold("postfx_noise", s.grain);
  if (s.bloom > 0) hold("postfx_intensity_bloom", s.bloom);
  if (s.lensFlare > 0) hold("postfx_lens_flares_intensity", s.lensFlare * 0.1f);
  if (s.chromatic > 0) {
    hold("chrom_aberration_coeff", -0.1f * s.chromatic);
    hold("chrom_aberration_coeff2", -0.05f * s.chromatic);
  }
  if (s.mirror) hold("postfx_uv_transform_flip_x", 1.0f);
  if (s.filter > 0 && s.filter < filterCount())
    for (const Var &v : filters()[size_t(s.filter)].vars)
      hold(v.name, lerp(gameValue(v.name), v.value, s.filterIntensity));

  // Set this frame's values; give back the ones no longer held.
  for (auto &kv : g_now) nat::tcvSet(kv.first, kv.second);
  for (auto &kv : g_held)
    if (!g_now.count(kv.first)) {
      nat::tcvClear(kv.first);
      g_gameVals.erase(kv.first);
    }
  g_held = g_now;

  // Camera side.
  if (cam >= 0) {
    nat::camFocusDistance(cam, s.dof ? s.focusDistance : 1000.f);
    // _SET_CAM_DOF_PARAMS takes a struct in GTA V's layout (unverified here):
    // near/far focus planes around the focus distance, narrowed by aperture.
    if (s.dof) {
      float spread = s.focusDistance * (0.05f + s.aperture * 0.9f);
      alignas(16) float dofp[8] = {fmaxf(0.05f, s.focusDistance - spread), s.focusDistance, s.focusDistance + spread,
                                   s.focusDistance + spread * 4.f, 1.0f, 0, 0, 0};
      vh::invoke<void>(0x0B0E404D1B486BA1ull, cam, reinterpret_cast<uint64_t>(dofp));
    } else {
      nat::camDofClear(cam); // or the last blur stays on for every keyframe after it
    }
    nat::camMotionBlur(cam, s.shutter);
  }
}

void clear() {
  for (auto &kv : g_held) nat::tcvClear(kv.first);
  g_held.clear();
  g_gameVals.clear();
  g_now.clear();
}

} // namespace ve::effects
