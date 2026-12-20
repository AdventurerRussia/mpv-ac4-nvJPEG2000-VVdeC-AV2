"""Exercise release build provenance against isolated source repositories."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).absolute().parent.parent
GUARD = ROOT / 'agent/build_provenance.ps1'
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
ARTIFACTS = [
    'install/bin/ffmpeg.exe', 'install/bin/ffprobe.exe',
    'install/bin/avcodec-63.dll', 'install/bin/avdevice-63.dll',
    'install/bin/avfilter-12.dll', 'install/bin/avformat-63.dll',
    'install/bin/avutil-61.dll', 'install/bin/swresample-7.dll',
    'install/bin/swscale-10.dll', 'mpv-build-cuda-short/mpv.exe',
    'mpv-build-cuda-short/libmpv-2.dll',
]


def run(args, cwd=None):
    return subprocess.run([str(x) for x in args], cwd=cwd, capture_output=True,
                          creationflags=FLAGS, timeout=60)


def git(repo, *args):
    result = run(['git', '-C', repo, *args])
    if result.returncode:
        raise RuntimeError(result.stderr.decode(errors='replace'))
    return result.stdout.decode().strip()


def verify(root, expected, label):
    result = run(['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass',
                  '-File', GUARD, '-Mode', 'Verify', '-ProjectRoot', root])
    if (result.returncode == 0) != expected:
        raise RuntimeError(f'{label}: unexpected exit {result.returncode}: '
                           + result.stderr.decode(errors='replace'))
    print(f'PASS {label}: exit={result.returncode}')


def main():
    import hashlib
    with tempfile.TemporaryDirectory(prefix='build-provenance-test-', dir=ROOT / 'tmp') as tmp:
        root = Path(tmp)
        repos = [root / 'src/ffmpeg-upstream', root / 'src/mpv']
        for repo in repos:
            repo.mkdir(parents=True)
            result = run(['git', 'init', '-q', repo])
            if result.returncode:
                raise RuntimeError(result.stderr.decode(errors='replace'))
            git(repo, 'config', 'user.name', 'Release Guard Test')
            git(repo, 'config', 'user.email', 'guard-test@example.invalid')
            (repo / 'source.c').write_text('original\n')
            git(repo, 'add', 'source.c')
            git(repo, 'commit', '-qm', 'initial')
        for relative in ARTIFACTS:
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(relative.encode())
        manifest = root / 'tests/results/build_provenance/latest.json'
        manifest.parent.mkdir(parents=True)
        data = {'schema': 1, 'ffmpeg_head': git(repos[0], 'rev-parse', 'HEAD'),
                'mpv_head': git(repos[1], 'rev-parse', 'HEAD'),
                'artifacts': {p: hashlib.sha256((root / p).read_bytes()).hexdigest()
                              for p in ARTIFACTS}}
        manifest.write_text(json.dumps(data), encoding='utf-8')
        verify(root, True, 'matching commits and artifacts')
        (repos[0] / 'source.c').write_text('changed\n')
        verify(root, False, 'unstaged FFmpeg source')
        git(repos[0], 'add', 'source.c')
        verify(root, False, 'staged FFmpeg source')
        git(repos[0], 'reset', '--hard', '-q', 'HEAD')
        (repos[1] / 'new.c').write_text('new\n')
        verify(root, False, 'untracked mpv source')
        (repos[1] / 'new.c').unlink()
        artifact = root / ARTIFACTS[0]
        original = artifact.read_bytes()
        artifact.write_bytes(b'different')
        verify(root, False, 'modified binary')
        artifact.write_bytes(original)
        data['ffmpeg_head'] = '0' * 40
        manifest.write_text(json.dumps(data), encoding='utf-8')
        verify(root, False, 'different source commit')
        manifest.unlink()
        verify(root, False, 'missing provenance')

        # Record with real Git repositories and small executable version
        # fixtures: a stale FFmpeg build must be rejected before attestation.
        source = root / 'version_fixture.cs'
        source.write_text('''using System; using System.IO; using System.Diagnostics;
class Program { static void Main() {
string p = Process.GetCurrentProcess().MainModule.FileName;
string n = Path.GetFileNameWithoutExtension(p);
Console.WriteLine(File.ReadAllText(Path.Combine(Path.GetDirectoryName(p), "version-" + n + ".txt")));
} }''')
        compiler = Path(os.environ['WINDIR']) / 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
        fixture = root / 'version_fixture.exe'
        result = run([compiler, '/nologo', f'/out:{fixture}', source])
        if result.returncode:
            raise RuntimeError('version fixture compilation failed: ' + result.stdout.decode(errors='replace'))
        for relative in ('install/bin/ffmpeg.exe', 'install/bin/ffprobe.exe', 'mpv-build-cuda-short/mpv.exe'):
            shutil.copyfile(fixture, root / relative)
        ff_version = root / 'install/bin/version-ffmpeg.txt'
        fp_version = root / 'install/bin/version-ffprobe.txt'
        mpv_version = root / 'mpv-build-cuda-short/version-mpv.txt'
        description = git(repos[0], 'describe', '--tags', '--always')
        mpv_version.write_text('mpv v0.42.0-dev-g' + data['mpv_head'][:9])
        ff_version.write_text('ffmpeg version stale')
        fp_version.write_text('ffprobe version ' + description)
        record = ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass',
                  '-File', GUARD, '-Mode', 'Record', '-ProjectRoot', root,
                  '-ExpectedFfmpegHead', git(repos[0], 'rev-parse', 'HEAD'),
                  '-ExpectedMpvHead', git(repos[1], 'rev-parse', 'HEAD')]
        result = run(record)
        if result.returncode == 0 or manifest.exists():
            raise RuntimeError('stale version was incorrectly attested')
        print('PASS stale FFmpeg version: recording refused')
        ff_version.write_text('ffmpeg version ' + description)
        result = run(record)
        if result.returncode or not manifest.is_file():
            raise RuntimeError('valid build attestation failed: ' + result.stderr.decode(errors='replace'))
        print('PASS matching build versions: provenance recorded')
        verify(root, True, 'newly recorded provenance')


if __name__ == '__main__':
    main()
