# Signing the macOS build

The macOS package is not signed by Apple yet, so users must run `xattr -d com.apple.quarantine shapeword`. The build workflow signs
and notarizes it as soon as these secrets exist (GitHub, Settings, Secrets and variables, Actions). Without them it leaves the step out. **The step has
never run: check the first signed package on a Mac before relying on it.**

It takes a membership of the Apple Developer Program ($99 a year) and a certificate of the kind "Developer ID Application".

| Secret | What it is |
|---|---|
| `MACOS_CERTIFICATE` | The certificate with its private key as a `.p12` file, in base64: `base64 -i certificate.p12` |
| `MACOS_CERTIFICATE_PASSWORD` | The password given when exporting it |
| `MACOS_NOTARY_KEY` | An App Store Connect API key (`.p8`, role Developer), its text |
| `MACOS_NOTARY_KEY_ID` | The key's ID |
| `MACOS_NOTARY_ISSUER` | The issuer ID shown above the list of keys |

A program that is not an app bundle cannot carry its notarization with it: macOS asks Apple for it the first time it is started, so that
start needs the internet.
