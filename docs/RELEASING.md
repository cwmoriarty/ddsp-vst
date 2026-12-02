# Releasing DDSP-VST

## Automated GitHub Actions Releases

Pushing a version tag (`v*`) or triggering the **Release** workflow manually builds all platforms, runs unit tests, `pluginval` (strictness level 5), and `clap-validator`, assembles a Universal (`arm64` + `x86_64`) macOS release, generates `SHA256SUMS.txt`, and publishes a GitHub Release.

```bash
git tag v1.4.0
git push origin v1.4.0
```

### Configuring macOS Signing & Apple Notarization Secrets

Add these repository secrets (`Settings → Secrets and variables → Actions`) to enable automated Developer ID signing and Apple notarization:

| Secret | Description |
| --- | --- |
| `MACOS_CERTIFICATE_P12` | Base64-encoded `.p12` containing your Developer ID Application certificate and private key (`base64 -i devid.p12 \| pbcopy`) |
| `MACOS_CERTIFICATE_PASSWORD` | Export password for the `.p12` archive |
| `MACOS_DEVELOPER_ID` | Signing identity string (e.g. `Developer ID Application: Your Name (TEAMID)`) |
| `APPLE_ID` | Apple ID email used for notarization |
| `APPLE_TEAM_ID` | 10-character Apple Developer Team ID |
| `APPLE_APP_SPECIFIC_PASSWORD` | App-specific password generated at [appleid.apple.com](https://appleid.apple.com) |

If the signing secrets are not set, the workflow logs a warning and packages unsigned Universal macOS artifacts instead of failing.

## Local Universal macOS Signing & Notarization

```bash
SIGN_IDENTITY="Developer ID Application: ..." \
  ./scripts/assemble_macos_universal.sh \
  DDSP-VST-macos-arm64 \
  DDSP-VST-macos-x86_64 \
  DDSP-VST-1.4.0-macos-universal

SIGN_IDENTITY="Developer ID Application: ..." \
NOTARY_PROFILE="your-notarytool-profile" \
STAPLE_BUNDLES=1 \
  ./scripts/package_macos_dmg.sh \
  DDSP-VST-1.4.0-macos-universal \
  DDSP-VST-1.4.0-macos-universal.dmg \
  "DDSP-VST 1.4.0"
```
