#!/usr/bin/env python3
"""Run the app's C code on the host against every dump in the RFID library.

Checks:
  1. Key derivation: derived keys equal the keys stored in each dump.
  2. Parsing: every dump decodes as a Bambu tag.
  3. Naming, twice:
     - catalog only (the app's default): out-of-sample, because the
       catalog comes from SpoolmanDB, not from these dumps
     - with the bambu.tsv tag map: in-sample, because the tag map is
       built from these same dumps

A name counts as right when the dump's folder color is one of the
returned names (ignoring case, spaces and Gray/Grey).

Usage: tools/host_test.py [--show N]
Needs the library in .cache/ and build/db/bambu.tsv:
    tools/build_db.py bambu
Exit status is non-zero on a key mismatch, or when a dump with a readable
block 1 fails to parse.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_db  # noqa: E402

ROOT = build_db.ROOT
LIBRARY = build_db.CACHE / build_db.RFID_LIBRARY[0]
HARNESS = ROOT / "tests" / "host_harness"
SOURCES = ["tests/host_harness.c", "src/bambu_kdf.c", "src/bambu_tag.c", "src/filament_db.c", "src/catalog_builtin.c"]


def compile_harness() -> None:
    cmd = ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-o", str(HARNESS), *SOURCES]
    subprocess.check_call(cmd, cwd=ROOT)


def dump_bytes(path: Path) -> bytes:
    blocks = json.loads(path.read_text())["blocks"]
    return b"".join(bytes.fromhex(blocks[str(i)].replace("??", "00")) for i in range(64))


def norm(s: str) -> str:
    return re.sub(r"[^a-z0-9+]", "", s.lower().replace("grey", "gray"))


def run(data: bytes, *args: str) -> list[str]:
    out = subprocess.run([str(HARNESS), *args], input=data, capture_output=True, check=True).stdout
    return out.decode().splitlines()


def score(paths: list[Path], lines: list[str], label: str) -> None:
    kinds = Counter()
    wrong = Counter()
    right = 0
    for path, line in zip(paths, lines):
        _kdf, parsed, source, uncertain, product, color, _code = line.split("\t")
        if parsed != "parsed":
            continue
        kinds[source + (" (uncertain)" if uncertain == "1" else "")] += 1
        folder_color = norm(path.relative_to(LIBRARY).parts[2])
        names = [norm(c) for c in color.split(" / ") if c]
        if source == "none":
            continue
        if any(n == folder_color or n in folder_color or folder_color in n for n in names):
            right += 1
        else:
            folder = " ".join(path.relative_to(LIBRARY).parts[1:3])
            wrong[(folder, f"{product} {color}")] += 1
    total = len(paths)
    print(f"\n{label}: right name {right}/{total} ({100 * right / total:.1f}%), wrong {sum(wrong.values())}")
    for kind, n in kinds.most_common():
        print(f"  {kind}: {n}")
    for (expected, got), n in wrong.most_common(8):
        print(f"  wrong {n:4d}x: '{expected}' named '{got}'")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--show", type=int, default=0, help="print the full report for the first N dumps")
    args = parser.parse_args()

    bambu_tsv = build_db.OUT / "bambu.tsv"
    if not (LIBRARY / "README.md").exists() or not bambu_tsv.exists():
        print("Missing library checkout or build/db/bambu.tsv. Run: tools/build_db.py bambu")
        return 2

    compile_harness()
    paths = build_db.library_dumps(LIBRARY)
    data = b"".join(dump_bytes(p) for p in paths)

    if args.show:
        shown = b"".join(dump_bytes(p) for p in paths[: args.show])
        print("\n".join(run(shown, "--show", "--bambu", str(bambu_tsv))))

    catalog_only = run(data)
    with_map = run(data, "--bambu", str(bambu_tsv))
    assert len(catalog_only) == len(with_map) == len(paths)

    kdf = Counter(line.split("\t")[0] for line in catalog_only)
    unparsed = [p for p, line in zip(paths, catalog_only) if line.split("\t")[1] != "parsed"]
    broken = sum(1 for p in unparsed if dump_bytes(p)[16:32] == bytes(16))

    print(f"dumps: {len(paths)}")
    print(f"key derivation: {kdf['ok']} ok, {kdf['MISMATCH']} mismatch, {kdf['-']} without keys")
    print(f"parsed: {len(paths) - len(unparsed)}, unparsed: {len(unparsed)} ({broken} with a blank block 1 in the library)")
    score(paths, catalog_only, "Catalog only (built-in SpoolmanDB, out-of-sample)")
    score(paths, with_map, "With bambu.tsv tag map (in-sample)")

    return 1 if kdf["MISMATCH"] or len(unparsed) > broken else 0


if __name__ == "__main__":
    sys.exit(main())
