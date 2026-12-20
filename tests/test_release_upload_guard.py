"""Exercise tag rejection with a fake Git executable and no network access."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).absolute().parent.parent
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
HEAD = '1' * 40
OTHER = '2' * 40


def main():
    with tempfile.TemporaryDirectory(prefix='release-upload-test-', dir=ROOT / 'tmp') as tmp:
        root = Path(tmp)
        agent = root / 'agent'
        mirror = root / 'mpv-ac4-repo'
        tools = root / 'fake-git'
        for directory in (agent, mirror / '.git', mirror / 'docs/releases', tools):
            directory.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / 'agent/create_github_release.ps1', agent / 'create_github_release.ps1')
        for name in ('check_release_sources.ps1', 'build_provenance.ps1', 'check_release_payload.ps1'):
            (agent / name).write_text('exit 0\n', encoding='utf-8')
        notes = mirror / 'docs/releases/release_notes_3.1.1.md'
        notes.write_text('## v3.1.1 — Test\n', encoding='utf-8')
        archive = root / 'MPV-AC4-nvJPEG2000-Windows-3.1.1-x64.zip'
        archive.write_bytes(b'isolated fixture')
        (tools / 'git.cmd').write_text(
            '@echo off\r\n'
            'set "args=%*"\r\n'
            'echo %args% | findstr /c:" branch " >nul && (echo main&exit /b 0)\r\n'
            'echo %args% | findstr /c:" status " >nul && exit /b 0\r\n'
            f'echo %args% | findstr /c:" rev-parse " >nul && (echo {HEAD}&exit /b 0)\r\n'
            'echo %args% | findstr /c:" ls-remote " >nul && goto remote\r\n'
            'echo Unexpected fixture Git command 1>&2\r\nexit /b 1\r\n'
            ':remote\r\n'
            f'echo %args% | findstr /c:"--tags" >nul && (echo {OTHER} refs/tags/v3.1.1&exit /b 0)\r\n'
            f'echo {HEAD} refs/heads/main\r\nexit /b 0\r\n', encoding='ascii')
        env = os.environ.copy()
        env['PATH'] = str(tools) + os.pathsep + env['PATH']
        env['PSMODULEPATH'] = str(Path(env['SYSTEMROOT']) / 'System32/WindowsPowerShell/v1.0/Modules')
        git_check = subprocess.run(['powershell.exe', '-NoProfile', '-Command', '(Get-Command git).Source'],
                                   env=env, capture_output=True, creationflags=FLAGS, timeout=30)
        git_path = git_check.stdout.decode(errors='replace').strip()
        if git_check.returncode or Path(git_path).resolve() != (tools / 'git.cmd').resolve():
            raise RuntimeError(f'fake Git not selected; refusing to run uploader test: {git_path}')
        script = agent / 'create_github_release.ps1'
        base = ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(script)]
        invalid = subprocess.run(base + ['-TagName', 'arbitrary-tag', '-DryRun'], env=env,
                                 capture_output=True, creationflags=FLAGS, timeout=30)
        text = (invalid.stdout + invalid.stderr).decode(errors='replace')
        if invalid.returncode == 0 or 'requires a MAJOR.MINOR.PATCH' not in text:
            raise RuntimeError(f'arbitrary tag was not blocked: {invalid.returncode}: {text}')
        print('PASS arbitrary tag blocked before publication')
        args = base + ['-Version', '3.1.1', '-ZipPath', str(archive), '-NotesPath', str(notes), '-Overwrite']
        result = subprocess.run(args, env=env, capture_output=True, creationflags=FLAGS, timeout=30)
        text = (result.stdout + result.stderr).decode(errors='replace')
        if result.returncode == 0 or 'not current HEAD' not in text:
            raise RuntimeError(f'overwrite of mismatched tag was not blocked: {result.returncode}: {text}')
        print('PASS overwrite of tag pointing at another commit blocked without network')


if __name__ == '__main__':
    main()
