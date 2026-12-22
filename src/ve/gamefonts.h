// ViceEditor - the game's own UI typefaces, read from its files at start.
//
// GTA VI's menu faces (gta_art_deco_*) are DefineFont3 outlines in the Scaleform
// font library gfxfontlib_efigs.gfx, stored in data.rpf as a run of zlib chunks
// (docs/ui-design-system/typography.md, tooling-notes.md). This reads that run
// (read-only), inflates it, and rebuilds each face as an in-memory TrueType
// font that DirectWrite can use. Nothing is written to disk or to the game folder.
//
// Ported from our own docs/ui-design-system/scripts/gfxfont2ttf.py and
// reassemble.py (written from the public SWF 10 and OpenType specs); the RPF9
// chunk layout is from JoshRob297/rpf9-research. The fonts are Rockstar's and
// their foundries': they are only ever held in memory here.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ve::gamefonts {

struct Face {
  std::string name;            // e.g. "gta_art_deco_regular"
  std::vector<uint8_t> ttf;    // a complete TrueType file
};

// Faces whose name contains `filter` (empty: all). why explains a failure.
bool load(std::vector<Face> &out, std::string &why, const char *filter = "gta_art_deco");

} // namespace ve::gamefonts
