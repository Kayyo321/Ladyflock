#!/usr/bin/env bash

# Re-seal an installed Ladyflock.app with an ad-hoc signature.
#
# The build signs every executable, but installing strips them and rewrites their library paths, which leaves each
# signature describing bytes that are no longer there. macOS then refuses to open the app and calls it damaged.
# So sign again once everything is in place: the libraries and plug-ins first, then each helper with its own
# entitlements, then the bundle itself, and check the result.
#
# Usage: sign-macos-app.sh <path to Ladyflock.app> <directory of .release.entitlements files>

set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 <path to Ladyflock.app> <entitlements directory>" >&2
    exit 1
fi

app=$1
entitlements_directory=$2
contents="$app/Contents"
main_executable=$(/usr/libexec/PlistBuddy -c "Print :CFBundleExecutable" "$contents/Info.plist")

work_directory=$(mktemp -d)
trap 'rm -rf "$work_directory"' EXIT

is_mach_o() {
    file -b "$1" | grep -q 'Mach-O'
}

# Libraries and Qt plug-ins.
for directory in "$contents/lib" "$contents/PlugIns" "$contents/Frameworks"; do
    [ -d "$directory" ] || continue
    while IFS= read -r -d '' file; do
        if is_mach_o "$file"; then
            codesign --force --sign - "$file"
        fi
    done < <(find "$directory" -type f -print0)
done

# Helper processes. They run with the hardened runtime, as the build signs them, and ad-hoc signed libraries have no
# team to match, so they also need library validation turned off to load the libraries above.
for helper in "$contents/MacOS/"*; do
    name=$(basename "$helper")
    if [ "$name" = "$main_executable" ] || [ -L "$helper" ] || ! is_mach_o "$helper"; then
        continue
    fi

    entitlements="$work_directory/$name.entitlements"
    if [ -f "$entitlements_directory/$name.release.entitlements" ]; then
        cp "$entitlements_directory/$name.release.entitlements" "$entitlements"
    else
        printf '%s\n' '<?xml version="1.0" encoding="UTF-8"?>' \
            '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
            '<plist version="1.0"><dict/></plist>' >"$entitlements"
    fi
    # PlistBuddy, since plutil would read the dots in the key as a path.
    /usr/libexec/PlistBuddy -c "Delete :com.apple.security.cs.disable-library-validation" "$entitlements" \
        >/dev/null 2>&1 || true
    /usr/libexec/PlistBuddy -c "Add :com.apple.security.cs.disable-library-validation bool true" "$entitlements"

    codesign --force --sign - --entitlements "$entitlements" --options runtime "$helper"
done

# The bundle, which signs the main executable and seals the resources and everything signed above.
codesign --force --sign - --entitlements "$entitlements_directory/Ladyflock.release.entitlements" "$app"

codesign --verify --deep --strict --verbose=2 "$app"
