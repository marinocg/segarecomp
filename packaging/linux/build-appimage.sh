#!/usr/bin/env bash
# Wraps the staged Linux package (the directory the .tar.gz holds) into one AppImage, without changing it.
#   usage: build-appimage.sh <package-dir> <output.AppImage> <work-dir>
# The tool and the runtime are pinned by SHA-256. The runtime is static: the player's system needs no libfuse2.
set -euo pipefail
package=$(cd "$1" && pwd)
output=$(mkdir -p "$(dirname "$2")" && cd "$(dirname "$2")" && pwd)/$(basename "$2")
work=$(mkdir -p "$3" && cd "$3" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)

fetch() {  # <url> <file> <sha256>
  curl -fsSL -o "$work/$2" "$1"
  echo "$3  $work/$2" | sha256sum -c -
}
fetch https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage appimagetool \
  ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
fetch https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 runtime-x86_64 \
  2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
chmod +x "$work/appimagetool"

appdir="$work/AppDir"
rm -rf "$appdir"
mkdir -p "$appdir/usr/lib" "$appdir/usr/share/applications" "$appdir/usr/share/icons/hicolor/256x256/apps"
cp -a "$package" "$appdir/usr/lib/segarecomp"
cp "$here/segarecomp.desktop" "$appdir/segarecomp.desktop"
cp "$here/segarecomp.desktop" "$appdir/usr/share/applications/segarecomp.desktop"
icon="$repo/apps/segarecomp-launcher/assets/icons/Segarecomp-256.png"
cp "$icon" "$appdir/segarecomp.png"
cp "$icon" "$appdir/usr/share/icons/hicolor/256x256/apps/segarecomp.png"
ln -s segarecomp.png "$appdir/.DirIcon"
cat > "$appdir/AppRun" <<'RUN'
#!/bin/sh
exec "$APPDIR/usr/lib/segarecomp/Segarecomp" "$@"
RUN
chmod +x "$appdir/AppRun"

# APPIMAGE_EXTRACT_AND_RUN: build machines often have no FUSE.
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$work/appimagetool" --no-appstream --runtime-file "$work/runtime-x86_64" "$appdir" "$output"
chmod +x "$output"
