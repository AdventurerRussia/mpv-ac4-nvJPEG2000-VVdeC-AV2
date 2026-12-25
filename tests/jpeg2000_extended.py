"""Integration tests T35, T38, T39, T41, T42 and T43 against installed FFmpeg."""
import argparse
import concurrent.futures
import ctypes
import json
import os
from pathlib import Path
import re
import statistics
import struct
import subprocess
import tempfile
import threading
import time

PROJECT_ROOT = Path(__file__).absolute().parents[1]
R_ROOT = Path("R:/")
ROOT = R_ROOT if (R_ROOT / "tests").is_dir() and (R_ROOT / "install/bin/ffmpeg.exe").is_file() else PROJECT_ROOT
SAMPLES = ROOT / "samples/jpeg2000"
FFMPEG = ROOT / "install/bin/ffmpeg.exe"
OPJ = ROOT / "msys64/ucrt64/bin/opj_compress.exe"
RESULTS = ROOT / "tests/results/jpeg2000_extended"
TEMP_ROOT = ROOT / "tmp"
FORMATS = (
    "gbrp12le", "yuv420p", "yuv420p10le", "yuv422p", "yuv422p10le",
    "yuv444p", "yuv444p10le", "yuv444p16le", "yuva420p",
)


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def run(args, data=None, timeout=120):
    result = subprocess.run([str(arg) for arg in args], input=data,
                            capture_output=True, timeout=timeout,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    require(result.returncode == 0,
            f"{Path(args[0]).name} exit={result.returncode}: {result.stderr.decode(errors='replace')[-2000:]}")
    return result.stdout, result.stderr.decode(errors="replace")


def fixture(fmt):
    return SAMPLES / "zc_10s" / f"test_10s_{fmt}.mkv"


def decode_args(path, frames, hardware=False, level="error", color_hint=None):
    args = [FFMPEG, "-hide_banner", "-nostdin", "-nostats", "-loglevel", level]
    if hardware:
        args += ["-hwaccel", "cuda", "-hwaccel_output_format", "cuda"]
    args += ["-c:v", "jpeg2000_nvjpeg"]
    if color_hint:
        args += ["-jp2_yuv_hint", color_hint]
    return args + ["-i", path, "-map", "0:v:0",
                   "-frames:v", str(frames), "-an"]

def verify_cuda_log(log, path):
    require(re.search(r"\bpixfmt:cuda\b", log), f"{path.name}: actual CUDA output missing")
    contexts = re.findall(r"\[jpeg2000_nvjpeg @ ([^]]+)\] nvjpeg2k: using CUDA context supplied by FFmpeg hw device", log)
    require(contexts, f"{path.name}: supplied CUDA context evidence missing")
    for context in contexts:
        require(f"[jpeg2000_nvjpeg @ {context}] nvjpeg2k: transfer counters:" not in log,
                f"{path.name}: unexpected decoder transfer fallback")


def hashes(path, fmt, frames, hardware=False, color_hint=None):
    args = decode_args(path, frames, hardware, "verbose" if hardware else "error", color_hint)
    if hardware:
        args += ["-vf", f"hwdownload,format={fmt}"]
    data, log = run(args + ["-pix_fmt", "+" + fmt, "-f", "framehash", "-hash", "sha256", "-"])
    records = [line.split(b",")[-1].strip() for line in data.splitlines()
               if re.match(rb"^\s*\d+,", line)]
    require(len(records) == frames, f"{path.name}: expected {frames} hashes, got {len(records)}")
    require(all(re.fullmatch(rb"[0-9a-f]{64}", record) for record in records),
            f"{path.name}: invalid SHA-256 frame record")
    if hardware:
        verify_cuda_log(log, path)
    return records


def t35(_):
    def check_fmt(fmt):
        path = fixture(fmt)
        require(path.is_file(), f"missing fixture {path}")
        require(hashes(path, fmt, 6) == hashes(path, fmt, 6, True), f"{fmt}: pixel hash mismatch")
        return fmt

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        for fmt in pool.map(check_fmt, FORMATS):
            print(f"T35 PASS {fmt}: 6 identical CUDA/system frames")


def t39(_):
    formats = ("gbrp12le", "yuv420p10le", "yuv444p")
    expected = {fmt: hashes(fixture(fmt), fmt, 24, True) for fmt in formats}
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(formats)) as pool:
        futures = {fmt: pool.submit(hashes, fixture(fmt), fmt, 24, True) for fmt in formats}
        for fmt in formats:
            require(futures[fmt].result() == expected[fmt], f"{fmt}: concurrent output differs")
            print(f"T39 PASS {fmt}: concurrent hash parity (24 frames)")


def encode_raw(path, fmt, width, height, data):
    run([FFMPEG, "-hide_banner", "-v", "error", "-y", "-f", "rawvideo",
         "-pix_fmt", fmt, "-s", f"{width}x{height}", "-i", "-", "-frames:v", "1",
         "-c:v", "jpeg2000", "-pred", "dwt53", "-format", "j2k", path], data)


def raw_decode(path, fmt, frames=1):
    data, _ = run(decode_args(path, frames) + ["-pix_fmt", fmt, "-f", "rawvideo", "-"])
    return data


def t41(work):
    width, height = 65, 49
    for precision in range(8, 17):
        maximum = (1 << precision) - 1
        values = [(i * 37 + i // width * 19) % (maximum + 1) for i in range(width * height)]
        values[0], values[1] = 0, maximum
        pgm = work / f"gray{precision}.pgm"
        j2k = work / f"gray{precision}.j2k"
        pixels = bytes(values) if precision == 8 else struct.pack(f">{len(values)}H", *values)
        pgm.write_bytes(f"P5\n{width} {height}\n{maximum}\n".encode() + pixels)
        run([OPJ, "-i", pgm, "-o", j2k, "-n", "5"])
        depth = next(d for d in (8, 10, 12, 16) if d >= precision)
        fmt = "gray" if depth == 8 else f"gray{depth}le"
        output_max = (1 << depth) - 1
        expected = [(value * output_max + maximum // 2) // maximum for value in values]
        expected_bytes = bytes(expected) if depth == 8 else struct.pack(f"<{len(expected)}H", *expected)
        actual = raw_decode(j2k, fmt)
        require(actual == expected_bytes, f"{precision}-bit gray differs from known samples")
        print(f"T41 PASS {precision}-bit -> {fmt}: {len(values)} exact samples")


def t42(work):
    width, height = 67, 51
    for fmt, components in (("rgba", 4), ("ya8", 2)):
        data = bytes((x * 11 + y * 17 + channel * 41) % 256
                     for y in range(height) for x in range(width) for channel in range(components))
        path = work / f"odd_{fmt}.j2k"
        encode_raw(path, fmt, width, height, data)
        actual = raw_decode(path, fmt)
        require(actual == data, f"{fmt}: odd-size color/alpha samples differ from input")
        print(f"T42 PASS {fmt}: exact {width}x{height} samples including alpha")
    fmt = "yuva420p"
    require(hashes(fixture(fmt), fmt, 6) == hashes(fixture(fmt), fmt, 6, True),
            "YUVA420 CUDA alpha differs from system output")
    print("T42 PASS YUVA420P: 6 frames including alpha")


def gpu_memory(pid):
    try:
        result = subprocess.run(["nvidia-smi", "--query-compute-apps=pid,used_gpu_memory",
                                 "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=5)
        for line in result.stdout.splitlines():
            fields = [item.strip() for item in line.split(",")]
            if len(fields) == 2 and fields[0] == str(pid) and fields[1].isdigit():
                return int(fields[1])
    except (OSError, subprocess.TimeoutExpired):
        pass
    return None


class ProcessMemory(ctypes.Structure):
    _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong)] + [
        (name, ctypes.c_size_t) for name in (
            "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
            "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage", "QuotaNonPagedPoolUsage",
            "PagefileUsage", "PeakPagefileUsage", "PrivateUsage")]


def private_mib(pid):
    kernel = ctypes.windll.kernel32
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel.OpenProcess(0x1000 | 0x10, False, pid)
    if not handle:
        return None
    try:
        memory = ProcessMemory()
        memory.cb = ctypes.sizeof(memory)
        api = ctypes.windll.psapi.GetProcessMemoryInfo
        api.argtypes = [ctypes.c_void_p, ctypes.POINTER(ProcessMemory), ctypes.c_ulong]
        if api(handle, ctypes.byref(memory), memory.cb):
            return round(memory.PrivateUsage / (1024 * 1024), 2)
        return None
    finally:
        kernel.CloseHandle(handle)


def t38(work, seconds):
    path = fixture("gbrp12le")
    args = [FFMPEG, "-hide_banner", "-nostdin", "-nostats", "-v", "verbose",
            "-stream_loop", "-1", "-re", "-hwaccel", "cuda", "-hwaccel_output_format",
            "cuda", "-c:v", "jpeg2000_nvjpeg", "-i", path, "-t", str(seconds),
            "-map", "0:v:0", "-an", "-progress", "pipe:1", "-f", "null", "-"]
    samples = []
    log_path = work / "soak.log"
    started = time.monotonic()
    decoder_log = work / "soak-decoder.log"
    with log_path.open("wb") as progress_log, decoder_log.open("wb") as log:
        process = subprocess.Popen([str(a) for a in args], stdout=progress_log, stderr=log)
        try:
            while process.poll() is None:
                require(time.monotonic() - started < seconds + 30, "soak timeout")
                samples.append({"seconds": round(time.monotonic() - started, 2),
                                "private_mib": private_mib(process.pid),
                                "gpu_mib": gpu_memory(process.pid)})
                time.sleep(min(2, seconds / 10))
            require(process.returncode == 0, f"soak exit={process.returncode}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    progress = log_path.read_text(errors="replace")
    verify_cuda_log(decoder_log.read_text(errors="replace"), path)
    frames = [int(value) for value in re.findall(r"(?m)^frame=(\d+)", progress)]
    require("progress=end" in progress and frames and frames[-1] >= int(seconds * 23),
            "soak ran too few frames")
    tail = [s for s in samples if s["seconds"] >= min(10, seconds / 3)]
    ram = [s["private_mib"] for s in tail if s["private_mib"] is not None]
    gpu = [s["gpu_mib"] for s in tail if s["gpu_mib"] is not None]
    require(len(ram) >= 3, "insufficient RAM samples")
    ram_growth = max(ram) - min(ram)
    gpu_growth = max(gpu) - min(gpu) if len(gpu) >= 3 else None
    report = {"duration_seconds": seconds, "frames": frames[-1], "ram_range_mib": ram_growth,
              "gpu_range_mib": gpu_growth, "gpu_note": "per-process NVIDIA telemetry" if gpu_growth is not None
              else "per-process VRAM unavailable (common under WDDM)", "samples": samples}
    write_report("t38", report)
    require(ram_growth <= 128, f"RAM range exceeded 128 MiB: {ram_growth}")
    require(gpu_growth is None or gpu_growth <= 128, f"VRAM range exceeded 128 MiB: {gpu_growth}")
    print(f"T38 PASS: {frames[-1]} frames, RAM range {ram_growth:.2f} MiB; VRAM {gpu_growth}")


def write_report(name, report):
    RESULTS.mkdir(parents=True, exist_ok=True)
    (RESULTS / f"{name}.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


def t43(_):
    path = fixture("gbrp12le")
    frames = 120
    report = {}
    for label, hardware in (("system", False), ("cuda", True)):
        elapsed = []
        interarrival = []
        for _ in range(3):
            args = decode_args(path, frames, hardware, "verbose" if hardware else "error")
            if hardware:
                args += ["-vf", "hwdownload,format=gbrp12le"]
            args += ["-pix_fmt", "+gbrp12le", "-flush_packets", "1", "-f", "framehash", "-"]
            start = time.perf_counter()
            timestamps = []
            with tempfile.TemporaryFile() as err:
                with subprocess.Popen([str(a) for a in args], stdout=subprocess.PIPE, stderr=err) as process:
                    def record_frames():
                        for line in process.stdout:
                            if re.match(rb"^\s*\d+,", line):
                                timestamps.append(time.perf_counter())

                    reader = threading.Thread(target=record_frames)
                    reader.start()
                    try:
                        exit_code = process.wait(timeout=30)
                    finally:
                        if process.poll() is None:
                            process.kill()
                            process.wait()
                        reader.join()
                err.seek(0)
                stderr = err.read().decode(errors="replace")
                require(exit_code == 0 and len(timestamps) == frames,
                        f"{label}: incomplete benchmark (exit={exit_code}): {stderr[-1200:]}")
                if hardware:
                    verify_cuda_log(stderr, path)
            elapsed.append(time.perf_counter() - start)
            interarrival.extend((b - a) * 1000 for a, b in zip(timestamps, timestamps[1:]))
        report[label] = {"wall_seconds": elapsed, "median_fps": frames / statistics.median(elapsed),
                         "median_frame_output_interval_ms": statistics.median(interarrival),
                         "p95_frame_output_interval_ms": sorted(interarrival)[int(.95 * (len(interarrival)-1))]}
    report["note"] = "Includes GPU download on hardware path and hashing/output overhead; frame output interval is not isolated GPU latency."
    write_report("t43", report)
    print("T43 PASS: measured three runs per path; " + json.dumps(report))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("test", choices=("35", "38", "39", "41", "42", "43"))
    parser.add_argument("--seconds", type=int, default=120)
    args = parser.parse_args()
    require(args.seconds >= 15, "soak duration must be at least 15 seconds")
    tests = {"35": t35, "39": t39, "41": t41, "42": t42, "43": t43}
    TEMP_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="jpeg2000-test-", dir=TEMP_ROOT) as directory:
        work = Path(directory)
        if args.test == "38":
            t38(work, args.seconds)
        else:
            tests[args.test](work)


if __name__ == "__main__":
    main()
