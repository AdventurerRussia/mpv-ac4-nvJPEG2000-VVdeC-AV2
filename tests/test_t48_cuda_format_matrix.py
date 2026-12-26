"""T48: generated JPEG 2000 format matrix, comparing production CUDA and RAM frames."""
import argparse
import base64
import concurrent.futures
import ctypes
from jpeg2000_extended import FFMPEG, OPJ, TEMP_ROOT, ROOT, hashes, require, run, write_report
from pathlib import Path
import re
import shutil
import struct
import tempfile
import os

CASES = [
    ("gbrp", 8),
    ("gbrap", 8),
    ("ya8", 8),
    ("gray", 8),
    ("yuv420p", 8),
    ("yuv422p", 8),
    ("yuv444p", 8),
    ("yuva420p", 8),
    ("yuva422p", 8),
    ("yuva444p", 8),
    ("gbrp10le", 10),
    ("gbrap10le", 10),
    ("gray10le", 10),
    ("yuv420p10le", 10),
    ("yuv422p10le", 10),
    ("yuv444p10le", 10),
    ("yuva420p10le", 10),
    ("yuva422p10le", 10),
    ("yuva444p10le", 10),
    ("gbrp12le", 12),
    ("gbrap12le", 12),
    ("gray12le", 12),
    ("yuv420p12le", 12),
    ("yuv422p12le", 12),
    ("yuv444p12le", 12),
    ("yuva422p12le", 12),
    ("yuva444p12le", 12),
    ("gbrp16le", 16),
    ("gbrap16le", 16),
    ("ya16le", 16),
    ("gray16le", 16),
    ("yuv420p16le", 16),
    ("yuv422p16le", 16),
    ("yuv444p16le", 16),
    ("yuva420p16le", 16),
    ("yuva422p16le", 16),
    ("yuva444p16le", 16),
    ("xyz12le", 12),
]

CASES += [(fmt, precision) for fmt, depth in CASES.copy() if fmt != "xyz12le"
          for precision in ({8: [7], 10: [9], 12: [11], 16: [13, 14, 15]}[depth])]
CASES += [("yuva420p16le", 11), ("yuva420p16le", 12)]
CASES += [("ya8", precision) for precision in range(1, 7)]
CASES += [("ya16le", precision) for precision in range(9, 13)]


def odd_fixture_encoder(work):
    executable = work / "jpeg2000_fixture_encode.exe"
    if not executable.is_file():
        toolchain = ROOT / "msys64/ucrt64"
        includes = sorted((toolchain / "include").glob("openjpeg-*"))
        require(len(includes) == 1, "expected one OpenJPEG include directory")
        # The test helper needs only Windows system DLLs at runtime.
        run([toolchain / "bin/gcc.exe", "-std=c11", "-O2", "-static", "-DOPJ_STATIC", "-I", includes[0],
             ROOT / "tests/jpeg2000_fixture_encode.c", "-L", toolchain / "lib",
             "-lopenjp2", "-o", executable])
    return executable


def generate(path, fmt, depth, width=80, height=64):
    if fmt == "xyz12le":
        source = (ROOT / "tests/test_t24_xyz12_colorimetry.c").read_text()
        match = re.search(r"static const char dcp_xyz12_base64\[\]\s*=(.*?);", source, re.DOTALL)
        require(match is not None, "embedded DCP XYZ12 fixture is missing")
        encoded = "".join(re.findall(r'"([A-Za-z0-9+/=]+)"', match.group(1)))
        codestream = path.with_suffix(".j2k")
        codestream.write_bytes(base64.b64decode(encoded, validate=True))
        run([FFMPEG, "-hide_banner", "-v", "error", "-y", "-f", "j2k_pipe",
             "-framerate", "1", "-i", codestream, "-frames:v", "1",
             "-c:v", "copy", path])
        return

    is_alpha = fmt.startswith(("gbrap", "yuva"))
    is_ya = fmt.startswith("ya")
    yuv = fmt.startswith("yuv")
    components = 1 if fmt.startswith("gray") else 2 if is_ya else 4 if is_alpha else 3
    subsampling = [(1,1)] * components
    if yuv:
        factors = {"420": (2,2), "422": (2,1), "440": (1,2), "444": (1,1)}
        sub = factors[fmt[4:7] if is_alpha else fmt[3:6]]
        subsampling[1:3] = [sub, sub]
    planes = []
    maximum = (1 << depth) - 1
    for c, (dx,dy) in enumerate(subsampling):
        plane_width, plane_height = (width + dx - 1) // dx, (height + dy - 1) // dy
        values = [(i*17 + c*91 + i//plane_width*7) & maximum
                  for i in range(plane_width*plane_height)]
        planes.append(bytes(values) if depth <= 8 else struct.pack(f"<{len(values)}H", *values))
    colors = ["-colorspace", "smpte170m", "-color_range", "pc"] if yuv else []
    expected_depth = 12 if fmt == "xyz12le" else (8 if not fmt.endswith("le") else int(fmt[-4:-2]))
    if depth != expected_depth or fmt in ("yuva422p12le", "yuva444p12le") or is_ya:
        codestream = path.with_suffix(".j2k")
        if components == 1:
            # PGX carries the exact precision and also supports odd dimensions.
            pgx = path.with_suffix(".pgx")
            pixels = bytes(values) if depth <= 8 else struct.pack(f">{len(values)}H", *values)
            pgx.write_bytes(f"PG ML + {depth} {width} {height}\n".encode() + pixels)
            run([OPJ, "-i", pgx, "-o", codestream, "-n", "4", "-mct", "0"])
        elif components == 3 and width % 2 and height % 2:
            # opj_compress's raw reader rejects three planes when both
            # dimensions are odd. Use the same encoder through its image API.
            dx, dy = subsampling[1]
            run([odd_fixture_encoder(path.parent), codestream, width, height, depth, dx, dy],
                b"".join(planes))
        else:
            raw = path.with_suffix(".rawl")
            raw.write_bytes(b"".join(planes))
            sampling = ":".join(f"{x}x{y}" for x,y in subsampling)
            run([OPJ, "-i", raw, "-o", codestream, "-F",
                 f"{width},{height},{components},{depth},u@{sampling}", "-n", "4", "-mct", "0"])
        run([FFMPEG, "-hide_banner", "-v", "error", "-y", "-i", codestream,
             "-c:v", "copy", *colors, path])
    else:
        data = b"".join(planes)
        run([FFMPEG, "-hide_banner", "-v", "error", "-y", "-f", "rawvideo",
             "-pix_fmt", fmt, "-s", f"{width}x{height}", "-i", "-", "-frames:v", "1",
             "-c:v", "jpeg2000", "-pred", "dwt53", "-format", "j2k", *colors, path], data)

def main():
    if os.name == "nt":
        # A loader or worker failure must reach the test runner as an exit
        # code without opening a modal dialog in the user's session.
        set_error_mode = ctypes.windll.kernel32.SetErrorMode
        inherited = ctypes.windll.kernel32.GetErrorMode()
        set_error_mode(inherited | 0x0001 | 0x0002 | 0x8000)
    failures = []
    TEMP_ROOT.mkdir(parents=True, exist_ok=True)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--odd", action="store_true")
    parser.add_argument("--exact", action="store_true")
    parser.add_argument("--player", action="store_true")
    parser.add_argument("formats", nargs="*")
    options = parser.parse_args()
    selected = set(options.formats)
    unknown = selected - {fmt for fmt, _ in CASES}
    if unknown:
        parser.error("unknown formats: " + ", ".join(sorted(unknown)))
    odd, exact, player = options.odd, options.exact, options.player
    cases = [(fmt, d) for fmt,d in CASES if not selected or fmt in selected]
    if exact:
        cases = [(fmt, d) for fmt, d in cases
                 if d == (12 if fmt == "xyz12le" else (int(fmt[-4:-2]) if fmt.endswith("le") else 8))]
    require(cases, "No matching formats")
    with tempfile.TemporaryDirectory(prefix="jpeg2000-matrix-", dir=TEMP_ROOT) as directory:
        work = Path(directory)
        if player:
            runtime = work / "player"
            runtime.mkdir()
            for dll in (ROOT / "MPV PLAYER AC-4").glob("*.dll"):
                shutil.copy2(dll, runtime / dll.name)
            mpv = runtime / "mpv.exe"
            shutil.copy2(ROOT / "mpv-build-cuda-short/mpv.exe", mpv)
        def run_case(item):
            fmt, depth = item
            path = work / f"{fmt}-{depth}.mkv"
            log = path.with_suffix(".log")
            try:
                generate(path, fmt, depth, 81 if odd else 80, 65 if odd else 64)
                # The generated YCbCr codestream has no JP2 color box; its
                # known interpretation is provided explicitly for both paths.
                hint = "container" if fmt.startswith("yuv") else None
                require(hashes(path, fmt, 1, color_hint=hint) ==
                        hashes(path, fmt, 1, True, color_hint=hint), "frame hash mismatch")
                if player:
                    player_hint = ["--vd-lavc-o=jp2_yuv_hint=container"] if hint else []
                    run([mpv, "--no-config", "--load-scripts=no", "--vd=jpeg2000_nvjpeg",
                                      "--hwdec=nvdec", "--hwdec-codecs=all", "--vo=gpu-next", "--gpu-api=d3d11",
                                      "--gpu-context=d3d11", "--window-minimized=yes", "--audio=no", "--osc=no",
                                      "--nvapi-power=off", "--idle=no", "--keep-open=no", "--frames=1",
                                      "--image-display-duration=0.2",
                                      "--msg-level=all=v,vo/gpu-next/cuda=trace", f"--log-file={log}",
                                      *player_hint, path])
                    text = log.read_text(errors="replace")
                    if fmt == "xyz12le":
                        require("CUDA XYZ12 -> rgba64 GPU conversion enabled for rendering." in text and
                                "VO: [gpu-next]" in text,
                                "XYZ12 was not converted to a renderer-supported GPU texture")
                        require("transfer counters:" not in text and "DtoH calls=" not in text and
                                "CPU pack calls=" not in text,
                                "XYZ12 playback used a host transfer or CPU pack fallback")
                    require(("cuda[" in text if fmt != "xyz12le" else
                             ("CUDA XYZ12 -> rgba64 GPU conversion enabled for rendering." in text)) and
                            "Calling cu->cuMemcpy2DAsync" in text and "Calling cuGraphicsUnmapResources" in text and
                            "finished playback, success" in text and
                            "CUDA_ERROR_" not in text and
                            "Initializing texture for hardware decoding failed" not in text and
                            "Failed mapping frame" not in text and
                            "Mapping hardware decoded surface failed" not in text,
                            "mpv did not present a CUDA frame")
                    map_count = text.count("Calling cuGraphicsMapResources")
                    copy_count = text.count("Calling cu->cuMemcpy2DAsync")
                    unmap_count = text.count("Calling cuGraphicsUnmapResources")
                    require(map_count > 0 and map_count == copy_count == unmap_count,
                            f"CUDA/D3D11 mapping operations are unbalanced: map={map_count}, "
                            f"copy={copy_count}, unmap={unmap_count}")
                return (fmt, depth, None)
            except Exception as error:
                if player:
                    failure_artifacts = ROOT / "tests/results/jpeg2000_extended/t48-player-failure"
                    failure_artifacts.mkdir(parents=True, exist_ok=True)
                    if path.is_file():
                        shutil.copy2(path, failure_artifacts / path.name)
                    if log.is_file():
                        shutil.copy2(log, failure_artifacts / log.name)
                return (fmt, depth, str(error))

        # Pre-build the odd fixture encoder once if needed before fanning out.
        if odd:
            odd_fixture_encoder(work)
        # The default matrix only hashes frames through FFmpeg.  Ten independent
        # workers keep fixture generation and the short system/CUDA probes
        # overlapped without changing the cases or their assertions.  Player
        # mode stays at two workers because each case owns a D3D11 presentation
        # process and the lower concurrency avoids GPU surface contention.
        workers = 2 if player else min(10, len(cases))
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            for fmt, depth, error in pool.map(run_case, cases):
                if error is None:
                    print(f"T48 PASS {fmt} ({depth}-bit source)", flush=True)
                else:
                    failures.append({"format": fmt, "precision": depth, "error": error})
                    print(f"T48 FAIL {fmt} ({depth}-bit): {error}", flush=True)
    report_name = "t48" + ("-odd" if odd else "") + ("-exact" if exact else "")
    report_name += ("-targeted" if selected else "") + ("-player" if player else "")
    write_report(report_name, {"tested": len(cases), "passed": len(cases) - len(failures), "failures": failures, "player": player})
    require(not failures, f"{len(failures)} format(s) failed")
if __name__ == "__main__":
    main()
