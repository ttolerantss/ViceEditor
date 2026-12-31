#!/usr/bin/env bash
# Runs the Linux build's tests on an X server of their own. After ./build.sh.
# Needs Xvfb (or $XVFB) and xcb-xtest; the display number is $TEST_DISPLAY, else 77.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
CXX="${CXX:-clang++}"
T=build/test
rm -rf "$T"
mkdir -p "$T/plugins"
FLAGS=(-std=c++20 -O2 -g1 -pthread -D_GNU_SOURCE -DSC_HOST_VISE -Isrc/linux/include -Iexternal/vicehook/inc -Iexternal/vise/include -Iexternal/pengvin
  -Isrc -Isrc/vise -Isrc/ve -Isrc/linux -isystem external/stb)
read -ra LIBS <<<"$(pkg-config --libs xcb xcb-xinput xcb-shape xcb-shm xcb-composite xcb-damage xcb-xtest libpulse)"
OBJ=()
for o in build/obj/*.o; do [[ "$o" == *src_ve_exporter.cpp.o ]] || OBJ+=("$o"); done
"$CXX" "${FLAGS[@]}" -o "$T/plugins/test_platform" tools/test_platform.cpp "${OBJ[@]}" "${LIBS[@]}" -ldl &
"$CXX" -std=c++20 -g1 -Iexternal/vise/include -o "$T/test_load" tools/test_load.cpp "${LIBS[@]}" -ldl &
"$CXX" "${FLAGS[@]}" -Wl,--allow-multiple-definition -o "$T/test_camtrack" tools/test_camtrack.cpp build/obj/*.o "${LIBS[@]}" -ldl &
wait %1; wait %2; wait %3
cp build/ViceEditor.so "$T/plugins/"
export DISPLAY=":${TEST_DISPLAY:-77}"
"${XVFB:-Xvfb}" "$DISPLAY" -screen 0 1280x720x24 +extension Composite >"$T/xvfb.log" 2>&1 &
X=$!
trap 'kill $X 2>/dev/null || true' EXIT
for _ in $(seq 50); do [[ -S "/tmp/.X11-unix/X${DISPLAY#:}" ]] && break; sleep 0.1; done
bad=0
echo "== test_camtrack"; timeout 60 "$T/test_camtrack" || bad=1
echo "== test_platform"; timeout 60 "$T/plugins/test_platform" || bad=1
echo "== test_load"; timeout 60 "$T/test_load" "$PWD/$T/plugins/ViceEditor.so" ${SHOW:+"$SHOW"} || bad=1
exit $bad
