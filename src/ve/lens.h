// ViceEditor - the lens behind Depth of Field: the game's own arithmetic, so the
// numbers in the menu are the ones the picture is made with.
#pragma once
#include <cmath>
#include <cstdint>

namespace ve::lens {

// Settings::aperture (0 wide .. 1 narrow) as an f-number, f/1.4 to f/22 in equal
// stops. The range is ours: Photo Studio's own limits sit in a data file we
// haven't found.
inline float fNumber(float aperture) {
  const float k = aperture < 0.f ? 0.f : (aperture > 1.f ? 1.f : aperture);
  return 1.4f * powf(22.f / 1.4f, k);
}

// Focal length (mm) of a field of view (degrees), on the game's 24 mm high sensor.
inline float focalLength(float fov) {
  const float f = fov < 1.f ? 1.f : (fov > 130.f ? 130.f : fov);
  return 12.f / tanf(f * 0.008726646f);
}

// What is sharp, in metres, as the game works it out for its Focus Guide.
// far < 0: everything beyond near.
struct Range { float near_, far_; };
inline Range sharp(float focal, float fnum, float metres) {
  const float H = focal * focal / (fnum * 0.0286667f) + focal; // hyperfocal, mm
  const float mm = metres * 1000.f;
  return {metres * (H - focal) / (H + mm - 2.f * focal), mm >= H ? -1.f : metres * (H - focal) / (H - mm)};
}

// What _SET_CAM_DOF_PARAMS reads (1.0.2.1, 0x143CDE4F0). It is not GTA V's struct.
#pragma pack(push, 1)
struct CamDof {
  float fnum;                         // +0x00, used only while useFnum is set
  float fnumMin = 0.5f, fnumMax = 256.f;   // the game's defaults (names inferred)
  float focal;                        // +0x0C, mm
  float focalMin = 35.f, focalMax = 50.f;  // the game's defaults (names inferred)
  uint8_t useFnum = 1;                // +0x18: put fnum on the lens
  uint8_t unknown19 = 0;
  uint8_t fovFromFocal = 0;           // +0x1A: would take over the field of view
  uint8_t clampFov = 0;               // +0x1B: would hold it between focalMin and focalMax
  uint8_t unknown1C = 0;
  uint8_t pad[3] = {};
};
#pragma pack(pop)
static_assert(sizeof(CamDof) == 0x20, "layout");

} // namespace ve::lens
