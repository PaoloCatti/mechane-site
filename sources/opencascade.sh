#!/bin/sh
# STEP import (slice B2, decision 15): Open CASCADE Technology from a pinned source, with Mechane's small C reader
# (Packages/MechaneKit/Native/MechaneSTEP), built into one dynamic framework the Mac app embeds.
#   sh scripts/opencascade.sh            build the framework, if missing (CI does)
#   sh scripts/opencascade.sh rebuild    build it again from the pinned source
#   sh scripts/opencascade.sh testmodel  write the STEP test model (scripts/step-test-model)
# The LGPL 2.1 asks that a user can replace the library: it is linked dynamically, and this script, the reader's two
# files and the library's source are published with the app (docs/licences). Only what reading STEP needs is built:
# foundation, modelling data and algorithms, the application framework and data exchange, as static libraries linked
# into the framework, which exports the reader's functions only.
set -eu
cd "$(dirname "$0")/.."
ROOT="$PWD"
TOOLS="$ROOT/.tools"
OUT="$ROOT/Packages/MechaneKit/Binaries/MechaneSTEP.xcframework"
NATIVE="$ROOT/Packages/MechaneKit/Native/MechaneSTEP"
MODE="${1:-build}"

OCCT_VERSION=8.0.1
OCCT_SHA=0d6913eae4bcc09a3653ceced6dda1aec11c35a1513d4c06762c9b002092c68a  # GitHub's tag archive, 25/10/2026

# The framework matches its inputs exactly (the licence offers their source): any change to them builds it again.
STAMP=$(cat "$0" "$NATIVE/mechane_step.cpp" "$NATIVE/mechane_step.h" | shasum -a 256 | cut -c1-16)-$OCCT_VERSION
STAMP_FILE="$(dirname "$OUT")/MechaneSTEP.stamp"
if [ "$MODE" = "build" ] && [ -f "$OUT/Info.plist" ] && [ "$(cat "$STAMP_FILE" 2>/dev/null)" = "$STAMP" ]; then exit 0; fi

sh scripts/test-broker.sh > /dev/null  # for CMake
CMAKE="$TOOLS/build/cmake-4.4.4-macos-universal/CMake.app/Contents/bin/cmake"
JOBS=$(sysctl -n hw.ncpu)
mkdir -p "$TOOLS/downloads" "$TOOLS/build"
TAR="$TOOLS/downloads/OCCT-$OCCT_VERSION.tar.gz"
[ -f "$TAR" ] || curl -fsSL -o "$TAR" "https://github.com/Open-Cascade-SAS/OCCT/archive/refs/tags/V$(echo $OCCT_VERSION | tr . _).tar.gz"
echo "$OCCT_SHA  $TAR" | shasum -a 256 -c - > /dev/null || { echo "OCCT-$OCCT_VERSION.tar.gz does not match its pinned SHA-256." >&2; exit 1; }
SRC="$TOOLS/build/OCCT-$(echo $OCCT_VERSION | tr . _)"
[ -d "$SRC" ] || tar -xzf "$TAR" -C "$TOOLS/build"

INSTALL="$TOOLS/occt-$OCCT_VERSION"
if [ "$MODE" = "rebuild" ]; then rm -rf "$TOOLS/build/occt-build" "$INSTALL"; fi
if [ ! -d "$INSTALL/lib" ]; then
    echo "Building Open CASCADE Technology $OCCT_VERSION (about 8 minutes)..."
    "$CMAKE" -S "$SRC" -B "$TOOLS/build/occt-build" -DCMAKE_BUILD_TYPE=Release -DBUILD_LIBRARY_TYPE=Static \
        -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DINSTALL_DIR="$INSTALL" -DCMAKE_INSTALL_PREFIX="$INSTALL" \
        -DBUILD_MODULE_Draw=OFF -DBUILD_MODULE_Visualization=OFF -DBUILD_MODULE_DETools=OFF \
        -DBUILD_DOC_Overview=OFF -DBUILD_SAMPLES_QT=OFF \
        -DUSE_FREETYPE=OFF -DUSE_OPENGL=OFF -DUSE_GLES2=OFF -DUSE_TK=OFF -DUSE_RAPIDJSON=OFF -DUSE_DRACO=OFF \
        -DUSE_TBB=OFF -DUSE_VTK=OFF -DUSE_FFMPEG=OFF -DUSE_FREEIMAGE=OFF -DUSE_OPENVR=OFF > "$TOOLS/build/occt-configure.log"
    "$CMAKE" --build "$TOOLS/build/occt-build" -j"$JOBS" > "$TOOLS/build/occt-build.log"
    "$CMAKE" --install "$TOOLS/build/occt-build" > /dev/null
fi
INCLUDE=$(dirname "$(find "$INSTALL" -name Standard_Failure.hxx | head -1)")
LIBS=$(find "$INSTALL" -name 'libTK*.a' | sort)

if [ "$MODE" = "testmodel" ]; then
    MAKER="$TOOLS/build/step-test-model"
    # shellcheck disable=SC2086
    xcrun clang++ -std=c++17 -O1 -arch arm64 -mmacosx-version-min=27.0 -I"$INCLUDE" \
        "$ROOT/scripts/step-test-model/make.cpp" $LIBS -framework Foundation -o "$MAKER"
    "$MAKER" "$ROOT/Packages/MechaneKit/Tests/TwinImportTests/Models/skid.step"
    exit 0
fi

# The framework: the reader linked with the libraries, exporting the reader's functions only.
WORK="$TOOLS/build/mechane-step"
rm -rf "$WORK" "$OUT"
FW="$WORK/MechaneSTEP.framework"
mkdir -p "$FW/Versions/A/Headers" "$FW/Versions/A/Modules" "$FW/Versions/A/Resources"
xcrun clang++ -std=c++17 -O2 -arch arm64 -mmacosx-version-min=27.0 -fvisibility=hidden -Wall -Werror -I"$INCLUDE" \
    -c "$NATIVE/mechane_step.cpp" -o "$WORK/mechane_step.o"
printf '_mx_step_*\n' > "$WORK/exports"
# shellcheck disable=SC2086
xcrun clang++ -dynamiclib -arch arm64 -mmacosx-version-min=27.0 "$WORK/mechane_step.o" $LIBS \
    -framework Foundation -Wl,-exported_symbols_list,"$WORK/exports" -Wl,-dead_strip \
    -install_name @rpath/MechaneSTEP.framework/Versions/A/MechaneSTEP -o "$FW/Versions/A/MechaneSTEP"
cp "$NATIVE/mechane_step.h" "$FW/Versions/A/Headers/"
cat > "$FW/Versions/A/Modules/module.modulemap" <<MAP
framework module MechaneSTEP {
    header "mechane_step.h"
    export *
}
MAP
cat > "$FW/Versions/A/Resources/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>CFBundleExecutable</key><string>MechaneSTEP</string>
    <key>CFBundleIdentifier</key><string>app.mechane.MechaneSTEP</string>
    <key>CFBundleName</key><string>MechaneSTEP</string>
    <key>CFBundlePackageType</key><string>FMWK</string>
    <key>CFBundleShortVersionString</key><string>$OCCT_VERSION</string>
    <key>CFBundleVersion</key><string>$OCCT_VERSION</string>
    <key>LSMinimumSystemVersion</key><string>27.0</string>
</dict></plist>
PLIST
# The library's licence and exception travel with it.
cp "$SRC/LICENSE_LGPL_21.txt" "$SRC/OCCT_LGPL_EXCEPTION.txt" "$FW/Versions/A/Resources/" 2>/dev/null ||
    find "$SRC" -maxdepth 1 -iname '*LGPL*' -exec cp {} "$FW/Versions/A/Resources/" \;
ln -s A "$FW/Versions/Current"
for item in MechaneSTEP Headers Modules Resources; do ln -s "Versions/Current/$item" "$FW/$item"; done
mkdir -p "$(dirname "$OUT")"
xcodebuild -create-xcframework -framework "$FW" -output "$OUT" > /dev/null
echo "$STAMP" > "$STAMP_FILE"
echo "Built $OUT"
