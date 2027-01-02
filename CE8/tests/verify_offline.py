"""Verify a local Supermium EXE with the same build's native installer test.

Run after setup/build.bat test and setup/package.py, before rebuilding the stub.
The hidden native wizard reads a renamed copy of the package. No browser starts.
Only --keep publishes the verified installation, to a new directory on F:.
"""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

CE8 = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CE8 / 'setup'), str(CE8 / 'abdm')]
import package
from jre import VERSION, matches_runtime

BUILD = CE8 / 'build/setup'
CACHE = Path(os.environ.get('CE8_DOWNLOADS', CE8.parents[1] / 'downloads')) / 'toolcache'


class OfflineError(ValueError):
    pass


def check(ok, message):
    if not ok:
        raise OfflineError(message)


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def check_package(exe, files):
    # The native test has its own entry point. Check the actual wizard bytes too.
    stub = (BUILD / 'CE8SetupPreview.exe').read_bytes()
    with exe.open('rb') as stream:
        check(stub.startswith(b'MZ') and stream.read(len(stub)) == stub,
              'Installer does not use the current release wizard')
        stream.seek(-20, os.SEEK_END)
        start, count, magic = struct.unpack('<QI8s', stream.read(20))
        check(magic == package.MAGIC and start == len(stub) and count == len(files),
              'Unexpected release package footer')


def environment(work):
    home = work / 'home'
    roaming, local = home / 'AppData/Roaming', home / 'AppData/Local'
    roaming.mkdir(parents=True)
    local.mkdir()
    # Never inherit Java options or development tool paths.
    system = Path(os.environ['SystemRoot'])
    return dict(SystemRoot=str(system), WINDIR=str(system), PATH=str(system / 'System32'),
                HOME=str(home), USERPROFILE=str(home), HOMEDRIVE=home.drive,
                HOMEPATH=str(home)[len(home.drive):], APPDATA=str(roaming),
                LOCALAPPDATA=str(local), TEMP=str(work), TMP=str(work), TMPDIR=str(work))


def check_download_runtime(dest, env, run):
    home = dest / 'abdm'
    java = [home / 'jre/bin/java.exe', '-XX:-UsePerfData', '-Xmx128m',
            '-XX:ActiveProcessorCount=2', '-Djava.awt.headless=true', '-Dfile.encoding=UTF-8',
            '-Duser.home=' + env['HOME'], '-Djava.io.tmpdir=' + env['TEMP']]
    info = run([*java, '-XshowSettings:properties', '-version'], 60)
    check(matches_runtime(info.stderr), 'Unexpected private Java runtime')
    # Launch the installed class path without giving the worker a URL or a
    # destination. A missing class can also exit with 1, so check the reply.
    result = run([*java, '-cp', str(home / 'lib/*'), 'ce8.WorkerKt'], 60, 1, input=b'\n')
    check(result.stdout.splitlines() == [b'ERROR INVALID'], 'Download worker did not start')


def verify(root, installer, keep=None):
    root = root.resolve(strict=True)
    installer = installer.resolve(strict=True)
    parent = (keep.parent if keep else CACHE).resolve(strict=True)
    # Hosted Windows runners use their own disposable drive. Only permit
    # verification there inside the configured CI scratch directory.
    ci_temp = os.environ.get('GITHUB_ACTIONS') == 'true' and parent.is_relative_to(CACHE.resolve())
    check(parent.is_dir() and (parent.drive.upper() == 'F:' or ci_temp),
          'Use an existing F: directory or the Actions scratch directory')
    check(not parent.is_relative_to(root), 'Keep installation outside the build output')
    if keep:
        keep = parent / keep.name
        check(not os.path.lexists(keep), 'Destination already exists')
    check(installer.is_file() and installer.suffix.lower() == '.exe', 'Expected one installer EXE')
    files = package.reviewed_runtime(root)
    check(package.REQUIRED <= files.keys() and all(p.is_file() for p in files.values()),
          'Incomplete build output')
    expected = {name: digest(path) for name, path in files.items()}
    package.report(1, 6)
    with tempfile.TemporaryDirectory(dir=parent) as td:
        work = Path(td)
        env = environment(work)
        source = work / '单文件 安装源'
        source.mkdir()
        exe = source / 'CE8.exe'
        shutil.copyfile(installer, exe)
        check_package(exe, files)
        checksum = digest(exe)
        package.report(2, 6)
        dest = work / 'Chromium Explorer 8'
        test = BUILD / 'setup_test.exe'

        def run(cmd, timeout, code=0, *, input=None):
            check(list(source.iterdir()) == [exe], 'Unexpected sidecar in installer directory')
            result = subprocess.run(cmd, cwd=source, env=env, timeout=timeout, input=input,
                                    capture_output=True,
                                    creationflags=subprocess.CREATE_NO_WINDOW)
            check(result.returncode == code,
                  f'{cmd[0].name} returned {result.returncode}, expected {code}')
            return result

        run([test, 'wizard', exe, dest], 360)
        package.report(3, 6)
        run([test, 'verify', exe, dest], 60, 3)
        check(not any(work.glob('*.install-*')), 'Leftover installation staging directory')
        package.report(4, 6)
        actual = {p.relative_to(dest).as_posix(): digest(p) for p in dest.rglob('*') if p.is_file()}
        check(actual == expected, 'Installed inventory or SHA-256 mismatch')
        package.report(5, 6)
        # Only launch Java after checking every installed byte against the reviewed output.
        check_download_runtime(dest, env, run)
        check(list(source.iterdir()) == [exe], 'Unexpected sidecar in installer directory')
        if keep:
            # Windows rename refuses an existing destination, including a late collision.
            dest.rename(keep)
        package.report(6, 6)
        return len(actual), checksum


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path, help='Reviewed out/CE8 directory')
    parser.add_argument('installer', type=Path, help='Existing Supermium offline installer')
    parser.add_argument('--keep', type=Path, help='Publish to this new F: directory after success')
    args = parser.parse_args()
    ctypes.windll.kernel32.SetErrorMode(0x8003)
    try:
        count, checksum = verify(args.root, args.installer, args.keep)
    except (OSError, subprocess.TimeoutExpired, ValueError, struct.error) as exc:
        reason = str(exc) if isinstance(exc, OfflineError) else type(exc).__name__
        parser.exit(1, 'Offline check failed: ' + reason + '\n')
    print('Supermium offline installation verified, files', count, 'installer SHA256', checksum,
          'private Java', VERSION, 'worker startup OK')


if __name__ == '__main__':
    main()
