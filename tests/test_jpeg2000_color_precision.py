"""Check RGB and alpha expansion and YUV code values on both GPU paths."""
import concurrent.futures
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).absolute().parent.parent
FFMPEG = ROOT / 'install/bin/ffmpeg.exe'
COMPRESS = ROOT / 'msys64/ucrt64/bin/opj_compress.exe'
DECOMPRESS = ROOT / 'msys64/ucrt64/bin/opj_decompress.exe'
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
COUNT = 64 * 64


def run(args):
    result = subprocess.run([str(x) for x in args], capture_output=True,
                            creationflags=FLAGS, timeout=60)
    if result.returncode:
        raise RuntimeError(f'{args[0]} returned {result.returncode}: '
                           + result.stderr.decode(errors='replace')[-3000:])
    return result


def sample_bytes(values, depth):
    return bytes(values) if depth <= 8 else struct.pack(f'<{len(values)}H', *values)


def main():
    failures = 0
    with tempfile.TemporaryDirectory(prefix='jpeg2000-color-precision-', dir=ROOT / 'tmp') as name:
        work = Path(name)

        def check_case(item):
            precision, components = item
            case_dir = work / f'p{precision}-c{components}'
            case_dir.mkdir(exist_ok=True)
            local_fails = 0
            lines = []
            maximum = (1 << precision) - 1
            pattern = [0, maximum, 1, maximum // 3, maximum // 2, maximum - 1]
            planes = [[pattern[(x + c) % len(pattern)] for x in range(COUNT)]
                      for c in range(components)]
            raw, encoded, reference = (case_dir / f'test.{suffix}' for suffix in ('rawl', 'j2k', 'reference.rawl'))
            raw.write_bytes(b''.join(sample_bytes(p, precision) for p in planes))
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-mct', '0', '-F',
                 f'64,64,{components},{precision},u'])
            run([DECOMPRESS, '-i', encoded, '-o', reference])
            if reference.read_bytes() != raw.read_bytes():
                raise RuntimeError('OpenJPEG reference component values differ')
            depth = (8 if precision <= 8 else 16) if components == 2 else next(d for d in (8, 10, 12, 16) if d >= precision)
            if components == 2:
                fmt = 'ya8' if depth == 8 else 'ya16le'
            elif components == 3:
                fmt = 'gbrp' if depth == 8 else f'gbrp{depth}le'
            else:
                fmt = 'yuva444p' if depth == 8 else f'yuva444p{depth}le'
            output_max = (1 << depth) - 1
            scaled = [[(v * output_max + maximum // 2) // maximum for v in p] for p in planes]
            if components == 2:
                expected_values = [v for pair in zip(*scaled) for v in pair]
            elif components == 3:
                expected_values = scaled[1] + scaled[2] + scaled[0]
            else:
                expected_values = [v << (depth - precision) for p in planes[:3] for v in p] + scaled[3]
            expected = sample_bytes(expected_values, depth)
            for path in ('sysmem', 'cuda'):
                args = [FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1']
                if path == 'cuda':
                    args += ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda']
                args += ['-c:v', 'jpeg2000_nvjpeg']
                if components == 4:
                    args += ['-jp2_yuv_hint', 'container', '-colorspace', 'smpte170m']
                args += ['-i', encoded, '-frames:v', '1']
                if path == 'cuda':
                    args += ['-vf', f'hwdownload,format={fmt}']
                result = run(args + ['-pix_fmt', '+' + fmt, '-f', 'rawvideo', '-'])
                log = result.stderr.decode(errors='replace')
                if 'GPU JPEG 2000 decoder ready' not in log or (path == 'cuda' and 'using CUDA frame planes' not in log):
                    raise RuntimeError(f'{fmt} {path}: GPU path not demonstrated')
                if result.stdout != expected:
                    local_fails += 1
                    lines.append(f'FAIL {precision}-bit {fmt} {path}: normalized components differ')
                else:
                    lines.append(f'PASS {precision}-bit {fmt} {path}')
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-mct', '0',
                 '-d', '1,1', '-F', f'64,64,{components},{precision},u'])
            fallback_depth = 8 if precision <= 8 else 16
            fallback_fmt = (('ya8' if fallback_depth == 8 else 'ya16le') if components == 2
                            else ('gbrp' if fallback_depth == 8 else 'gbrp16le') if components == 3
                            else ('rgba' if fallback_depth == 8 else 'rgba64le'))
            fallback_max = (1 << fallback_depth) - 1
            fallback_scaled = [[(v * fallback_max + maximum // 2) // maximum for v in p] for p in planes]
            if components in (2, 4):
                fallback_values = [v for pair in zip(*fallback_scaled) for v in pair]
            else:
                fallback_values = fallback_scaled[1] + fallback_scaled[2] + fallback_scaled[0]
            result = run([FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1',
                          '-c:v', 'jpeg2000_nvjpeg', '-i', encoded, '-frames:v', '1',
                          '-pix_fmt', fallback_fmt, '-f', 'rawvideo', '-'])
            log = result.stderr.decode(errors='replace')
            if 'non-zero image/tile offset' not in log or 'using software jpeg2000' not in log:
                raise RuntimeError('software fallback path not demonstrated')
            if result.stdout != sample_bytes(fallback_values, fallback_depth):
                local_fails += 1
                lines.append(f'FAIL {precision}-bit {fallback_fmt} software fallback: normalized components differ')
            else:
                lines.append(f'PASS {precision}-bit {fallback_fmt} software fallback')
            return local_fails, lines

        cases = [(p, c) for p in (1, 7, 9, 13, 16) for c in (2, 3, 4)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
            for local_fails, lines in pool.map(check_case, cases):
                failures += local_fails
                for line in lines:
                    print(line)
    return 1 if failures else 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as exc:
        print(f'TEST ERROR: {exc}', file=sys.stderr)
        sys.exit(2)
