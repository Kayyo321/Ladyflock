#!/usr/bin/env python3

# Adds a published Ladyflock release to releases.json, the feed that the in-app update check reads.
#
# Usage: update-feed.py --version 0.1.0 --published 2026-11-30T12:00:00Z --assets assets.json --checksums SHA256SUMS \
#            --feed releases.json
#
# assets.json is the asset list of the GitHub release, as the REST API returns it, and SHA256SUMS is the checksum file
# that the release workflow attached to the release. The feed is
# created if it does not exist yet, and an entry of the same version is replaced. Every file is a download from the
# GitHub release: Ladyflock has no package repositories yet, so DEB and RPM installs update from the download too.

import argparse
import json
import pathlib
import re
import sys

MINIMUM_MACOS_VERSION = "14.4"
KEPT_RELEASES = 20

# Each pattern names the platform and architecture of a download the way that the update check matches them. The
# architectures follow each format's own names: amd64 for Debian packages, x86_64 and aarch64 for RPM and AppImage.
DOWNLOADS = [
    (re.compile(r"^ladyflock-(?P<version>[0-9.]+)-source\.tar\.xz$"), "source"),
    (re.compile(r"^ladyflock-(?P<version>[0-9.]+)-macOS-(?P<arch>arm64|x86_64)\.dmg$"), "macOS"),
    (re.compile(r"^ladyflock_(?P<version>[0-9.]+)-[^_]+_(?P<arch>amd64|arm64)\.deb$"), "Linux"),
    (re.compile(r"^ladyflock-(?P<version>[0-9.]+)-[^-]+\.(?P<arch>x86_64|aarch64)\.rpm$"), "Linux"),
    (re.compile(r"^ladyflock-(?P<version>[0-9.]+)-Linux-(?P<arch>x86_64|aarch64)\.AppImage$"), "Linux"),
    (re.compile(r"^ladyflock-(?P<version>[0-9.]+)-Windows-(?P<arch>x86_64|arm64)-setup\.exe$"), "Windows"),
]


def classify(asset: dict, version: str, checksums: dict[str, str]) -> dict | None:
    name = asset["name"]
    for pattern, platform in DOWNLOADS:
        match = pattern.match(name)
        if not match or match.group("version") != version:
            continue
        download = {"platform": platform, "name": name}
        if match.groupdict().get("arch"):
            download["architecture"] = match.group("arch")
        if platform == "macOS":
            download["minimum_macos_version"] = MINIMUM_MACOS_VERSION
        url = asset.get("browser_download_url") or asset.get("url")
        if not url:
            raise SystemExit(f"error: {name} has no download address")
        download["url"] = url
        if asset.get("size") is not None:
            download["size"] = asset["size"]
        digest = asset.get("digest") or ""
        sha256 = checksums.get(name) or (digest.removeprefix("sha256:") if digest.startswith("sha256:") else "")
        if not sha256:
            raise SystemExit(f"error: {name} has no SHA-256 checksum")
        download["sha256"] = sha256
        return download


def read_checksums(path: pathlib.Path | None) -> dict[str, str]:
    checksums = {}
    if path is None:
        return checksums
    for line in path.read_text().splitlines():
        if not line.strip():
            continue
        checksum, _, name = line.partition("  ")
        if not re.fullmatch(r"[0-9a-f]{64}", checksum) or not name:
            raise SystemExit(f"error: {path} has a line that is not a SHA-256 checksum and a file name: {line}")
        checksums[name.lstrip("*")] = checksum
    return checksums
    return None


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", required=True)
    parser.add_argument("--published", required=True, help="when the release was published, as 2026-11-30T12:00:00Z")
    parser.add_argument("--assets", required=True, type=pathlib.Path)
    parser.add_argument("--checksums", type=pathlib.Path)
    parser.add_argument("--feed", required=True, type=pathlib.Path)
    parser.add_argument("--notes-url", default="")
    parser.add_argument("--engine", default="", help="the Ladybird engine the release was built from")
    args = parser.parse_args()

    if not re.fullmatch(r"[0-9]+(\.[0-9]+)*", args.version):
        print(f"error: {args.version} is not a version of dot-separated numbers", file=sys.stderr)
        return 1
    if not re.fullmatch(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z", args.published):
        print(f"error: {args.published} is not a UTC time like 2026-11-30T12:00:00Z", file=sys.stderr)
        return 1

    assets = json.loads(args.assets.read_text())
    if isinstance(assets, dict):
        assets = assets.get("assets", [])
    checksums = read_checksums(args.checksums)
    downloads = [download for asset in assets if (download := classify(asset, args.version, checksums))]
    platforms = {download["platform"] for download in downloads}
    missing = {"source", "macOS", "Linux", "Windows"} - platforms
    if missing:
        print(f"error: the release has no download for {', '.join(sorted(missing))}", file=sys.stderr)
        return 1

    feed = {"format": 1, "releases": []}
    if args.feed.exists():
        feed = json.loads(args.feed.read_text())
        if feed.get("format") != 1 or not isinstance(feed.get("releases"), list):
            print(f"error: {args.feed} is not a releases.json of format 1", file=sys.stderr)
            return 1

    release = {"version": args.version, "published": args.published, "downloads": downloads}
    if args.notes_url:
        release["notes"] = args.notes_url
    if args.engine:
        release["engine"] = args.engine

    def version_key(entry: dict) -> list[int]:
        return [int(part) for part in str(entry.get("version", "0")).split(".") if part.isdigit()]

    releases = [entry for entry in feed["releases"] if entry.get("version") != args.version]
    releases.append(release)
    releases.sort(key=version_key, reverse=True)
    feed["releases"] = releases[:KEPT_RELEASES]

    args.feed.parent.mkdir(parents=True, exist_ok=True)
    args.feed.write_text(json.dumps(feed, indent=2) + "\n")
    print(f"Added Ladyflock {args.version} with {len(downloads)} downloads to {args.feed}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
