#!/bin/sh
# Build and test the portable clients inside the FreeBSD VM. Builds go to
# /tmp so copying the workspace back to the runner stays small.
set -eux
archive=zig-x86_64-freebsd-0.17.0.tar.xz
fetch -o "/tmp/$archive" "https://ziglang.org/download/0.17.0/$archive"
test "$(sha256 -q "/tmp/$archive")" = 'a314f1cc92d098bd39caf9e5607a0de2a8fd0d00064776cb3fd5b3bee38a67c9'
tar -C /tmp -xf "/tmp/$archive"
export PATH="/tmp/zig-x86_64-freebsd-0.17.0:$PATH"
cmake -G Ninja -S clients/portable -B /tmp/portable-freebsd -DCMAKE_CXX_COMPILER=clang++
cmake --build /tmp/portable-freebsd --parallel 2
cmake --build /tmp/portable-freebsd --target comic-chat-portable qt_irc_test onyx_call_test --parallel 2
QT_QPA_PLATFORM=offscreen ctest --test-dir /tmp/portable-freebsd --output-on-failure -E '^onyx_vault$'
dbus-uuidgen --ensure
sh .github/scripts/test-secret-service.sh /tmp/portable-freebsd/onyx_vault_test

meson setup /tmp/portable-meson clients/portable -Dqt6_app=enabled
meson compile -C /tmp/portable-meson -j 2
meson compile -C /tmp/portable-meson -j 2 qt_irc_test onyx_call_test
QT_QPA_PLATFORM=offscreen meson test -C /tmp/portable-meson --print-errorlogs --no-suite keyring
