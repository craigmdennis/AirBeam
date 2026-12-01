#!/usr/bin/env bash
# Builds AirBeam.app, signs and notarizes it with the embedded driver, and
# packages it as dist/AirBeam-<version>.dmg, with the window background drawn
# by scripts/dmg-background.swift into resources/dmg.
#
# Requires:
#   SIGN_IDENTITY   a "Developer ID Application: ..." identity in the keychain
#   NOTARY_PROFILE  a notarytool keychain profile, created once with
#                   xcrun notarytool store-credentials <name> --apple-id <id> --team-id <team>
#
# Usage: SIGN_IDENTITY="Developer ID Application: ..." NOTARY_PROFILE=... scripts/release.sh
set -euo pipefail

: "${SIGN_IDENTITY:?Set SIGN_IDENTITY to a Developer ID Application identity}"
: "${NOTARY_PROFILE:?Set NOTARY_PROFILE to a notarytool keychain profile}"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build-release"
DIST="$ROOT/dist"
VERSION="$(sed -nE 's/^  VERSION ([0-9.]+)$/\1/p' "$ROOT/CMakeLists.txt")"
DRIVER="$BUILD/source/AirBeamASP/AirBeamASP.driver"
APP="$BUILD/source/AirBeam/AirBeam.app"
DMG="$DIST/AirBeam-$VERSION.dmg"

notarize() {
  local out
  out="$(xcrun notarytool submit "$1" --keychain-profile "$NOTARY_PROFILE" --wait)"
  echo "$out"
  grep -q "status: Accepted" <<<"$out"
}

echo "== Building AirBeam $VERSION"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" --target AirBeam

echo "== Signing and notarizing the driver"
codesign --force --options runtime --timestamp --sign "$SIGN_IDENTITY" "$DRIVER"
ditto -c -k --keepParent "$DRIVER" "$BUILD/AirBeamASP.driver.zip"
notarize "$BUILD/AirBeamASP.driver.zip"
xcrun stapler staple "$DRIVER"

# The app copies this driver into /Library/Audio/Plug-Ins/HAL, so it must be
# the signed and stapled copy. Signing the app below seals it as a resource.
rm -rf "$APP/Contents/Resources/AirBeamASP.driver"
ditto "$DRIVER" "$APP/Contents/Resources/AirBeamASP.driver"

echo "== Signing the app"
codesign --force --options runtime --timestamp --sign "$SIGN_IDENTITY" "$APP"
codesign --verify --strict --verbose=2 "$APP"

echo "== Building the disk image"
# dmgbuild writes the Finder window layout (background, icon positions)
# directly, without scripting Finder.
python3 -m venv "$BUILD/venv"
"$BUILD/venv/bin/pip" install --quiet "dmgbuild>=1.6,<2"
tiffutil -cathidpicheck "$ROOT/resources/dmg/background.png" \
  "$ROOT/resources/dmg/background@2x.png" -out "$BUILD/background.tiff"
mkdir -p "$DIST"
rm -f "$DMG"
"$BUILD/venv/bin/dmgbuild" -s "$ROOT/scripts/dmg-settings.py" \
  -D app="$APP" -D background="$BUILD/background.tiff" "AirBeam $VERSION" "$DMG"
codesign --force --timestamp --sign "$SIGN_IDENTITY" "$DMG"

echo "== Notarizing the disk image"
notarize "$DMG"
xcrun stapler staple "$DMG"
spctl --assess --type open --context context:primary-signature --verbose "$DMG"

echo "== Done: $DMG"
