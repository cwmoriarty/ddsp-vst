#!/usr/bin/env bash
# Installs DDSP-VST plugins (AU, VST3, CLAP), Standalone apps, and shared bundled models on macOS.
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"
VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
CLAP_DIR="$HOME/Library/Audio/Plug-Ins/CLAP"
MODELS_DIR="$HOME/Library/Application Support/Magenta/DDSP/Models"
APP_DIR="/Applications"
if [[ ! -w "$APP_DIR" ]]; then
  APP_DIR="$HOME/Applications"
fi

mkdir -p "$AU_DIR" "$VST3_DIR" "$CLAP_DIR" "$MODELS_DIR" "$APP_DIR"

echo "Installing AU plugins to $AU_DIR..."
rm -rf "$AU_DIR/DDSP Effect.component" "$AU_DIR/DDSP Synth.component"
ditto "$SRC_DIR/DDSP Effect.component" "$AU_DIR/DDSP Effect.component"
ditto "$SRC_DIR/DDSP Synth.component" "$AU_DIR/DDSP Synth.component"

echo "Installing VST3 plugins to $VST3_DIR..."
rm -rf "$VST3_DIR/DDSP Effect.vst3" "$VST3_DIR/DDSP Synth.vst3"
ditto "$SRC_DIR/DDSP Effect.vst3" "$VST3_DIR/DDSP Effect.vst3"
ditto "$SRC_DIR/DDSP Synth.vst3" "$VST3_DIR/DDSP Synth.vst3"

if [[ -d "$SRC_DIR/DDSP Effect.clap" ]]; then
  echo "Installing CLAP plugins to $CLAP_DIR..."
  rm -rf "$CLAP_DIR/DDSP Effect.clap" "$CLAP_DIR/DDSP Synth.clap"
  ditto "$SRC_DIR/DDSP Effect.clap" "$CLAP_DIR/DDSP Effect.clap"
  ditto "$SRC_DIR/DDSP Synth.clap" "$CLAP_DIR/DDSP Synth.clap"
fi

echo "Installing Standalone apps to $APP_DIR..."
rm -rf "$APP_DIR/DDSP Effect.app" "$APP_DIR/DDSP Synth.app"
ditto "$SRC_DIR/DDSP Effect.app" "$APP_DIR/DDSP Effect.app"
ditto "$SRC_DIR/DDSP Synth.app" "$APP_DIR/DDSP Synth.app"

echo "Installing bundled DDSP models to $MODELS_DIR..."
cp -f "$SRC_DIR/Models/"*.tflite "$MODELS_DIR/"
if [[ -f "$SRC_DIR/Models/LICENSE" ]]; then
  cp -f "$SRC_DIR/Models/LICENSE" "$MODELS_DIR/"
fi

echo "Done! Restart your DAW to scan the updated DDSP Effect and DDSP Synth plugins."
