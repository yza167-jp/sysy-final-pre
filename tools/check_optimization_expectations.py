#!/usr/bin/env python3
"""Compile optimization samples and check EXPECT_AFTER comments against after IR."""
from __future__ import annotations

import argparse
import re
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_COMPILER = ROOT / "build" / "compiler"
DEFAULT_CASE_DIR = ROOT / "tests" / "optimization"
DEFAULT_OUT_DIR = ROOT / "build" / "optimization-expect"

EXPECT_RE = re.compile(r"^\s*//\s*((?:DCE_)?EXPECT_AFTER(?:_NOT)?):\s*(.*?)\s*$")


def read_expectations(path: Path) -> list[tuple[str, str]]:
    expectations: list[tuple[str, str]] = []
    for line in path.read_text().splitlines():
        m = EXPECT_RE.match(line)
        if m:
            expectations.append((m.group(1), m.group(2)))
    return expectations


def run_compiler(compiler: Path, source: Path, output: Path) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [str(compiler), "-koopa", str(source), "-o", str(output)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", type=Path, default=DEFAULT_COMPILER)
    parser.add_argument("--case-dir", type=Path, default=DEFAULT_CASE_DIR)
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR)
    args = parser.parse_args()

    if not args.compiler.exists():
        raise SystemExit(f"missing compiler: {args.compiler}")

    failed = 0
    checked = 0
    for source in sorted(args.case_dir.glob("*.sy")):
        expectations = read_expectations(source)
        if not expectations:
            continue
        out = args.out_dir / f"{source.stem}.koopa"
        run_compiler(args.compiler, source, out)
        ir = out.read_text()
        checked += len(expectations)
        for kind, needle in expectations:
            if kind.endswith("_NOT"):
                ok = needle not in ir
            else:
                ok = needle in ir
            if not ok:
                failed += 1
                print(f"FAIL {source.name}: {kind} {needle!r}")
    print(f"checked {checked} expectations across optimization samples")
    if failed:
        print(f"failed {failed} expectations")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
