#!/usr/bin/env bash
# Builds, Developer-ID signs, optionally Apple-notarizes, and staples a macOS Universal DMG
# from a staged directory containing signed DDSP Effect/Synth bundles, Models/, and installer script.
#
# Usage:
#   SIGN_IDENTITY="Developer ID Application: ..." NOTARY_PROFILE="milkweed-notary" \
#     ./scripts/package_macos_dmg.sh <staged-dir> <output-dmg> <volume-name> [keychain-path]
set -euo pipefail

if [[ $# -lt 3 ]]; then
  echo "Usage: $0 <staged-dir> <output-dmg> <volume-name> [keychain-path]" >&2
  exit 1
fi

STAGE_DIR="$1"
OUT_DMG="$2"
VOL_NAME="$3"
KEYCHAIN_PATH="${4:-}"

rm -f "$OUT_DMG"
hdiutil create \
  -volname "$VOL_NAME" \
  -srcfolder "$STAGE_DIR" \
  -ov \
  -format UDZO \
  "$OUT_DMG"

if [[ -n "${SIGN_IDENTITY:-}" ]]; then
  SIGN_ARGS=(--force --timestamp --sign "$SIGN_IDENTITY")
  if [[ -n "$KEYCHAIN_PATH" ]]; then
    SIGN_ARGS+=(--keychain "$KEYCHAIN_PATH")
  fi
  codesign "${SIGN_ARGS[@]}" "$OUT_DMG"
  codesign --verify --verbose=2 "$OUT_DMG"
fi

if [[ -n "${NOTARY_PROFILE:-}" ]]; then
  xcrun notarytool submit "$OUT_DMG" \
    --keychain-profile "$NOTARY_PROFILE" \
    --wait
  xcrun stapler staple "$OUT_DMG"
  xcrun stapler validate "$OUT_DMG"
fi

echo "DMG ready: $OUT_DMG"
