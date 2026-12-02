#!/usr/bin/env bash
# Builds, Developer-ID signs, optionally Apple-notarizes, and staples a macOS Universal DMG
# from a staged directory containing signed DDSP Effect/Synth bundles, Models/, and installer script.
#
# Usage:
#   SIGN_IDENTITY="Developer ID Application: ..." NOTARY_PROFILE="milkweed-notary" \
#     ./scripts/package_macos_dmg.sh <staged-dir> <output-dmg> <volume-name> [keychain-path]
#
# Alternatively, supply APPLE_ID, APPLE_TEAM_ID, and APPLE_APP_SPECIFIC_PASSWORD for CI notarization.
# Set STAPLE_BUNDLES=1 to also staple all signed plugin/app bundles inside <staged-dir>.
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

NOTARIZED=0
if [[ -n "${NOTARY_PROFILE:-}" ]]; then
  xcrun notarytool submit "$OUT_DMG" \
    --keychain-profile "$NOTARY_PROFILE" \
    --wait
  NOTARIZED=1
elif [[ -n "${APPLE_ID:-}" && -n "${APPLE_TEAM_ID:-}" && -n "${APPLE_APP_SPECIFIC_PASSWORD:-}" ]]; then
  xcrun notarytool submit "$OUT_DMG" \
    --apple-id "$APPLE_ID" \
    --team-id "$APPLE_TEAM_ID" \
    --password "$APPLE_APP_SPECIFIC_PASSWORD" \
    --wait
  NOTARIZED=1
fi

if [[ "$NOTARIZED" -eq 1 ]]; then
  xcrun stapler staple "$OUT_DMG"
  xcrun stapler validate "$OUT_DMG"

  if [[ "${STAPLE_BUNDLES:-0}" -eq 1 ]]; then
    for bundle in \
      "$STAGE_DIR/DDSP Effect.vst3" \
      "$STAGE_DIR/DDSP Effect.component" \
      "$STAGE_DIR/DDSP Effect.clap" \
      "$STAGE_DIR/DDSP Effect.app" \
      "$STAGE_DIR/DDSP Synth.vst3" \
      "$STAGE_DIR/DDSP Synth.component" \
      "$STAGE_DIR/DDSP Synth.clap" \
      "$STAGE_DIR/DDSP Synth.app"; do
      if [[ -d "$bundle" ]]; then
        xcrun stapler staple "$bundle"
        xcrun stapler validate "$bundle"
      fi
    done
  fi
fi

echo "DMG ready: $OUT_DMG"
