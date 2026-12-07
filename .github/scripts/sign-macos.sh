#!/bin/sh
# SPDX-License-Identifier: MIT
# Signs the Mac apps. With a Developer ID Application certificate in the
# environment (MACOS_SIGNING_P12: the .p12 in base64, MACOS_SIGNING_PASSWORD,
# MACOS_SIGNING_IDENTITY: such as "Developer ID Application: Name (TEAMID)")
# they are signed for distribution with the hardened runtime. Without one
# they are signed ad hoc, as before, and Gatekeeper warns on first launch.
# Usage: sign-macos.sh ENTITLEMENTS APP...
set -eu
entitlements=$1
shift
if [ -z "${MACOS_SIGNING_P12:-}" ] || [ -z "${MACOS_SIGNING_IDENTITY:-}" ]; then
  for app in "$@"; do
    codesign --force --deep --sign - "$app"
    codesign --verify --deep "$app"
  done
  echo "No Developer ID certificate is configured: signed ad hoc"
  exit 0
fi
keychain="$RUNNER_TEMP/signing.keychain-db"
password=$(openssl rand -hex 24)
trap 'security delete-keychain "$keychain" 2>/dev/null || true; rm -f "$RUNNER_TEMP/signing.p12"' EXIT
security create-keychain -p "$password" "$keychain"
security set-keychain-settings -lut 3600 "$keychain"
security unlock-keychain -p "$password" "$keychain"
printf '%s' "$MACOS_SIGNING_P12" | base64 --decode > "$RUNNER_TEMP/signing.p12"
security import "$RUNNER_TEMP/signing.p12" -k "$keychain" -P "${MACOS_SIGNING_PASSWORD:-}" -T /usr/bin/codesign
rm -f "$RUNNER_TEMP/signing.p12"
security set-key-partition-list -S apple-tool:,apple: -s -k "$password" "$keychain" >/dev/null
# shellcheck disable=SC2046
security list-keychains -d user -s "$keychain" $(security list-keychains -d user | tr -d '"')
sign() {
  codesign --force --timestamp --options runtime --keychain "$keychain" --sign "$MACOS_SIGNING_IDENTITY" "$@"
}
for app in "$@"; do
  # Inside out: Qt's frameworks and plug-ins first, then the app with its
  # entitlements (the microphone and camera, for room calls).
  find "$app/Contents" -name '*.framework' -prune -print -o -name '*.dylib' -print | while IFS= read -r part; do
    sign "$part"
  done
  sign --entitlements "$entitlements" "$app"
  codesign --verify --deep --strict --verbose=2 "$app"
done
echo "Signed with $MACOS_SIGNING_IDENTITY"
