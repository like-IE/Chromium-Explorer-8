"""Reproduce CE8 build inputs on a fresh Windows Actions runner."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from urllib.error import URLError
from urllib.request import urlopen
import zipfile

from abdm import build as downloader
from abdm import jre
from supermium import build as engine

ROOT = Path(__file__).resolve().parent
UPSTREAM = 'https://github.com/win32ss/supermium.git'
DEPOT_REVISION = '5155865cca5e79641f6f1c731279a428e2aa1b63'
# The hosted component job only needs this reader, not a Chromium checkout.
PE_FILES = {
    'pefile.py': '4b39641530d7cdba4be5179968539c09530c5fb917e281e957c3e719a31651c6',
    'ordlookup/__init__.py': 'acf7d434337d6bf2ca6fcbee1b85c3d8741edeb76006f1085a2450738855ffcf',
    'ordlookup/oleaut32.py': '554457cb6728cf39f1323427e7b63dfbba842b68f85c76f9f8ed744c05f7fdbc',
    'ordlookup/ws2_32.py': 'c3fb9baeac37f472cecc61f1f7946d7e135cb40e8de152c429ae6316e761d74c',
}


def require(ok, reason):
    if not ok:
        raise SystemExit(reason)


def git(folder, *args):
    return subprocess.check_output(
        ['git', '-c', 'core.longpaths=true', '-c', 'core.autocrlf=false',
         '-c', 'credential.helper=', '-C', folder, *args], text=True).strip()


def check_pin():
    entry = git(ROOT.parent, 'ls-tree', 'HEAD', 'engine/supermium')
    require(entry == f'160000 commit {engine.REVISION}\tengine/supermium', 'Wrong Supermium gitlink')
    url = git(ROOT.parent, 'config', '-f', '.gitmodules', 'submodule.engine/supermium.url')
    require(url == UPSTREAM, 'Wrong Supermium upstream')
    print('Supermium 144 source', engine.REVISION, flush=True)


def checkout(folder, url, revision):
    # Only create new checkouts in disposable CI storage. Never reset a tree.
    folder.mkdir(parents=True, exist_ok=False)
    git(folder, 'init', '-q')
    git(folder, 'remote', 'add', 'origin', url)
    git(folder, 'fetch', '-q', '--depth=1', '--no-tags', 'origin', revision)
    git(folder, 'checkout', '-q', '--detach', 'FETCH_HEAD')
    require(git(folder, 'rev-parse', 'HEAD') == revision, 'Wrong checkout: ' + folder.name)


def fetch(url, target, digest):
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        part = Path(tmp) / 'download'
        for attempt in range(3):
            try:
                with urlopen(url, timeout=120) as response, part.open('wb') as stream:
                    shutil.copyfileobj(response, stream, 1024 * 1024)
                break
            except (URLError, TimeoutError):
                if attempt == 2:
                    raise SystemExit('Download failed: ' + target.name) from None
        with part.open('rb') as stream:
            actual = hashlib.file_digest(stream, 'sha256').hexdigest()
        require(actual == digest, 'Checksum mismatch: ' + target.name)
        part.rename(target)


def reader():
    version = 'chrome/VERSION'
    base = 'https://raw.githubusercontent.com/win32ss/supermium/' + engine.REVISION + '/'
    with urlopen(base + version, timeout=60) as response:
        require(response.read().splitlines() == [b'MAJOR=144', b'MINOR=0', b'BUILD=7559', b'PATCH=256'],
                'Wrong Supermium version')
    for name, digest in PE_FILES.items():
        relative = 'third_party/pefile_py3/' + name
        fetch(base + relative, engine.SRC / relative, digest)
    print('Verified Supermium 144.0.7559.256 and PE reader', flush=True)


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def download_engine():
    work = downloader.WORK
    checkout(work / 'src', 'https://github.com/amir1376/ab-download-manager.git', downloader.ABI)
    for repo, tag, name in (
            ('JetBrains/kotlin', 'v2.5.0', downloader.KZIP),
            ('amir1376/ab-download-manager', 'v1.12.0', downloader.AZIP)):
        url = f'https://github.com/{repo}/releases/download/{tag}/{name}'
        fetch(url, work / name, downloader.DIGESTS[name])
    with zipfile.ZipFile(work / downloader.KZIP) as archive:
        archive.extractall(work)
    # Use the pinned JDK to compile the worker as well as to link its JRE.
    jdk = jre.archive(True)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        with zipfile.ZipFile(jdk) as archive:
            archive.extractall(tmp)
        java, = Path(tmp).glob('*/bin/java.exe')
        env = dict(os.environ, JAVA_HOME=str(java.parents[1]),
                   PATH=str(java.parent) + os.pathsep + os.environ['PATH'])
        subprocess.run([sys.executable, '-B', 'abdm/build.py', '--win7'], cwd=ROOT, env=env, check=True)
    jre.build(False)


def full_engine():
    free = shutil.disk_usage(engine.DOWNLOADS).free // 2**30
    require(free >= 100, f'Only {free} GiB free. A clean Supermium build needs at least 100 GiB.')
    os.environ.update(DEPOT_TOOLS_UPDATE='0', DEPOT_TOOLS_WIN_TOOLCHAIN='0',
                      DEPOT_TOOLS_METRICS='0', GIT_TERMINAL_PROMPT='0')
    checkout(engine.DEPOT, 'https://chromium.googlesource.com/chromium/tools/depot_tools.git',
             DEPOT_REVISION)
    os.environ['PATH'] = str(engine.DEPOT) + os.pathsep + os.environ['PATH']
    cmd = [os.environ['COMSPEC'], '/d', '/c']
    for script in ('cipd_bin_setup.bat', 'bootstrap/win_tools.bat'):
        run(*cmd, engine.DEPOT / script)
    checkout(engine.SRC, UPSTREAM, engine.REVISION)
    run(*cmd, 'supermium\\build.bat', 'sync', '-j', '2')
    jobs = min(16, max(1, (os.cpu_count() or 2) - 1))
    run(*cmd, 'supermium\\build.bat', 'build', '-j', str(jobs))
    installer = ROOT / 'build/setup/CE8-Offline-Supermium144-x64.exe'
    run(sys.executable, '-B', 'setup/package.py', engine.OUT, installer)
    run(sys.executable, '-B', 'tests/verify_offline.py', engine.OUT, installer)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    steps = {'pin': check_pin, 'reader': reader, 'downloader': download_engine, 'engine': full_engine}
    parser.add_argument('step', choices=steps)
    args = parser.parse_args()
    if args.step != 'pin':
        require(os.environ.get('GITHUB_ACTIONS') == 'true', 'Use a clean Actions runner')
        scratch = Path(os.environ['RUNNER_TEMP']).resolve(strict=True)
        require(engine.DOWNLOADS == scratch / 'ce8', 'Unexpected Actions scratch directory')
    steps[args.step]()
