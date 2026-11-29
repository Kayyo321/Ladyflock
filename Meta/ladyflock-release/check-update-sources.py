#!/usr/bin/env python3

# The release gate: fails if a Ladyflock build would ask Ladybird's servers for updates, or trust Ladybird's updates.
#
# Usage: check-update-sources.py DIRECTORY...
#
# It reads every file below the directories as bytes, so run it on installed trees or unpacked packages, where the
# binaries are not compressed. Links to ladybird.org that are not update sources, such as the credits on about:version,
# are allowed.

import pathlib
import re
import sys

FORBIDDEN = [
    (re.compile(rb"download\.ladybird\.org", re.IGNORECASE), "Ladybird's download server"),
    (re.compile(rb"ladybird\.org/[^\s\"'<>\x00]*(releases\.json|appcast)", re.IGNORECASE), "a Ladybird update feed"),
    (re.compile(re.escape(b"30mib/1Ke84cNc8KkKajhTkCP9Zu3iZRgophONX53Ik=")), "Ladybird's Sparkle signing key"),
]

SUFEED = re.compile(rb"<key>SUFeedURL</key>\s*<string>([^<]*)</string>")


def check(directory: pathlib.Path) -> list[str]:
    problems = []
    files = [path for path in directory.rglob("*") if path.is_file() and not path.is_symlink()]
    if not files:
        problems.append(f"{directory} holds no files to check")
    for path in files:
        data = path.read_bytes()
        for pattern, what in FORBIDDEN:
            if pattern.search(data):
                problems.append(f"{path} refers to {what}")
        if path.name == "Info.plist":
            for feed in SUFEED.findall(data):
                if b"ladybird.org" in feed.lower():
                    problems.append(f"{path} sets SUFeedURL to {feed.decode(errors='replace')}")
    return problems


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} DIRECTORY...", file=sys.stderr)
        return 2
    problems = []
    for argument in sys.argv[1:]:
        directory = pathlib.Path(argument)
        if not directory.is_dir():
            problems.append(f"{directory} is not a directory")
            continue
        problems.extend(check(directory))
    for problem in problems:
        print(f"error: {problem}", file=sys.stderr)
    if problems:
        return 1
    print("No Ladybird update sources found in " + ", ".join(sys.argv[1:]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
