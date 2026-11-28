Ladyflock @VERSION@ is built on Ladybird's engine, from commit @COMMIT@ of this repository.

Ladyflock is an early alpha. Expect sites that don't work yet and missing features, and keep another browser around.

## Install

**macOS (Apple silicon, macOS 14.4 or newer):** download `ladyflock-@VERSION@-macOS-arm64.dmg`, open it and drag Ladyflock to Applications. This build isn't signed by Apple yet, so the first launch is blocked: open System Settings > Privacy & Security, scroll down to the message about Ladyflock and choose **Open Anyway**.

**Ubuntu, Debian and their relatives (24.04 or newer):** download the `.deb` for your machine (`amd64` or `arm64`) and run `sudo apt install ./ladyflock_@VERSION@-*.deb`.

**Fedora (44 or newer, x86_64):** download the `.rpm` and run `sudo dnf install ./ladyflock-@VERSION@-*.x86_64.rpm`.

**Any other Linux:** download the AppImage for your machine (`x86_64` or `aarch64`), make it executable with `chmod +x` and run it. AppImageUpdate can update it from the `.zsync` file beside it.

**Windows 10 or 11 (x86_64):** download and run `ladyflock-@VERSION@-Windows-x86_64-setup.exe`. It installs for your account only, without administrator rights. The installer isn't signed yet, so SmartScreen may warn about it: choose **More info**, then **Run anyway**.

## Updates

Ladyflock checks this repository's releases for updates and tells you when a newer version is out. It never asks Ladybird's servers. On macOS, Windows and with an AppImage, the notice links to the new release. Packages installed with apt or dnf update with the new package from the release.

## Uninstall

- **macOS:** drag Ladyflock from Applications to the Bin.
- **Debian or Ubuntu:** `sudo apt remove ladyflock`.
- **Fedora:** `sudo dnf remove ladyflock`.
- **AppImage:** delete the file.
- **Windows:** Settings > Apps > Installed apps > Ladyflock > Uninstall.

Uninstalling keeps your profile. For a clean start, also delete the `Ladyflock` folders in `~/Library/Application Support`, `~/Library/Preferences` and `~/Library/Caches` on macOS, in `~/.config`, `~/.local/share` and `~/.cache` on Linux, and in `%APPDATA%` and `%LOCALAPPDATA%` on Windows.

## Checking the downloads

`SHA256SUMS` lists the checksum of every file, and GitHub attests that each package was built by this repository's release workflow: `gh attestation verify <file> --repo Kayyo321/Ladyflock`.
