#!/usr/bin/env bash
# Merges macOS arm64 and x86_64 staged plugin directories into a Universal (arm64 + x86_64)
# directory containing AU, VST3, CLAP, Standalone apps, Models/, and the macOS installer script.
# Optionally Developer-ID signs all bundles when SIGN_IDENTITY is set.
#
# Usage:
#   [SIGN_IDENTITY="Developer ID Application: ..."] [SIGN_KEYCHAIN="/path/to.keychain-db"] \
#     ./scripts/assemble_macos_universal.sh <arm64-stage-dir> <x86_64-stage-dir> <out-stage-dir>
set -euo pipefail

if [[ $# -lt 3 ]]; then
  echo "Usage: $0 <arm64-stage-dir> <x86_64-stage-dir> <out-stage-dir>" >&2
  exit 1
fi

ARM_DIR="$1"
X64_DIR="$2"
OUT_DIR="$3"

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/Models"

merge_bundle() {
  local bundle_name="$1"
  local exec_name="$2"

  local arm_bundle="$ARM_DIR/$bundle_name"
  local x64_bundle="$X64_DIR/$bundle_name"
  local out_bundle="$OUT_DIR/$bundle_name"

  if [[ ! -d "$arm_bundle" || ! -d "$x64_bundle" ]]; then
    echo "Skipping missing bundle: $bundle_name" >&2
    return 1
  fi

  ditto "$arm_bundle" "$out_bundle"
  lipo -create \
    "$arm_bundle/Contents/MacOS/$exec_name" \
    "$x64_bundle/Contents/MacOS/$exec_name" \
    -output "$out_bundle/Contents/MacOS/$exec_name"

  local info
  info="$(lipo -info "$out_bundle/Contents/MacOS/$exec_name")"
  echo "Merged $bundle_name: $info"
  if [[ "$info" != *"arm64"* || "$info" != *"x86_64"* ]]; then
    echo "ERROR: $bundle_name is not a Universal binary" >&2
    exit 1
  fi
}

BUNDLES=(
  "DDSP Effect.vst3:DDSP Effect"
  "DDSP Effect.component:DDSP Effect"
  "DDSP Effect.clap:DDSP Effect"
  "DDSP Effect.app:DDSP Effect"
  "DDSP Synth.vst3:DDSP Synth"
  "DDSP Synth.component:DDSP Synth"
  "DDSP Synth.clap:DDSP Synth"
  "DDSP Synth.app:DDSP Synth"
)

for entry in "${BUNDLES[@]}"; do
  bundle="${entry%%:*}"
  exec_name="${entry#*:}"
  merge_bundle "$bundle" "$exec_name"
done

cp -f "$ARM_DIR/Models/"*.tflite "$OUT_DIR/Models/"
if [[ -f "$ARM_DIR/Models/LICENSE" ]]; then
  cp -f "$ARM_DIR/Models/LICENSE" "$OUT_DIR/Models/"
fi
cp -f "$ARM_DIR/Install DDSP-VST.command" "$OUT_DIR/Install DDSP-VST.command"
chmod +x "$OUT_DIR/Install DDSP-VST.command"

if [[ -n "${SIGN_IDENTITY:-}" ]]; then
  SIGN_ARGS=(--force --deep --options runtime --timestamp --sign "$SIGN_IDENTITY")
  if [[ -n "${SIGN_KEYCHAIN:-}" ]]; then
    SIGN_ARGS+=(--keychain "$SIGN_KEYCHAIN")
  fi

  for entry in "${BUNDLES[@]}"; do
    bundle="${entry%%:*}"
    target="$OUT_DIR/$bundle"
    echo "Signing $bundle..."
    codesign "${SIGN_ARGS[@]}" "$target"
    codesign --verify --deep --strict --verbose=2 "$target"
  done
fi

echo "Universal macOS stage ready: $OUT_DIR"
