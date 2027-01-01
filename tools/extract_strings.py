#!/usr/bin/env python3
"""Extract ``app.*`` keys used by the C++ sources into langs/en.json.

The C++ sources are the single source of truth for which keys exist: every
localized string is written as ``tr("app.some.key")`` and the key literals are
collected by ``langs_common.source_keys()``. Only the English source file is
committed; the KAERIS translate job on CI generates the other languages from
it and passes them to the build job as an artifact.

    python tools/extract_strings.py --check      # CI: no writes, fail on drift
    python tools/extract_strings.py --update     # add missing keys to en.json
    python tools/extract_strings.py --update --prune   # also drop unused keys
"""

from __future__ import annotations

import argparse
import sys

from langs_common import (
    BASE_FILE,
    BASE_LOCALE,
    LANGS_DIR,
    base_flat,
    source_keys,
    write_locale,
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--check", action="store_true", help="only verify, never write")
    group.add_argument("--update", action="store_true", help="write missing keys into en.json")
    parser.add_argument("--prune", action="store_true", help="with --update, also remove unused keys")
    args = parser.parse_args()

    used = source_keys()
    base = base_flat()
    missing = sorted(set(used) - set(base))
    unused = sorted(set(base) - set(used))

    print(f"sources : {len(used)} keys")
    print(f"base    : {len(base)} keys ({BASE_LOCALE})")
    for key in missing[:20]:
        print(f"  + {key}  ({', '.join(used[key][:2])})")
    if len(missing) > 20:
        print(f"  ... and {len(missing) - 20} more")
    for key in unused[:20]:
        print(f"  - {key}  (unused)")
    if len(unused) > 20:
        print(f"  ... and {len(unused) - 20} more")

    if args.check:
        if missing:
            print(f"FAIL: {len(missing)} key(s) used in sources but missing from {BASE_FILE}")
            return 1
        if unused:
            print(f"FAIL: {len(unused)} key(s) in {BASE_FILE} are unused")
            return 1
        print(f"OK: source keys match {BASE_FILE}")
        return 0

    path = LANGS_DIR / BASE_FILE
    new_flat = {k: v for k, v in base.items() if (args.prune or k in used)}
    for key in missing:
        # New keys need a human-written English source string first.
        new_flat[key] = f"[TODO] {key}"
    if new_flat != base:
        write_locale(path, new_flat)
        print(f"updated {path.name}: {len(new_flat)} keys")
    if any("[TODO]" in v for v in new_flat.values()):
        print(f"NOTE: fill in the English text in {BASE_FILE}; the CI translate "
              f"job will generate the other languages")
    print("OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
