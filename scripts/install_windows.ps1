# Installs DDSP-VST VST3 and CLAP plugins, Standalone executables, and bundled models on Windows.
$ErrorActionPreference = "Stop"

$SrcDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Vst3Dir = Join-Path $env:LOCALAPPDATA "Programs\Common\VST3"
$ClapDir = Join-Path $env:LOCALAPPDATA "Programs\Common\CLAP"
$AppDir = Join-Path $env:LOCALAPPDATA "Programs\DDSP-VST"
$ModelsDir = Join-Path $env:APPDATA "Magenta\DDSP\Models"

New-Item -ItemType Directory -Force -Path $Vst3Dir, $ClapDir, $AppDir, $ModelsDir | Out-Null

Write-Host "Installing VST3 plugins to $Vst3Dir..."
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $Vst3Dir "DDSP Effect.vst3")
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $Vst3Dir "DDSP Synth.vst3")
Copy-Item -Recurse -Force (Join-Path $SrcDir "DDSP Effect.vst3") $Vst3Dir
Copy-Item -Recurse -Force (Join-Path $SrcDir "DDSP Synth.vst3") $Vst3Dir

if (Test-Path (Join-Path $SrcDir "DDSP Effect.clap")) {
  Write-Host "Installing CLAP plugins to $ClapDir..."
  Copy-Item -Force (Join-Path $SrcDir "DDSP Effect.clap") $ClapDir
  Copy-Item -Force (Join-Path $SrcDir "DDSP Synth.clap") $ClapDir
}

Write-Host "Installing Standalone executables to $AppDir..."
Copy-Item -Force (Join-Path $SrcDir "DDSP Effect.exe") $AppDir
Copy-Item -Force (Join-Path $SrcDir "DDSP Synth.exe") $AppDir

Write-Host "Installing bundled DDSP models to $ModelsDir..."
Copy-Item -Force (Join-Path $SrcDir "Models\*.tflite") $ModelsDir
if (Test-Path (Join-Path $SrcDir "Models\LICENSE")) {
  Copy-Item -Force (Join-Path $SrcDir "Models\LICENSE") $ModelsDir
}

Write-Host "Done! Rescan VST3 plugins in your DAW (ensure $Vst3Dir is in your VST3 paths, or copy the .vst3 folders to C:\Program Files\Common Files\VST3)."
