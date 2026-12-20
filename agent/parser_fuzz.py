#!/usr/bin/env python3
"""Build and run the marker-extracted JPEG 2000 parser fuzz harness."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path("R:/")
SOURCE = ROOT / "src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c"
HARNESS = ROOT / "tests/j2k_parser_fuzz.c"
MSYS = ROOT / "agent/msys.ps1"
GCC_BIN = ROOT / "msys64/ucrt64/bin"
SAMPLE_DIR = ROOT / "samples/jpeg2000"
RESULT_ROOT = ROOT / "tests/results/parser_fuzz"
BEGIN = "/* NVJ2K_PARSER_BEGIN */"
END = "/* NVJ2K_PARSER_END */"


def run(command: list[str], *, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(command, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, env=env, check=False)


def compiler_command(source_dir: Path, binary: Path, sanitizer: str, include: Path) -> list[str]:
    flags = ["-O1", "-g", "-Wno-unused-function"]
    if sanitizer:
        flags.extend([f"-fsanitize={sanitizer}", "-fno-sanitize-recover=all"])
    pieces = ["gcc", *flags, f"-I{include.as_posix()}",
              f"-I{(ROOT / 'tests').as_posix()}",
              f"-o", binary.as_posix(), (ROOT / "tests/j2k_parser_fuzz.c").as_posix()]
    return ["powershell.exe", "-ExecutionPolicy", "Bypass", "-File", str(MSYS), " ".join(pieces)]


def extract_parser(text: str) -> str:
    if text.count(BEGIN) != 1 or text.count(END) != 1:
        raise ValueError("parser source markers are missing or duplicated")
    start = text.index(BEGIN) + len(BEGIN)
    stop = text.index(END)
    if stop <= start:
        raise ValueError("parser source markers are out of order")
    return text[start:stop].strip() + "\n"


def build(binary: Path, include: Path, sanitizer: str, env: dict[str, str]) -> tuple[bool, str]:
    result = run(compiler_command(include, binary, sanitizer, include), env=env)
    if result.returncode == 0:
        return True, result.stdout
    return False, result.stdout


def sample_corpus() -> list[Path]:
    patterns = ("sample_colr_*.jp2", "seq_*.j2k", "sample_nlt*.jp2")
    files = sorted({path for pattern in patterns for path in SAMPLE_DIR.glob(pattern) if path.is_file()})
    return files


def run_binary(binary: Path, args: list[str], env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    return run([str(binary), *args], env=env)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--fuzz", type=int, default=200_000)
    parser.add_argument("--verify-red-green", action="store_true")
    parser.add_argument("--no-clean", action="store_true")
    args = parser.parse_args()
    if args.fuzz <= 0:
        print("T60 FAIL: fuzz iteration count must be positive")
        return 1
    if not SOURCE.is_file() or not HARNESS.is_file():
        print(f"T60 FAIL: parser source or harness is missing ({SOURCE}, {HARNESS})")
        return 1
    corpus = sample_corpus()
    if not corpus:
        print(f"T60 FAIL: no real JPEG 2000 corpus files found under {SAMPLE_DIR}")
        return 1

    source_text = SOURCE.read_text(encoding="utf-8", errors="replace")
    try:
        parser_code = extract_parser(source_text)
    except ValueError as exc:
        print(f"T60 FAIL: {exc}")
        return 1

    run_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    work = Path(tempfile.mkdtemp(prefix=f"j2k-t60-{run_id}-", dir=ROOT / "tmp"))
    include = work / "include"
    include.mkdir()
    (include / "parser_extract.inc").write_text(parser_code, encoding="utf-8")
    env = os.environ.copy()
    env["PATH"] = str(GCC_BIN) + os.pathsep + env.get("PATH", "")
    reports = {
        "timestamp_utc": run_id,
        "iterations": args.fuzz,
        "corpus": [str(path) for path in corpus],
        "parser_markers": "NVJ2K_PARSER_BEGIN/END",
    }
    tool_test = run([sys.executable, str(ROOT / "agent/j2k_tools.py"), "self-test"], env=os.environ.copy())
    reports["j2k_tools_self_test"] = {"exit": tool_test.returncode, "output": tool_test.stdout[-4000:]}
    print(tool_test.stdout.rstrip())
    if tool_test.returncode != 0:
        print("T60 FAIL: j2k_tools GPU-free self-test failed")
        return 1
    sanitizer_mode = "none"
    binary = work / "fuzz_parser.exe"
    compile_logs = []
    for candidate in ("address,undefined", "undefined", ""):
        ok, output = build(binary, include, candidate, env)
        compile_logs.append({"sanitizer": candidate or "none", "exit": 0 if ok else 1, "output": output[-8000:]})
        if ok:
            sanitizer_mode = candidate or "none"
            break
    reports["sanitizer_mode"] = sanitizer_mode
    reports["compile_attempts"] = compile_logs
    print(f"T60 memory-check mode: {sanitizer_mode or 'none'}")
    if "address" not in sanitizer_mode:
        print("T60 WARNING: no memory error detector is active; only undefined behavior checks may run.")
    print(f"T60 corpus: synthetic JP2 plus {len(corpus)} real JP2/J2K headers")

    probe = run_binary(binary, ["--probe-boundary"], env)
    reports["clean_boundary_probe"] = {"exit": probe.returncode, "output": probe.stdout[-4000:]}
    if probe.returncode != 0:
        print("T60 FAIL: unmodified parser failed the bounded malformed-marker probe")
        print(probe.stdout)
        return 1
    if args.verify_red_green:
        guard = "        if (len < 2 || i + len > cs_size)\n            return;"
        if parser_code.count(guard) != 1:
            print("T60 FAIL: expected parse_hints length guard was not found exactly once")
            return 1
        mutated = parser_code.replace(guard, "        /* deliberate boundary mutation for T60 Red-Green */", 1)
        (include / "parser_extract.inc").write_text(mutated, encoding="utf-8")
        mutant_binary = work / "fuzz_parser_mutant.exe"
        mutant_sanitizer = sanitizer_mode if sanitizer_mode != "none" else ""
        ok, output = build(mutant_binary, include, mutant_sanitizer, env)
        reports["mutant_compile"] = {"exit": 0 if ok else 1, "output": output[-4000:]}
        if not ok:
            print("T60 FAIL: mutated parser did not compile for the Red-Green probe")
            print(output)
            return 1
        mutant = run_binary(mutant_binary, ["--probe-boundary"], env)
        reports["mutated_boundary_probe"] = {"exit": mutant.returncode, "output": mutant.stdout[-6000:]}
        detected = mutant.returncode != 0
        if "address" in sanitizer_mode:
            detected = detected and "AddressSanitizer" in mutant.stdout
        if not detected:
            print("T60 FAIL: boundary mutation was not caught by the active memory detector")
            print(mutant.stdout)
            return 1
        detector = "AddressSanitizer" if "address" in sanitizer_mode else "Windows guard page"
        print(f"T60 Red-Green: clean parser passed; boundary mutation was caught by {detector}.")
        (include / "parser_extract.inc").write_text(parser_code, encoding="utf-8")

    result = run_binary(binary, [str(args.fuzz), *[str(path) for path in corpus]], env)
    reports["fuzz_run"] = {"exit": result.returncode, "output": result.stdout[-8000:]}
    RESULT_ROOT.mkdir(parents=True, exist_ok=True)
    report_path = RESULT_ROOT / f"{run_id}.json"
    report_path.write_text(json.dumps(reports, indent=2), encoding="utf-8")
    print(result.stdout.rstrip())
    print(f"T60 report: {report_path}")
    if result.returncode != 0:
        print(f"T60 FAIL: fuzz harness exited with {result.returncode}")
        return 1
    print(f"T60 PASS: {args.fuzz} deterministic mutations completed.")
    if not args.no_clean:
        shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
