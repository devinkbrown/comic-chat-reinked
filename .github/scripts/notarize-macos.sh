#!/bin/sh
# SPDX-License-Identifier: MIT
# Has Apple notarize the disk image and staples the ticket to it, when the
# Apple account is configured (APPLE_ID, APPLE_TEAM_ID and APPLE_APP_PASSWORD,
# an app-specific password) and the apps were signed with a Developer ID.
# Usage: notarize-macos.sh DMG
set -eu
dmg=$1
if [ -z "${MACOS_SIGNING_P12:-}" ] || [ -z "${APPLE_ID:-}" ] || [ -z "${APPLE_TEAM_ID:-}" ] || [ -z "${APPLE_APP_PASSWORD:-}" ]; then
  echo "Notarization is not configured: skipped"
  exit 0
fi
xcrun notarytool submit "$dmg" --apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" --password "$APPLE_APP_PASSWORD" --wait
xcrun stapler staple "$dmg"
xcrun stapler validate "$dmg"
