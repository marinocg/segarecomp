#!/usr/bin/env bash
# An AppImage is mounted at a new path on every start: a game installed through one path must be reused and must run through another.
#   usage: appimage_relocation_test.sh <output.AppImage> <empty-work-dir>
set -euo pipefail
image=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mkdir -p "$2" && cd "$2" && pwd)
cd "$work"
"$image" --appimage-extract > /dev/null
mkdir home
# The synthetic cartridge of smoke_test.py: a 12-byte program of this project's own.
printf '\000\377\000\004\000\000\000\010\160\000\116\160' > t.md
start() {  # <mount directory> <arguments...>
  local mount=$work/$1; shift
  env -i PATH= HOME="$work/home" SEGARECOMP_CACHE_DIR="$work/cache" APPIMAGE="$image" APPDIR="$mount" \
    SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SEGARECOMP_VIEWER_NO_STOP_SCREEN=1 /usr/bin/timeout 600 "$mount/AppRun" "$@"
}
mv squashfs-root mount-a
start mount-a --build "$work/t.md" | tee first.log
grep -q '^cache=miss' first.log
mv mount-a mount-b
start mount-b --build "$work/t.md" --run | tee second.log
grep -q '^cache=hit' second.log
grep -q '^run=exited code=0' second.log
echo "appimage relocation: ok"
