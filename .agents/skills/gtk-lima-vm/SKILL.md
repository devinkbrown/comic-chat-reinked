---
name: gtk-lima-vm
description: >-
  Use this skill when building, testing, or pulling Comic Chat: Reinked for Linux/GTK 4 inside
  the comic-gtk Lima VM.
---

# GTK 4 Builds in Lima VM (`comic-gtk`)

A Linux working copy for the GTK 4 client (`comic-chat-gtk`) lives inside the `comic-gtk` Lima VM.

## Paths Inside VM

- **Shell:** `limactl shell comic-gtk`
- **Git checkout:** `~/m` (shallow checkout tracking `origin/main` over HTTPS; `/home/devinbrown.guest/m`)
- **Meson build directory:** `~/m/bmeson`
- *(Note: `~/src` in the VM is an older non-git copy; do not use it.)*

## Common Commands

- **Check status / latest commit:**
  ```sh
  limactl shell comic-gtk git --no-pager -C /home/devinbrown.guest/m status -sb
  limactl shell comic-gtk git --no-pager -C /home/devinbrown.guest/m log -n 5 --oneline
  ```
- **Pull changes:**
  ```sh
  limactl shell comic-gtk git -C /home/devinbrown.guest/m pull --depth 1 origin main
  ```
  *Note:* HTTPS fetches in the VM occasionally fail with GnuTLS recv error `-9`. Retry with `--depth 1` if it happens.
- **Zig location in VM:** `~/x2/tools/zig-aarch64-macos-...` is macOS-only; verify Linux Zig `0.17.0` is available before rebuilding ArmorTLS in the VM.
