#!/usr/bin/env bash
# ViceEditor - build the native Linux mod, build/ViceEditor.so, for VISE's Linux bundle.
#   ./build.sh           build it
#   ./build.sh deploy    the same, then copy it to $VISE_PLUGINS
# Needs clang++ (or CXX=g++), pkg-config, and the development files of xcb and libpulse.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
case "${1:-}" in
  ''|deploy) ;;
  *) echo "usage: $0 [deploy]" >&2; exit 2 ;;
esac
if [[ "${1:-}" == deploy && ! -d "${VISE_PLUGINS:-}" ]]; then
  echo "Set VISE_PLUGINS to VISE's plugins folder first." >&2; exit 1
fi
CXX="${CXX:-clang++}"
PKGS=(xcb xcb-xinput xcb-shape xcb-shm xcb-composite xcb-damage libpulse)
if ! command -v "$CXX" >/dev/null; then echo "No $CXX: install clang, or set CXX=g++." >&2; exit 1; fi
if ! pkg-config --exists "${PKGS[@]}"; then
  pkg-config --print-errors --exists "${PKGS[@]}" || true
  echo "Install the development packages of xcb (libxcb) and PulseAudio (libpulse)." >&2; exit 1
fi

OBJ=build/obj
rm -rf "$OBJ"
mkdir -p "$OBJ"
FLAGS=(-std=c++20 -O2 -g1 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -fno-strict-aliasing -pthread
  -Wall -Wno-unknown-pragmas -Wno-format-truncation -Wno-unused-function
  -D_GNU_SOURCE -DSC_HOST_VISE
  -Isrc/linux/include -Iexternal/vicehook/inc -Iexternal/vise/include -Iexternal/pengvin -Isrc -Isrc/vise -Isrc/ve -Isrc/linux)
read -ra LIBS <<<"$(pkg-config --cflags --libs "${PKGS[@]}")"
# Windows' halves of what src/linux does instead.
SKIP=' src/input.cpp src/logfile.cpp src/igcs_bridge.cpp src/reshade_link.cpp src/phonecam.cpp src/render.cpp
  src/vise/overlay.cpp src/ve/capture.cpp src/ve/hudhide.cpp src/ve/music.cpp '
SRC=()
for f in src/*.cpp src/vise/*.cpp src/ve/*.cpp src/linux/*.cpp src/linux/*.S; do
  [[ "$SKIP" =~ [[:space:]]"$f"[[:space:]] ]] || SRC+=("$f")
done
export CXX OBJ
printf '%s\0' "${SRC[@]}" | xargs -0 -P "$(nproc)" -I{} bash -c '
  src="$1"; shift
  extra=(); [[ "$src" == *.S ]] && extra=(-Wno-unused-command-line-argument)
  [[ "$src" == src/linux/stb.cpp ]] && extra=(-w)
  exec "$CXX" "$@" "${extra[@]}" -isystem external/stb -c "$src" -o "$OBJ/${src//\//_}.o"' _ {} "${FLAGS[@]}"
"$CXX" -shared -pthread -Wl,--no-undefined -Wl,-z,relro,-z,now -Wl,-soname,ViceEditor.so -Wl,--version-script=src/linux/exports.map -o build/ViceEditor.so "$OBJ"/*.o "${LIBS[@]}" -ldl
# PengVIn's package: the folder goes into its mods folder as it is.
PKG=build/vice-editor
rm -rf "$PKG"
mkdir -p "$PKG"
cp build/ViceEditor.so "$PKG/libvice_editor.so"
cp package/mod.toml package/README.md LICENSE THIRD_PARTY_NOTICES.txt "$PKG/"
echo "Built build/ViceEditor.so, and build/vice-editor for PengVIn"

if [[ "${1:-}" == deploy ]]; then
  cp build/ViceEditor.so "$VISE_PLUGINS/ViceEditor.so"
  echo "Deployed to $VISE_PLUGINS/ViceEditor.so"
fi
