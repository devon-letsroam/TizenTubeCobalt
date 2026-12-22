#!/usr/bin/env python3
"""Compare upstream sources without changing either Android app."""
import argparse
import difflib
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ARC = "ysosrs123/NuvioTV-Fork"
PIN = "d1d3f95d96ea358d75c427b407c5b3798630e3b6"
HASH = "cf9ca52a9dff7549bc33ca9931ee713922c6b92ea94a214a6c056a5058f16fa8"
FILE = "app/src/main/java/com/nuvio/tv/core/player/Hdr10SeiInjector.kt"


def fetch(url):
    return subprocess.check_output(["curl", "-q", "-fsS", "--max-time", "25",
                                    "--max-filesize", "2000000", url])


def api(repo, path):
    return json.loads(fetch(f"https://api.github.com/repos/{repo}/{path}"))


def head(repo):
    sha = api(repo, "commits/main")["sha"]
    if not re.fullmatch("[0-9a-f]{40}", sha):
        raise ValueError("Invalid commit")
    return sha


def compare(stage):
    sha = head(ARC)
    def source(ref):
        return fetch(f"https://raw.githubusercontent.com/{ARC}/{ref}/{FILE}")
    old = source(PIN)
    if hashlib.sha256(old).hexdigest() != HASH:
        raise ValueError("Arc baseline checksum mismatch")
    new = source(sha) if sha != PIN else old
    patch = "".join(difflib.unified_diff(old.decode().splitlines(True),
                     new.decode().splitlines(True), f"{PIN}/{FILE}", f"{sha}/{FILE}"))
    print(f"Arc main {sha} — injector {'changed' if patch else 'unchanged'}")
    if patch:
        print("".join(c if c.isprintable() or c in "\t\n" else "?" for c in patch))
    if stage:
        dest = Path(__file__).resolve().parent / "review" / sha
        dest.mkdir(parents=True)
        (dest / "baseline.kt").write_bytes(old)
        (dest / "Hdr10SeiInjector.kt").write_bytes(new)
        (dest / "changes.diff").write_text(patch, encoding="utf-8")
        print(f"Staged in {dest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage-arc", action="store_true", help="save both sources and diff for review")
    args = parser.parse_args()
    failed = False
    for repo in (ARC, "reisxd/TizenTubeCobalt", "kiwicolt/hdrtube"):
        try:
            if repo == ARC:
                compare(args.stage_arc)
            else:
                release = api(repo, "releases/latest")
                print(f"{repo} main {head(repo)} — latest {release['tag_name']!r} "
                      f"published {release['published_at']} {release['html_url']!r}")
        except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
            failed = True
            print(f"{repo} check failed: {exc}", file=sys.stderr)
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
