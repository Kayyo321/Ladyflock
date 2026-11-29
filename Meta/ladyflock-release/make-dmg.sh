#!/usr/bin/env bash

# Packs an installed Ladyflock.app into a disk image that opens to the app beside a link to /Applications.
#
# Usage: make-dmg.sh APP_BUNDLE VERSION ARCHITECTURE OUTPUT_DIRECTORY

set -euo pipefail

if [ "$#" -ne 4 ]; then
    echo "Usage: $0 APP_BUNDLE VERSION ARCHITECTURE OUTPUT_DIRECTORY" >&2
    exit 1
fi

app_bundle=$1
version=$2
architecture=$3
output_directory=$4

if [ ! -d "$app_bundle/Contents/MacOS" ]; then
    echo "$app_bundle is not an app bundle" >&2
    exit 1
fi

mkdir -p "$output_directory"
staging=$(mktemp -d)
trap 'rm -rf "$staging"' EXIT

# ditto keeps the bundle's symbolic links, extended attributes and ad-hoc signature as they are.
ditto "$app_bundle" "$staging/Ladyflock.app"
ln -s /Applications "$staging/Applications"

image="$output_directory/ladyflock-${version}-macOS-${architecture}.dmg"
rm -f "$image"
hdiutil create -volname "Ladyflock ${version}" -srcfolder "$staging" -fs HFS+ -format UDZO -imagekey zlib-level=9 \
    -ov "$image"
hdiutil verify "$image"
echo "Created $image"
