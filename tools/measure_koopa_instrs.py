#!/usr/bin/env python3
"""Measure Koopa IR instruction counts for optimization demo cases.

This script compares the baseline compiler in ../sysy-cmake-template with this
repo's final-pre compiler on the same SysY source files. It writes generated IR
under build/optimization-measure/ and prints a Markdown table suitable for the
presentation/report.
"""
from __future__ import annotations

import argparse
import csv
import re
import subprocess
from dataclasses import dataclass
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
COURSE_ROOT = ROOT.parent
DEFAULT_BEFORE = COURSE_ROOT / "sysy-cmake-template" / "build" / "compiler"
DEFAULT_AFTER = ROOT / "build" / "compiler"
DEFAULT_CASE_DIR = ROOT / "tests" / "optimization"
DEFAULT_OUT_DIR = ROOT / "build" / "optimization-measure"


@dataclass(frozen=True)
class Result:
    case: str
    before: int
    after: int

    @property
    def delta_percent(self) -> float:
        return 0.0 if self.before == 0 else (self.after - self.before) * 100.0 / self.before


def run_compiler(compiler: Path, source: Path, output: Path) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    cmd = [str(compiler), "-koopa", str(source), "-o", str(output)]
    subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def is_instruction_line(line: str) -> bool:
    stripped = line.strip()
    if not stripped:
        return False
    if stripped in {"}", "{"}:
        return False
    if stripped.startswith("//"):
        return False
    # Basic block labels and function/global declarations are structure, not IR instructions.
    if stripped.endswith(":"):
        return False
    if stripped.startswith("fun ") or stripped.startswith("global ") or stripped.startswith("decl "):
        return False
    # Count lines inside function bodies that are executable/allocating Koopa instructions.
    return bool(
        re.match(r"^(?:%|@)[A-Za-z0-9_]+\s*=\s+", stripped)
        or re.match(r"^(?:ret|store|jump|br|call)\b", stripped)
    )


def count_instructions(ir_path: Path) -> int:
    return sum(1 for line in ir_path.read_text().splitlines() if is_instruction_line(line))


def case_label(path: Path) -> str:
    stem = path.stem
    return re.sub(r"^\d+_", "", stem)


def format_percent(value: float) -> str:
    return f"{value:.0f}%"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before-compiler", type=Path, default=DEFAULT_BEFORE)
    parser.add_argument("--after-compiler", type=Path, default=DEFAULT_AFTER)
    parser.add_argument("--case-dir", type=Path, default=DEFAULT_CASE_DIR)
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR)
    parser.add_argument("--csv", type=Path, default=None, help="optional CSV output path")
    args = parser.parse_args()

    if not args.before_compiler.exists():
        raise SystemExit(f"missing before compiler: {args.before_compiler}")
    if not args.after_compiler.exists():
        raise SystemExit(f"missing after compiler: {args.after_compiler}")

    cases = sorted(args.case_dir.glob("*.sy"))
    if not cases:
        raise SystemExit(f"no .sy cases found under {args.case_dir}")

    results: list[Result] = []
    for source in cases:
        label = case_label(source)
        before_ir = args.out_dir / "before" / f"{source.stem}.koopa"
        after_ir = args.out_dir / "after" / f"{source.stem}.koopa"
        run_compiler(args.before_compiler, source, before_ir)
        run_compiler(args.after_compiler, source, after_ir)
        results.append(Result(label, count_instructions(before_ir), count_instructions(after_ir)))

    total_before = sum(r.before for r in results)
    total_after = sum(r.after for r in results)
    total_delta = 0.0 if total_before == 0 else (total_after - total_before) * 100.0 / total_before

    print("| case | before | after | change |")
    print("|---|---:|---:|---:|")
    for r in results:
        print(f"| {r.case} | {r.before} | {r.after} | {format_percent(r.delta_percent)} |")
    print(f"| **total** | **{total_before}** | **{total_after}** | **{format_percent(total_delta)}** |")

    csv_path = args.csv
    if csv_path is not None:
        csv_path.parent.mkdir(parents=True, exist_ok=True)
        with csv_path.open("w", newline="") as f:
            writer = csv.writer(f, lineterminator="\n")
            writer.writerow(["case", "before", "after", "change_percent"])
            for r in results:
                writer.writerow([r.case, r.before, r.after, format_percent(r.delta_percent)])
            writer.writerow(["total", total_before, total_after, format_percent(total_delta)])

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
