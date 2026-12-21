#!/bin/sh
# Build and test the portable clients inside the FreeBSD VM. Builds go to
# /tmp so copying the workspace back to the runner stays small.
set -eux
archive=zig-x86_64-freebsd-0.17.0.tar.xz
fetch -o "/tmp/$archive" "https://ziglang.org/download/0.17.0/$archive"
test "$(sha256 -q "/tmp/$archive")" = 'a314f1cc92d098bd39caf9e5607a0de2a8fd0d00064776cb3fd5b3bee38a67c9'
tar -C /tmp -xf "/tmp/$archive"
export PATH="/tmp/zig-x86_64-freebsd-0.17.0:$PATH"
cmake -G Ninja -S clients/portable -B /tmp/portable-freebsd -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
cmake --build /tmp/portable-freebsd --parallel 2
cmake --build /tmp/portable-freebsd --target comic-chat-portable qt_irc_test onyx_call_test --parallel 2
QT_QPA_PLATFORM=offscreen ctest --test-dir /tmp/portable-freebsd --output-on-failure -E '^onyx_vault$'
dbus-uuidgen --ensure
sh .github/scripts/test-secret-service.sh /tmp/portable-freebsd/onyx_vault_test

# Package the FreeBSD release tarball (GTK 4 and Qt 6 clients + art bundle).
rm -rf /tmp/freebsd-stage /tmp/freebsd-pkg out/freebsd-dist
mkdir -p /tmp/freebsd-stage/usr/local /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64 out/freebsd-dist
cmake --install /tmp/portable-freebsd --prefix /tmp/freebsd-stage/usr/local
strip --strip-unneeded /tmp/freebsd-stage/usr/local/bin/comic-chat-gtk /tmp/freebsd-stage/usr/local/bin/comic-chat-portable
mkdir -p /tmp/freebsd-stage/usr/local/share/doc/comic-chat-reinked
cp LICENSE /tmp/freebsd-stage/usr/local/share/doc/comic-chat-reinked/LICENSE
cp docs/RELEASE-NOTES.md /tmp/freebsd-stage/usr/local/share/doc/comic-chat-reinked/RELEASE-NOTES.md
cp -R /tmp/freebsd-stage/usr/local/bin /tmp/freebsd-stage/usr/local/share /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64/
cp LICENSE /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64/LICENSE
cat > /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64/README.txt <<'EOF'
Comic Chat: Reinked 3.0 (FreeBSD 15 amd64)

This archive includes both FreeBSD clients:
  - bin/comic-chat-gtk       Native GTK 4 interface
  - bin/comic-chat-portable  Qt 6 interface

Install runtime libraries with:
  sudo pkg install gtk4 qt6-base qt6-multimedia libjxl libsecret dejavu

Run directly from this folder (the art bundle is found automatically in
../share/comic-chat/comic-chat-art.rcc), or install with:
  ./install.sh                # installs into ~/.local
  sudo ./install.sh --system  # installs into /usr/local

Source & docs: https://github.com/devinkbrown/comic-chat-reinked
EOF
cat > /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64/install.sh <<'EOF'
#!/bin/sh
set -eu
PREFIX="${HOME}/.local"
if [ "${1:-}" = "--system" ]; then
  PREFIX="/usr/local"
fi
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
mkdir -p "$PREFIX/bin" "$PREFIX/share"
cp -R "$HERE/bin/." "$PREFIX/bin/"
cp -R "$HERE/share/." "$PREFIX/share/"
chmod 755 "$PREFIX/bin/comic-chat-gtk" "$PREFIX/bin/comic-chat-portable"
echo "Installed Comic Chat: Reinked to $PREFIX"
echo "Run: $PREFIX/bin/comic-chat-gtk   or   $PREFIX/bin/comic-chat-portable"
EOF
chmod 755 /tmp/freebsd-pkg/ComicChat-Reinked-FreeBSD-amd64/install.sh
tar -C /tmp/freebsd-pkg -czf out/freebsd-dist/ComicChat-Reinked-FreeBSD-amd64.tar.gz ComicChat-Reinked-FreeBSD-amd64
tar -tzf out/freebsd-dist/ComicChat-Reinked-FreeBSD-amd64.tar.gz | grep -E 'bin/comic-chat-(gtk|portable)$'
tar -tzf out/freebsd-dist/ComicChat-Reinked-FreeBSD-amd64.tar.gz | grep 'share/comic-chat/comic-chat-art.rcc'
ls -lh out/freebsd-dist/

meson setup /tmp/portable-meson clients/portable -Dqt6_app=enabled
meson compile -C /tmp/portable-meson -j 2
meson compile -C /tmp/portable-meson -j 2 qt_irc_test onyx_call_test
QT_QPA_PLATFORM=offscreen meson test -C /tmp/portable-meson --print-errorlogs --no-suite keyring
