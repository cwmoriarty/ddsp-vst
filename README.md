<div align="center">
    <img src="https://storage.googleapis.com/ddsp/github_images/ddsp_logo.png" width="200px" alt="logo"></img>
</div>

# DDSP-VST

![Build](https://github.com/cwmoriarty/ddsp-vst/actions/workflows/build_and_test.yaml/badge.svg)
![Format](https://github.com/cwmoriarty/ddsp-vst/actions/workflows/format.yaml/badge.svg)

Audio plugins (**VST3**, **AU**, **CLAP**, **LV2**) and Standalone apps for **DDSP Effect** and **DDSP Synth**, built with [JUCE 8](https://juce.com/), TensorFlow Lite (XNNPACK), and [DDSP](https://github.com/magenta/ddsp).

<div align="center">
    <img width="400" alt="DDSP Effect" src="https://user-images.githubusercontent.com/7446124/167872854-ba8ddf52-e27f-4563-8d92-8e2da87573d4.png">
    <img width="400" alt="DDSP Synth" src="https://user-images.githubusercontent.com/7446124/167882854-4d15a746-1d01-4634-877e-afe4f90710f2.png">
</div>

## Features

- **11 Shared Instrument Models**: Flute, Violin, Trumpet, Saxophone, Bassoon, Clarinet, Melodica, Sitar, Trombone, Tuba, and Vowels loaded from a shared `Models/` folder, plus custom `.tflite` model support.
- **Dual-Model Timbre Morphing**: Select a secondary instrument model (`->`) and blend timbres in real time with the `Morph` control on both `DDSP Effect` and `DDSP Synth`.
- **DDSP Effect**: Real-time audio timbre transfer with latency-compensated `Dry / Wet` mix, dual-mono stereo `Width`, input noise `Gate`, scale `Pitch Snap` (`Chromatic`, `Major`, `Minor`, `Pentatonic`), reverb, and a soft-knee output safety limiter.
- **DDSP Synth**: 6-voice polyphonic synthesis with stereo voice `Spread`, mono legato mode (`Voices = 1`), `Glide` portamento, sustain pedal (`CC64`), `CC1` vibrato, `CC11`/`CC2` expression/breath, MPE per-note pitch bend, pressure, and `CC74` timbre slide, and 20 ms latency.
- **Preset Manager**: Built-in factory presets and user `.ddsppreset` save/load/delete (including Model B morph pairs), exposed to DAW program selectors.
- **Modern Formats**: Universal macOS (`arm64` + `x86_64`, Developer ID signed & Apple-notarized), Windows `x86_64`, and Linux `x86_64` across VST3, AU (macOS), CLAP, LV2 (Linux), and Standalone.

## Installation

Download the latest release from [GitHub Releases](https://github.com/cwmoriarty/ddsp-vst/releases/latest):

- **macOS (Universal)**: Open `DDSP-VST-<version>-macos-universal.dmg` (or unzip `.zip`) and run `Install DDSP-VST.command` to install AU, VST3, CLAP, Standalone apps, and shared models.
- **Windows (`x86_64`)**: Extract the `.zip` and run `install.ps1` in PowerShell to install VST3, CLAP, Standalone `.exe`, and shared models.
- **Linux (`x86_64`)**: Extract the `.zip` and run `./install.sh` to install VST3, LV2, CLAP, Standalone binaries, and shared models.

Rescan plugins in your DAW after installing.

## Building from Source

### Prerequisites

- CMake 3.22 or newer
- **macOS**: Xcode Command Line Tools + Ninja (`brew install ninja`)
- **Windows**: Visual Studio 2022 + Git Bash
- **Linux**: Ninja + JUCE dependencies (`libasound2-dev`, `libfreetype-dev`, `libgtk-3-dev`, X11 dev libs)

### Steps

```bash
git clone --recursive https://github.com/cwmoriarty/ddsp-vst.git
cd ddsp-vst
./repo-init.sh

cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

To force a specific TFLite inference delegate at runtime, set `DDSP_TFLITE_DELEGATE` to `xnnpack_fp16`, `xnnpack_fp32`, or `cpu`.

See [docs/RELEASING.md](docs/RELEASING.md) for automated release and macOS signing/notarization instructions, and [docs/getting-started.md](docs/getting-started.md) for usage tips.

## Disclaimer

This is an independent maintained fork of Google Magenta's `ddsp-vst` and is not an official Google product.
