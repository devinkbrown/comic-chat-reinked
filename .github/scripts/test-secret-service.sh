#!/bin/sh
# Exercise enrollment and recovery against a disposable, unlocked Secret Service.
set -eu
vault_dir=$(mktemp -d)
trap 'rm -rf "$vault_dir"' EXIT
mkdir -m 700 "$vault_dir/home" "$vault_dir/runtime"
env HOME="$vault_dir/home" XDG_RUNTIME_DIR="$vault_dir/runtime" \
    XDG_DATA_HOME="$vault_dir/home/.local/share" XDG_CONFIG_HOME="$vault_dir/home/.config" \
    dbus-run-session -- sh -eu -c '
        printf %s ci-fixture | gnome-keyring-daemon --unlock --components=secrets >/dev/null
        gnome-keyring-daemon --start --components=secrets >/dev/null
        "$1" --require-vault
    ' sh "$1"
