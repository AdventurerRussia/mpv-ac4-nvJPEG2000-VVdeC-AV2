"""Exercise the release ZIP payload gate using isolated synthetic files.

Run with the project's Windows Python. No network or player process is used.
"""
from pathlib import Path
import subprocess
import sys
import tempfile
import warnings
import zipfile

ROOT = Path(__file__).absolute().parent.parent
CHECK = ROOT / 'agent/check_release_payload.ps1'
PREFIX = 'MPV-AC4-nvJPEG2000-Windows-x64/'
BINARIES = (
    'mpv.exe', 'libmpv-2.dll', 'ffmpeg.exe', 'ffprobe.exe',
    'avcodec-63.dll', 'avdevice-63.dll', 'avfilter-12.dll',
    'avformat-63.dll', 'avutil-61.dll', 'swresample-7.dll',
    'swscale-10.dll', 'libvvdec.dll', 'nvjpeg2k_0.dll', 'yt-dlp.exe',
)
CONFIG = b'''vd=jpeg2000_nvjpeg
# Color hint for raw JPEG 2000 without JP2 color metadata: auto, container, or rgb.
# Keep this off globally; vd-lavc-o is forwarded to every FFmpeg decoder.
# vd-lavc-o=jp2_yuv_hint=auto
hwdec=d3d11va,nvdec
hwdec-codecs=all
vo=gpu-next
gpu-api=d3d11
gpu-context=d3d11
nvapi-power=auto
'''
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def run_check(workspace, archive):
    result = subprocess.run(
        ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(CHECK),
         '-WorkspaceRoot', str(workspace), '-ZipPath', str(archive)],
        capture_output=True, creationflags=FLAGS, timeout=60)
    return result.returncode, (result.stdout + result.stderr).decode(errors='replace')


def main():
    with tempfile.TemporaryDirectory(prefix='release-payload-test-', dir=ROOT / 'tmp') as tmp:
        root = Path(tmp)
        player, build, install = root / 'MPV PLAYER AC-4', root / 'mpv-build-cuda-short', root / 'install/bin'
        entries = {}
        for name in BINARIES:
            data = ('fixture:' + name).encode()
            entries[PREFIX + name] = data
            write(player / name, data)
            if name in ('mpv.exe', 'libmpv-2.dll'):
                write(build / name, data)
            elif name != 'yt-dlp.exe':
                write(install / name, data)
        lua = b'-- reviewed fixture\n'
        entries[PREFIX + 'scripts/jpeg2000_autotune.lua'] = lua
        write(root / 'mpv-ac4-repo/scripts/jpeg2000_autotune.lua', lua)
        write(player / 'scripts/jpeg2000_autotune.lua', lua)
        entries[PREFIX + 'mpv/mpv.conf'] = CONFIG
        write(player / 'mpv/mpv.conf', CONFIG)
        archive = root / 'release.zip'

        def make_zip(payload, duplicate=None):
            with warnings.catch_warnings():
                warnings.simplefilter('ignore', UserWarning)
                with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as z:
                    for name, value in payload.items():
                        z.writestr(name, value)
                    if duplicate:
                        z.writestr(duplicate, payload[duplicate])

        def check(label, expected, message):
            code, output = run_check(root, archive)
            if (code == 0) != expected or message not in output:
                raise AssertionError(f'{label}: unexpected exit {code}: {output[-1800:]}')
            print(f'PASS {label}: exit={code}')

        make_zip(entries)
        check('matching ZIP and inputs', True, 'payload comparisons match')
        write(build / 'mpv.exe', b'new build')
        check('stale executable', False, 'differs from the current build/source')
        write(build / 'mpv.exe', entries[PREFIX + 'mpv.exe'])
        write(player / 'yt-dlp.exe', b'other portable binary')
        check('stale portable runtime', False, 'differs from the portable player')
        write(player / 'yt-dlp.exe', entries[PREFIX + 'yt-dlp.exe'])
        write(root / 'mpv-ac4-repo/scripts/jpeg2000_autotune.lua', b'changed source')
        check('changed Lua source', False, 'differs from the current build/source')
        write(root / 'mpv-ac4-repo/scripts/jpeg2000_autotune.lua', lua)
        altered = dict(entries)
        del altered[PREFIX + 'avcodec-63.dll']
        make_zip(altered)
        check('missing core DLL', False, 'ZIP is missing required file')
        make_zip(entries, PREFIX + 'mpv.exe')
        check('duplicate ZIP entry', False, 'Duplicate release ZIP entry')
        altered = dict(entries)
        altered[PREFIX + 'mpv/mpv.conf'] = CONFIG.replace(b'nvapi-power=auto', b'nvapi-power=off')
        make_zip(altered)
        check('incorrect configuration', False, 'missing required setting')
        altered = dict(entries)
        altered[PREFIX + 'mpv/mpv.conf'] = CONFIG + b'nvapi-power=off\n'
        make_zip(altered)
        check('conflicting configuration', False, 'unexpected settings')
        altered = dict(entries)
        altered[PREFIX + 'scripts/other.lua'] = b'-- unreviewed\n'
        make_zip(altered)
        check('unexpected Lua script', False, 'exactly the reviewed JPEG 2000 Lua script')
        altered = dict(entries)
        altered['other-directory/injected.txt'] = b'extra\n'
        make_zip(altered)
        check('unexpected archive path', False, 'Unexpected release ZIP entry path')
        altered = dict(entries)
        altered[PREFIX + 'debug.pdb'] = b'pdb'
        make_zip(altered)
        check('forbidden debug symbols', False, 'Forbidden release ZIP entry')
        altered = dict(entries)
        altered[PREFIX + 'portable_config/mpv.conf'] = b'bad'
        make_zip(altered)
        check('forbidden portable_config', False, 'Forbidden release ZIP entry')
        altered = dict(entries)
        altered[PREFIX + 'mpv/jpeg2000-thread-cache.json'] = b'{}'
        make_zip(altered)
        check('forbidden autotuner cache', False, 'Forbidden release ZIP entry')
        altered = dict(entries)
        altered[PREFIX + 'empty.dll'] = b''
        make_zip(altered)
        check('zero-byte binary', False, 'Zero-byte release ZIP binary')
        altered = dict(entries)
        altered[PREFIX + 'avcodec-63.dll'] = b'NVJ2K_FAULT_INJECTION marker'
        write(install / 'avcodec-63.dll', altered[PREFIX + 'avcodec-63.dll'])
        write(player / 'avcodec-63.dll', altered[PREFIX + 'avcodec-63.dll'])
        make_zip(altered)
        check('fault-injection marker in ZIP avcodec', False, 'fault-injection markers')
        write(install / 'avcodec-63.dll', entries[PREFIX + 'avcodec-63.dll'])
        write(player / 'avcodec-63.dll', entries[PREFIX + 'avcodec-63.dll'])
    print('Release ZIP guard tests passed.')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)
