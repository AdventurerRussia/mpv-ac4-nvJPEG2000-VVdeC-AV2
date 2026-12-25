"""Regression: maximum JPEG 2000 grayscale sample must display as white.

Run with the project's Windows Python. Requires OpenJPEG tools, the installed
FFmpeg runtime, an NVIDIA GPU and nvJPEG2000. Exit 1 demonstrates the bug.
"""
import concurrent.futures
from pathlib import Path
import subprocess
import struct
import sys
import tempfile

ROOT = Path(__file__).absolute().parent.parent
FFMPEG = ROOT / 'install/bin/ffmpeg.exe'
COMPRESS = ROOT / 'msys64/ucrt64/bin/opj_compress.exe'
DECOMPRESS = ROOT / 'msys64/ucrt64/bin/opj_decompress.exe'
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def run(args):
    result = subprocess.run([str(x) for x in args], capture_output=True,
                            creationflags=FLAGS, timeout=60)
    if result.returncode:
        raise RuntimeError(f'{args[0]} returned {result.returncode}: '
                           + result.stderr.decode(errors='replace')[-3000:])
    return result


def main():
    failures = 0
    with tempfile.TemporaryDirectory(prefix='jpeg2000-low-precision-', dir=ROOT / 'tmp') as name:
        work = Path(name)

        def check_gpu_precision(precision):
            case_dir = work / f'gpu-{precision}'
            case_dir.mkdir(exist_ok=True)
            local_fails = 0
            lines = []
            maximum = (1 << precision) - 1
            output_depth = 8 if precision <= 8 else 10 if precision <= 10 else 12 if precision <= 12 else 16
            output_format = {8: 'gray', 10: 'gray10le', 12: 'gray12le', 16: 'gray16le'}[output_depth]
            values = [0, maximum, 1, maximum // 3, maximum // 2, maximum - 1]
            values = (values * 683)[:4096]
            pixels = bytes(values) if precision <= 8 else struct.pack('>4096H', *values)
            raw, encoded, reference = (case_dir / f'test.{suffix}' for suffix in ('raw', 'j2k', 'pgm'))
            raw.write_bytes(pixels)
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-F',
                 f'64,64,1,{precision},u'])
            stream = encoded.read_bytes()
            assert (stream[stream.index(b'\xff\x51') + 40] & 127) + 1 == precision
            run([DECOMPRESS, '-i', encoded, '-o', reference])
            pgm = reference.read_bytes()
            expected_header = f'64 64\n{maximum}\n'.encode()
            end_header = pgm.index(expected_header) + len(expected_header)
            assert pgm[end_header:] == pixels, 'OpenJPEG reference samples differ'
            for path in ('sysmem', 'cuda'):
                args = [FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1']
                if path == 'cuda':
                    args += ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda']
                args += ['-c:v', 'jpeg2000_nvjpeg', '-i', encoded, '-frames:v', '1']
                if path == 'cuda':
                    args += ['-vf', f'hwdownload,format={output_format}']
                result = run(args + ['-pix_fmt', output_format, '-f', 'rawvideo', '-'])
                log = result.stderr.decode(errors='replace')
                if 'GPU JPEG 2000 decoder ready' not in log or 'falling back' in log.lower():
                    raise RuntimeError('GPU decoding not demonstrated: ' + log[-3000:])
                if path == 'cuda' and 'using CUDA frame planes' not in log:
                    raise RuntimeError('CUDA frame path not demonstrated: ' + log[-3000:])
                output_maximum = (1 << output_depth) - 1
                normalized = [(v * output_maximum + maximum // 2) // maximum for v in values]
                expected = bytes(normalized) if output_depth == 8 else struct.pack('<4096H', *normalized)
                if result.stdout != expected:
                    local_fails += 1
                    observed = list(result.stdout) if output_depth == 8 else [x[0] for x in struct.iter_unpack('<H', result.stdout)]
                    lines.append(f'FAIL {precision}-bit {path} -> {output_format}: expected {sorted(set(normalized))}, '
                                 f'got {sorted(set(observed))}, {len(result.stdout)} bytes')
                else:
                    lines.append(f'PASS {precision}-bit {path}')
            return local_fails, lines

        def check_sw_precision(precision):
            case_dir = work / f'sw-{precision}'
            case_dir.mkdir(exist_ok=True)
            maximum = (1 << precision) - 1
            values = [0, maximum, 1, maximum // 3, maximum // 2, maximum - 1]
            values = (values * 683)[:4096]
            raw, encoded = case_dir / 'test.raw', case_dir / 'test.j2k'
            raw.write_bytes(bytes(values) if precision <= 8 else struct.pack('>4096H', *values))
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-d', '1,1',
                 '-F', f'64,64,1,{precision},u'])
            depth = 8 if precision <= 8 else 16
            fmt = 'gray' if depth == 8 else 'gray16le'
            result = run([FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1',
                          '-c:v', 'jpeg2000_nvjpeg', '-i', encoded, '-frames:v', '1',
                          '-pix_fmt', '+' + fmt, '-f', 'rawvideo', '-'])
            log = result.stderr.decode(errors='replace')
            if 'non-zero image/tile offset' not in log or 'using software jpeg2000' not in log:
                raise RuntimeError('software fallback path not demonstrated')
            out_max = (1 << depth) - 1
            normalized = [(v * out_max + maximum // 2) // maximum for v in values]
            expected = bytes(normalized) if depth == 8 else struct.pack('<4096H', *normalized)
            if result.stdout != expected:
                return 1, [f'FAIL {precision}-bit software fallback: normalized samples differ']
            return 0, [f'PASS {precision}-bit software fallback']

        def check_limited_controls():
            case_dir = work / 'limited'
            case_dir.mkdir(exist_ok=True)
            raw, encoded = case_dir / 'test.raw', case_dir / 'test.j2k'
            local_fails = 0
            lines = []
            values = list(range(16)) * 256
            raw.write_bytes(bytes(values))
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-F', '64,64,1,4,u'])
            for path in ('sysmem', 'cuda'):
                args = [FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1']
                if path == 'cuda':
                    args += ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda']
                args += ['-color_range', 'tv', '-c:v', 'jpeg2000_nvjpeg', '-i', encoded, '-frames:v', '1']
                if path == 'cuda':
                    args += ['-vf', 'hwdownload,format=gray']
                result = run(args + ['-pix_fmt', 'gray', '-f', 'rawvideo', '-'])
                log = result.stderr.decode(errors='replace')
                if 'GPU JPEG 2000 decoder ready' not in log or (path == 'cuda' and 'using CUDA frame planes' not in log):
                    raise RuntimeError(f'{path} limited-range GPU path not demonstrated')
                if result.stdout != bytes(v << 4 for v in values):
                    local_fails += 1
                    lines.append(f'FAIL 4-bit limited-range {path}: code values changed')
                else:
                    lines.append(f'PASS 4-bit limited-range {path}')
            run([COMPRESS, '-i', raw, '-o', encoded, '-n', '5', '-d', '1,1', '-F', '64,64,1,4,u'])
            result = run([FFMPEG, '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1',
                          '-color_range', 'tv', '-c:v', 'jpeg2000_nvjpeg', '-i', encoded,
                          '-frames:v', '1', '-pix_fmt', '+gray', '-f', 'rawvideo', '-'])
            log = result.stderr.decode(errors='replace')
            if 'non-zero image/tile offset' not in log or 'using software jpeg2000' not in log:
                raise RuntimeError('limited-range software fallback not demonstrated')
            if result.stdout != bytes(v << 4 for v in range(16)) * 256:
                local_fails += 1
                lines.append('FAIL 4-bit limited-range software fallback: code values changed')
            else:
                lines.append('PASS 4-bit limited-range software fallback')
            return local_fails, lines

        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
            tasks = ([pool.submit(check_gpu_precision, p) for p in range(1, 17)] +
                     [pool.submit(check_sw_precision, p) for p in range(1, 17)] +
                     [pool.submit(check_limited_controls)])
            for future in tasks:
                local_fails, lines = future.result()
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
