#!/usr/bin/env bash
# Builds a Release build of DAW Share for this Mac's architecture, or the one named in ARCH, runs the tests,
# seals the bundles ad hoc and zips VST3, AU and the standalone app.
set -euo pipefail

cd "$(dirname "$0")/.."

VERSION=$(grep -m1 'project(DawShare VERSION' CMakeLists.txt | sed -E 's/.*VERSION ([0-9.]+).*/\1/')
ARCH="${ARCH:-$(uname -m)}"
BUILD_DIR="build-release"
DIST_DIR="dist"

cmake -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 \
    -DCMAKE_OSX_ARCHITECTURES="$ARCH" ${OPENSSL_ROOT_DIR:+-DOPENSSL_ROOT_DIR="$OPENSSL_ROOT_DIR"}
cmake --build "$BUILD_DIR" -j "$(sysctl -n hw.ncpu)"
ctest --test-dir "$BUILD_DIR" --output-on-failure

ARTEFACTS="$BUILD_DIR/DawShare_artefacts/Release"
for bundle in "$ARTEFACTS/VST3/DAW Share.vst3" "$ARTEFACTS/AU/DAW Share.component" "$ARTEFACTS/Standalone/DAW Share.app"; do
    codesign --force --deep --sign - --timestamp=none "$bundle"
    codesign --verify --deep --strict "$bundle"
done

lipo -archs "$ARTEFACTS/VST3/DAW Share.vst3/Contents/MacOS/DAW Share" | grep -qx "$ARCH" || { echo "wrong architecture" >&2; exit 1; }

# Static linking is the point: no Homebrew library may be referenced.
if otool -L "$ARTEFACTS/VST3/DAW Share.vst3/Contents/MacOS/DAW Share" | grep -q '/opt/homebrew\|/usr/local'; then
    echo "binary links a non-system dynamic library" >&2
    exit 1
fi

rm -rf "$DIST_DIR"
STAGE="$DIST_DIR/DAW-Share-${VERSION}"
mkdir -p "$STAGE"
cp -R "$ARTEFACTS/VST3/DAW Share.vst3" "$ARTEFACTS/AU/DAW Share.component" "$ARTEFACTS/Standalone/DAW Share.app" "$STAGE/"
cp README.md "$STAGE/"
(cd "$DIST_DIR" && ditto -c -k --keepParent "DAW-Share-${VERSION}" "DAW-Share-macOS-${ARCH}.zip")

PKG_ROOT="$BUILD_DIR/pkg-root"
rm -rf "$PKG_ROOT"
mkdir -p "$PKG_ROOT/Library/Audio/Plug-Ins/VST3" "$PKG_ROOT/Library/Audio/Plug-Ins/Components" "$PKG_ROOT/Applications"
cp -R "$STAGE/DAW Share.vst3" "$PKG_ROOT/Library/Audio/Plug-Ins/VST3/"
cp -R "$STAGE/DAW Share.component" "$PKG_ROOT/Library/Audio/Plug-Ins/Components/"
cp -R "$STAGE/DAW Share.app" "$PKG_ROOT/Applications/"
# By default the installer would put the app wherever an older copy already is, instead of in Applications.
pkgbuild --analyze --root "$PKG_ROOT" "$BUILD_DIR/components.plist"
for ((i = 0; ; i++)); do
    /usr/libexec/PlistBuddy -c "Print :$i" "$BUILD_DIR/components.plist" >/dev/null 2>&1 || break
    # Only the app has this setting; plugins are never relocated.
    if /usr/libexec/PlistBuddy -c "Print :$i:BundleIsRelocatable" "$BUILD_DIR/components.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :$i:BundleIsRelocatable false" "$BUILD_DIR/components.plist"
    fi
done
pkgbuild --root "$PKG_ROOT" --component-plist "$BUILD_DIR/components.plist" --scripts installer/macos --identifier audio.local.daw-share.pkg --version "$VERSION" --install-location / "$DIST_DIR/DAW-Share-macOS-${ARCH}.pkg"
echo "Packaged: DAW-Share-macOS-${ARCH}.zip and .pkg in $DIST_DIR (ad-hoc signed, not notarized)"
