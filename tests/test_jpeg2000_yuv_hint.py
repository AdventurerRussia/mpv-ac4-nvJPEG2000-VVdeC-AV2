"""Check explicit container YCbCr and default RGB interpretation of raw J2K.

Requires the installed FFmpeg runtime, NVIDIA GPU and generated YCbCr fixture.
The native decoder's RGB bytes are used as independent component values, not
as a display-color reference for this YCbCr source.
"""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).absolute().parent.parent
FFMPEG = ROOT / 'install/bin/ffmpeg.exe'
INPUT = ROOT / 'samples/jpeg2000/generated/ycbcr_mct0_bt709.mkv'
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
WIDTH, HEIGHT = 320, 180


def decode(codec, hint=None, cuda=False):
    args = [str(FFMPEG), '-hide_banner', '-nostdin', '-v', 'debug', '-threads', '1']
    if cuda:
        args += ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda']
    args += ['-c:v', codec]
    if hint:
        args += ['-jp2_yuv_hint', hint]
    args += ['-i', str(INPUT), '-frames:v', '1']
    fmt = 'yuv444p' if hint == 'container' else 'rgb24'
    if cuda:
        args += ['-vf', 'hwdownload,format=yuv444p']
    args += ['-pix_fmt', fmt, '-f', 'rawvideo', '-']
    result = subprocess.run(args, capture_output=True, creationflags=FLAGS, timeout=60)
    log = result.stderr.decode(errors='replace')
    if result.returncode:
        raise RuntimeError(f'{codec}/{hint} failed: {log[-3000:]}')
    if codec == 'jpeg2000_nvjpeg' and 'GPU JPEG 2000 decoder ready' not in log:
        raise RuntimeError('GPU decoder not demonstrated')
    if cuda and 'using CUDA frame planes' not in log:
        raise RuntimeError('CUDA frame path not demonstrated')
    return result.stdout


def main():
    native = decode('jpeg2000')
    count = WIDTH * HEIGHT
    if len(native) != count * 3:
        raise RuntimeError(f'unexpected reference length: {len(native)}')
    expected_planes = native[0::3] + native[1::3] + native[2::3]
    for label, hint, cuda, expected in (
        ('default RGB', 'auto', False, native),
        ('container YCbCr sysmem', 'container', False, expected_planes),
        ('container YCbCr CUDA', 'container', True, expected_planes),
    ):
        actual = decode('jpeg2000_nvjpeg', hint, cuda)
        if actual != expected:
            print(f'FAIL {label}: sample bytes differ ({len(actual)} bytes)')
            return 1
        print(f'PASS {label}: {count * 3} exact component bytes')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as exc:
        print(f'TEST ERROR: {exc}', file=sys.stderr)
        sys.exit(2)
