#!/usr/bin/env python3
"""Run the full optimization test bundle.

Default local mode builds the baseline and final-pre compilers, checks Koopa IR
expectations, verifies all optimization samples compile to Koopa, and confirms
that the measured CSV matches docs/optimization-results.csv.

Docker mode runs the same checks inside the course compiler image and additionally
links/runs no-input RISC-V samples whose source files contain EXPECT_EXIT markers.
"""
from __future__ import annotations

import argparse
import filecmp
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
COURSE_ROOT = ROOT.parent
TEMPLATE_ROOT = COURSE_ROOT / "sysy-cmake-template"
DEFAULT_DOCKER_IMAGE = "maxxing/compiler-dev:latest"
EXPECT_EXIT_RE = re.compile(r"^\s*//\s*EXPECT_EXIT:\s*(-?\d+)\s*$")


def rel(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def run(cmd: list[str], *, cwd: Path = ROOT, check: bool = True,
        stdout: int | None = None, stderr: int | None = None) -> subprocess.CompletedProcess[str]:
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, cwd=cwd, check=check, text=True, stdout=stdout, stderr=stderr)


def bison_args() -> list[str]:
    explicit = os.environ.get("BISON_EXECUTABLE")
    if explicit:
        return [f"-DBISON_EXECUTABLE={explicit}"]
    homebrew = Path("/opt/homebrew/opt/bison/bin/bison")
    if homebrew.exists():
        return [f"-DBISON_EXECUTABLE={homebrew}"]
    return []


def configure_and_build(source_dir: Path, build_dir: Path) -> Path:
    build_dir.parent.mkdir(parents=True, exist_ok=True)
    run(["cmake", "-S", str(source_dir), "-B", str(build_dir), *bison_args()], cwd=source_dir)
    run(["cmake", "--build", str(build_dir), "-j"], cwd=source_dir)
    compiler = build_dir / "compiler"
    if not compiler.exists():
        raise SystemExit(f"missing compiler after build: {compiler}")
    return compiler


def parse_exit_expectations(case_dir: Path) -> dict[Path, int]:
    expectations: dict[Path, int] = {}
    for source in sorted(case_dir.glob("*.sy")):
        for line in source.read_text().splitlines():
            match = EXPECT_EXIT_RE.match(line)
            if match:
                expectations[source] = int(match.group(1))
                break
    return expectations


def compile_all_koopa(compiler: Path, case_dir: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for source in sorted(case_dir.glob("*.sy")):
        out = out_dir / f"{source.stem}.koopa"
        run([str(compiler), "-koopa", str(source), "-o", str(out)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if not out.exists() or out.stat().st_size == 0:
            raise SystemExit(f"empty Koopa output for {source}")
        count += 1
    print(f"compiled {count} optimization samples to Koopa", flush=True)


def check_expectations(compiler: Path, case_dir: Path, out_dir: Path) -> None:
    run([
        sys.executable,
        str(ROOT / "tools" / "check_optimization_expectations.py"),
        "--compiler", str(compiler),
        "--case-dir", str(case_dir),
        "--out-dir", str(out_dir),
    ])


def verify_measurements(before: Path, after: Path, case_dir: Path, out_dir: Path,
                        expected_csv: Path, update_results: bool) -> None:
    with tempfile.NamedTemporaryFile(prefix="optimization-results-", suffix=".csv", delete=False) as f:
        measured_csv = Path(f.name)
    run([
        sys.executable,
        str(ROOT / "tools" / "measure_koopa_instrs.py"),
        "--before-compiler", str(before),
        "--after-compiler", str(after),
        "--case-dir", str(case_dir),
        "--out-dir", str(out_dir),
        "--csv", str(measured_csv),
    ])
    if update_results:
        shutil.copyfile(measured_csv, expected_csv)
        print(f"updated {rel(expected_csv)}", flush=True)
    elif not filecmp.cmp(measured_csv, expected_csv, shallow=False):
        diff = subprocess.run(
            ["diff", "-u", str(expected_csv), str(measured_csv)],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        ).stdout
        raise SystemExit("measurement CSV differs from recorded results:\n" + diff)
    else:
        print(f"measurement CSV matches {rel(expected_csv)}", flush=True)


def riscv_generation_available(compiler: Path, sample: Path, out_dir: Path) -> bool:
    out_dir.mkdir(parents=True, exist_ok=True)
    asm = out_dir / f"{sample.stem}.s"
    run([str(compiler), "-riscv", str(sample), "-o", str(asm)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    text = asm.read_text() if asm.exists() else ""
    return "RISC-V code generation is only available" not in text


def compile_all_riscv(compiler: Path, case_dir: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for source in sorted(case_dir.glob("*.sy")):
        asm = out_dir / f"{source.stem}.s"
        run([str(compiler), "-riscv", str(source), "-o", str(asm)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        text = asm.read_text() if asm.exists() else ""
        if not text.strip() or "RISC-V code generation is only available" in text:
            raise SystemExit(f"RISC-V generation unavailable or empty for {source}")
        count += 1
    print(f"compiled {count} optimization samples to RISC-V assembly", flush=True)


def write_start_asm(path: Path) -> None:
    path.write_text(
        "  .text\n"
        "  .globl _start\n"
        "_start:\n"
        "  call main\n"
        "  li a7, 93\n"
        "  ecall\n"
    )


def run_riscv_exit_tests(compiler: Path, case_dir: Path, out_dir: Path) -> None:
    clang = shutil.which("clang")
    qemu = shutil.which("qemu-riscv32-static") or shutil.which("qemu-riscv32")
    if not clang or not qemu:
        raise SystemExit("RISC-V exit tests require clang and qemu-riscv32-static/qemu-riscv32")

    expectations = parse_exit_expectations(case_dir)
    if not expectations:
        raise SystemExit(f"no EXPECT_EXIT markers found under {case_dir}")

    out_dir.mkdir(parents=True, exist_ok=True)
    start_asm = out_dir / "start.s"
    write_start_asm(start_asm)

    for source, expected in expectations.items():
        asm = out_dir / f"{source.stem}.s"
        exe = out_dir / source.stem
        run([str(compiler), "-riscv", str(source), "-o", str(asm)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        run([
            clang,
            "--target=riscv32",
            "-march=rv32im",
            "-mabi=ilp32",
            "-fuse-ld=lld",
            "-nostdlib",
            "-static",
            str(start_asm),
            str(asm),
            "-o", str(exe),
        ], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        completed = subprocess.run([qemu, str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        actual = completed.returncode
        if actual != expected:
            raise SystemExit(
                f"RISC-V exit mismatch for {source.name}: expected {expected}, got {actual}\n"
                f"stdout={completed.stdout}\nstderr={completed.stderr}"
            )
        print(f"riscv-exit ok {source.name}: {actual}", flush=True)
    print(f"ran {len(expectations)} RISC-V exit tests", flush=True)


def container_path(host_path: Path, host_root: Path, container_root: str) -> str:
    return str(Path(container_root) / host_path.resolve().relative_to(host_root.resolve()))


def run_docker(image: str, before_source_dir: Path, after_source_dir: Path,
               case_dir: Path, results_csv: Path) -> None:
    docker = shutil.which("docker")
    if not docker:
        raise SystemExit("docker command not found")
    run([docker, "info"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    paths = [before_source_dir, after_source_dir, case_dir, results_csv]
    missing = [path for path in paths if not path.exists()]
    if missing:
        raise SystemExit("missing path(s) before Docker run: " + ", ".join(map(str, missing)))

    host_root = Path(os.path.commonpath([str(path.resolve()) for path in paths]))
    if host_root.is_file():
        host_root = host_root.parent
    container_root = "/workspace"
    after_container = container_path(after_source_dir, host_root, container_root)

    cmd = [
        docker, "run", "--rm",
        "-v", f"{host_root}:{container_root}:ro",
        "-w", after_container,
        image,
        "python3", "tools/run_optimization_tests.py",
        "--before-source-dir", container_path(before_source_dir, host_root, container_root),
        "--after-source-dir", after_container,
        "--case-dir", container_path(case_dir, host_root, container_root),
        "--results-csv", container_path(results_csv, host_root, container_root),
        "--build-dir", "/tmp/sysy-final-pre-build",
        "--before-build-dir", "/tmp/sysy-cmake-template-build",
        "--expect-out-dir", "/tmp/optimization-expect",
        "--measure-out-dir", "/tmp/optimization-measure",
        "--koopa-out-dir", "/tmp/optimization-koopa",
        "--riscv-out-dir", "/tmp/optimization-riscv",
        "--riscv-mode", "run",
    ]
    run(cmd, cwd=host_root)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--docker", action="store_true", help="run this test bundle inside Docker")
    parser.add_argument("--docker-image", default=DEFAULT_DOCKER_IMAGE)
    parser.add_argument("--before-source-dir", type=Path, default=TEMPLATE_ROOT,
                        help="baseline compiler source dir; default: ../sysy-cmake-template")
    parser.add_argument("--after-source-dir", type=Path, default=ROOT,
                        help="optimized compiler source dir; default: this repo")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--before-build-dir", type=Path, default=TEMPLATE_ROOT / "build")
    parser.add_argument("--case-dir", type=Path, default=ROOT / "tests" / "optimization")
    parser.add_argument("--expect-out-dir", type=Path, default=ROOT / "build" / "optimization-expect")
    parser.add_argument("--measure-out-dir", type=Path, default=ROOT / "build" / "optimization-measure")
    parser.add_argument("--koopa-out-dir", type=Path, default=ROOT / "build" / "optimization-koopa")
    parser.add_argument("--riscv-out-dir", type=Path, default=ROOT / "build" / "optimization-riscv")
    parser.add_argument("--results-csv", type=Path, default=ROOT / "docs" / "optimization-results.csv")
    parser.add_argument("--update-results", action="store_true", help="replace recorded CSV with fresh measurements")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--skip-before-build", action="store_true")
    parser.add_argument("--riscv-mode", choices=["auto", "never", "smoke", "run"], default="auto")
    args = parser.parse_args()

    if args.docker:
        run_docker(args.docker_image, args.before_source_dir, args.after_source_dir,
                   args.case_dir, args.results_csv)
        return 0

    if not args.case_dir.exists():
        raise SystemExit(f"missing case dir: {args.case_dir}")
    if not args.before_source_dir.exists():
        raise SystemExit(f"missing baseline source dir: {args.before_source_dir}")
    if not args.after_source_dir.exists():
        raise SystemExit(f"missing optimized source dir: {args.after_source_dir}")

    before_compiler = args.before_build_dir / "compiler"
    after_compiler = args.build_dir / "compiler"
    if not args.skip_before_build:
        before_compiler = configure_and_build(args.before_source_dir, args.before_build_dir)
    elif not before_compiler.exists():
        raise SystemExit(f"missing before compiler: {before_compiler}")

    if not args.skip_build:
        after_compiler = configure_and_build(args.after_source_dir, args.build_dir)
    elif not after_compiler.exists():
        raise SystemExit(f"missing after compiler: {after_compiler}")

    compile_all_koopa(after_compiler, args.case_dir, args.koopa_out_dir)
    check_expectations(after_compiler, args.case_dir, args.expect_out_dir)
    verify_measurements(before_compiler, after_compiler, args.case_dir, args.measure_out_dir,
                        args.results_csv, args.update_results)

    if args.riscv_mode != "never":
        sample = next(iter(sorted(args.case_dir.glob("*.sy"))), None)
        if sample is None:
            raise SystemExit(f"no samples under {args.case_dir}")
        available = riscv_generation_available(after_compiler, sample, args.riscv_out_dir)
        if not available and args.riscv_mode == "auto":
            print("RISC-V generation unavailable in this environment; skipped RISC-V checks", flush=True)
        elif not available:
            raise SystemExit("RISC-V generation unavailable in this environment")
        else:
            compile_all_riscv(after_compiler, args.case_dir, args.riscv_out_dir)
            if args.riscv_mode == "run":
                run_riscv_exit_tests(after_compiler, args.case_dir, args.riscv_out_dir)

    print("optimization test bundle passed", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
