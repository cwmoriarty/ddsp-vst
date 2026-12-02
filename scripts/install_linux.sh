#!/usr/bin/env bash
# Installs DDSP-VST plugins (VST3, LV2, CLAP), Standalone binaries, and shared bundled models on Linux.
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

VST3_DIR="${HOME}/.vst3"
LV2_DIR="${HOME}/.lv2"
CLAP_DIR="${HOME}/.clap"
BIN_DIR="${HOME}/.local/bin"
MODELS_DIR="${HOME}/.local/share/ddsp-vst/models"

mkdir -p "$VST3_DIR" "$LV2_DIR" "$CLAP_DIR" "$BIN_DIR" "$MODELS_DIR"

echo "Installing VST3 plugins to $VST3_DIR..."
rm -rf "$VST3_DIR/DDSP Effect.vst3" "$VST3_DIR/DDSP Synth.vst3"
cp -a "$SRC_DIR/DDSP Effect.vst3" "$VST3_DIR/"
cp -a "$SRC_DIR/DDSP Synth.vst3" "$VST3_DIR/"

if [[ -d "$SRC_DIR/DDSP Effect.lv2" ]]; then
  echo "Installing LV2 plugins to $LV2_DIR..."
  rm -rf "$LV2_DIR/DDSP Effect.lv2" "$LV2_DIR/DDSP Synth.lv2"
  cp -a "$SRC_DIR/DDSP Effect.lv2" "$LV2_DIR/"
  cp -a "$SRC_DIR/DDSP Synth.lv2" "$LV2_DIR/"
fi

if [[ -f "$SRC_DIR/DDSP Effect.clap" ]]; then
  echo "Installing CLAP plugins to $CLAP_DIR..."
  cp -a "$SRC_DIR/DDSP Effect.clap" "$CLAP_DIR/"
  cp -a "$SRC_DIR/DDSP Synth.clap" "$CLAP_DIR/"
fi

echo "Installing Standalone binaries to $BIN_DIR..."
install -m 755 "$SRC_DIR/DDSP Effect" "$BIN_DIR/DDSP Effect"
install -m 755 "$SRC_DIR/DDSP Synth" "$BIN_DIR/DDSP Synth"

echo "Installing bundled DDSP models to $MODELS_DIR..."
cp -f "$SRC_DIR/Models/"*.tflite "$MODELS_DIR/"
if [[ -f "$SRC_DIR/Models/LICENSE" ]]; then
  cp -f "$SRC_DIR/Models/LICENSE" "$MODELS_DIR/"
fi

echo "Done! Rescan plugins in your DAW to use DDSP Effect and DDSP Synth."
