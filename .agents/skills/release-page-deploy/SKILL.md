---
name: release-page-deploy
description: >-
  Use this skill when updating, checking, or deploying the Comic Chat: Reinked release web page
  at https://eshmaki.me/cchat/.
---

# Release Page Deployment

The public Comic Chat: Reinked release page is hosted at `https://eshmaki.me/cchat/` (Alpine Linux, nginx).

## Locations

- **Local copy:** `/Users/devinbrown/.gemini/antigravity/scratch/cchat-site` (kept outside the `comic-chat-reinked` git repo).
  - `public/` — served web root (`index.html`, `style.css`, `img/`).
  - `ops/nginx/cchat.conf` — nginx snippet included from `/etc/nginx/nginx.conf`.
- **Server:** `ssh kain@eshmaki.me` (key auth configured on this Mac; passwordless `sudo`).
- **Remote path:** `/home/kain/cchat-site/`.

## Policies & Workflow

- **Downloads:** Only link release binaries built by GitHub Actions from the tagged commit on `devinkbrown/comic-chat-reinked`, verified with `SHA256SUMS.txt`.
- **Deploy static updates:**
  ```sh
  rsync -avz /Users/devinbrown/.gemini/antigravity/scratch/cchat-site/public/ kain@eshmaki.me:/home/kain/cchat-site/public/
  ```
- **Verify nginx config** (only if `ops/nginx/cchat.conf` changed):
  ```sh
  ssh kain@eshmaki.me "sudo nginx -t && sudo nginx -s reload"
  ```
