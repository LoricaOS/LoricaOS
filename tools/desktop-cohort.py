#!/usr/bin/env python3
"""Compare LoricaOS desktop pins with GitHub source and release metadata.

Read-only. Requires an authenticated gh CLI. This does not fetch the packages,
verify their payloads, or infer wire compatibility from version numbers.
"""
import argparse
from collections import Counter
import hashlib
import json
import subprocess
import sys

from desktop_packages import inventory as desktop_inventory, sdk_identity


def query(pins):
    # Look up the actual locked tag, not the repository's latest release.
    fields = []
    for i, (name, tag) in enumerate(pins.items()):
        ref = f"refs/tags/{tag}"
        fields.append(f"""
          r{i}: repository(owner: "LoricaOS", name: {json.dumps(name)}) {{
            defaultBranchRef {{ target {{ oid }} }}
            pin: object(expression: {json.dumps(ref + '^{commit}')}) {{ oid }}
            glyph: object(expression: {json.dumps(ref + ':GLYPH_VERSION')}) {{
              ... on Blob {{ text }}
            }}
            release(tagName: {json.dumps(tag)}) {{
              isDraft
              releaseAssets(first: 100) {{ nodes {{ name }} pageInfo {{ hasNextPage }} }}
            }}
          }}""")
    return "query {" + "".join(fields) + "}"


def inventory(pins, data):
    for i, (name, tag) in enumerate(pins.items()):
        repo = data[f"r{i}"]
        if not repo:
            raise ValueError(f"Cannot read LoricaOS/{name}")
        release = repo["release"]
        published = False
        if release and not release["isDraft"]:
            assets = release["releaseAssets"]
            published = any(a["name"] == name + ".hpkg" for a in assets["nodes"])
            if not published and assets["pageInfo"]["hasNextPage"]:
                raise ValueError(f"{name}: incomplete list of release assets")
        yield {
            "name": name, "tag": tag,
            "glyph": ((repo["glyph"] or {}).get("text") or "").strip(),
            "pin": (repo["pin"] or {}).get("oid"),
            "head": repo["defaultBranchRef"]["target"]["oid"],
            "published": published,
        }


def check_protocol(rows):
    """The SDK is linked statically: every app, not just the panel, must move."""
    version, expected = sdk_identity()
    stale = [row["name"] for row in rows if row["glyph"] != version]
    if stale:
        raise ValueError(f"{len(stale)}/{len(rows)} tags do not declare Glyph {version}: "
                         + ", ".join(stale))
    header = subprocess.check_output([
        "gh", "api", "repos/LoricaOS/glyph/contents/lib/glyph/lumen_proto.h",
        "--method", "GET", "-f", f"ref=v{version}",
        "-H", "Accept: application/vnd.github.raw+json",
    ])
    if hashlib.sha256(header).hexdigest() != expected:
        raise ValueError(f"Glyph {version} protocol differs from Setup")
    print(f"Glyph {version}: all {len(rows)} tags, header {expected}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true", help="include full revision IDs")
    parser.add_argument("--check-protocol", action="store_true",
                        help="require the Setup SDK version on every locked tag and compare wire headers")
    args = parser.parse_args()
    pins = {name: "v" + version for name, (version, _) in desktop_inventory().items()}
    result = subprocess.check_output(["gh", "api", "graphql", "-f", "query=" + query(pins)])
    response = json.loads(result)
    if response.get("errors"):
        raise ValueError(response["errors"])
    rows = list(inventory(pins, response["data"]))
    if args.json:
        print(json.dumps(rows, indent=2))
    else:
        print(f"{'Component':26} {'OS pin':9} {'Glyph':9} {'Tag SHA':9} {'Branch SHA':11} .hpkg")
        for row in rows:
            pin = row["pin"] or "?"
            mark = "*" if row["pin"] and pin != row["head"] else " "
            print(f"{row['name']:26} {row['tag']:9} {row['glyph'] or '?':9} "
                  f"{pin[:7]:9} {row['head'][:7]}{mark}    {'yes' if row['published'] else 'missing'}")
        counts = Counter(row["glyph"] or "?" for row in rows)
        print(f"\n{len(rows)} pins. Glyph at tag: " + ", ".join(f"{v} × {n}" for v, n in sorted(counts.items())))
        print("* default branch differs from tag; not a recommendation to upgrade.")
    if not all(r["pin"] and r["glyph"] and r["published"] for r in rows):
        return 1
    if args.check_protocol:
        check_protocol(rows)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as error:
        sys.exit(f"desktop-cohort: GitHub query failed (gh exited {error.returncode})")
    except (OSError, ValueError, KeyError) as error:
        sys.exit(f"desktop-cohort: {error}")
