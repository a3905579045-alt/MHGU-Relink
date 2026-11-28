#!/bin/sh
# Build the NRO and package it as a normal Forge mod folder:
#   mods/MHGU Encyclopedia/romfs/nativeNX/plugins/encyclopedia.nro
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)
DIST=${DIST:-$ROOT/dist}
MOD="MHGU Encyclopedia"
STAGE="$HERE/build/mod/$MOD"

"$HERE/build.sh"
rm -rf "$STAGE"
mkdir -p "$STAGE/romfs/nativeNX/plugins"
cp "$HERE/build/encyclopedia.nro" "$STAGE/romfs/nativeNX/plugins/"
cp "$HERE/README.md" "$STAGE/README.md"
cp "$ROOT/LICENSE" "$STAGE/LICENSE-MHGU-Relink.txt"
mkdir -p "$DIST"
rm -f "$DIST/MHGU-Encyclopedia-Forge-Plugin.zip"
(cd "$HERE/build/mod" && zip -qr "$DIST/MHGU-Encyclopedia-Forge-Plugin.zip" "$MOD")
sha256sum "$DIST/MHGU-Encyclopedia-Forge-Plugin.zip"
echo "mod packaged: $DIST/MHGU-Encyclopedia-Forge-Plugin.zip"
