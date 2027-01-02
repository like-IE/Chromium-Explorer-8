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
from supermium import shards

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'setup'))
import package
sys.path.pop(0)

INSTALLER = ROOT / 'build/setup/CE8-Offline-Supermium144-x64.exe'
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


def prepare_engine():
    free = shutil.disk_usage(engine.DOWNLOADS).free // 2**30
    require(free >= 100, f'Only {free} GiB free. A clean Supermium build needs at least 100 GiB.')
    # These files are consumed by vs_toolchain, ANGLE, Dawn and the packager.
    # Check the host before downloading the Chromium source tree.
    required = [engine.VCVARS, engine.VS_ROOT / 'DIA SDK/bin/amd64/msdia140.dll',
                engine.SDK / 'Debuggers/x64/dbghelp.dll', engine.SDK / 'Debuggers/x64/dbgcore.dll',
                engine.SDK / 'Redist/D3D/x64/d3dcompiler_47.dll',
                engine.SDK / 'bin/10.0.26100.0/x64/dxil.dll']
    missing = [str(p) for p in required if not p.is_file() or not p.stat().st_size]
    require(not missing, 'Missing Windows build inputs:\n' + '\n'.join(missing))
    package.ucrt_files(engine.SDK)
    checkout(engine.DEPOT, 'https://chromium.googlesource.com/chromium/tools/depot_tools.git',
             DEPOT_REVISION)
    cmd = [os.environ['COMSPEC'], '/d', '/c']
    for script in ('cipd_bin_setup.bat', 'bootstrap/win_tools.bat'):
        run(*cmd, engine.DEPOT / script)
    checkout(engine.SRC, UPSTREAM, engine.REVISION)


def build_step(*args):
    run(os.environ['COMSPEC'], '/d', '/c', 'supermium\\build.bat', *args)


def generate_engine():
    build_step('gen')
    # Validate the manifest as soon as GN emits it, before any long compile.
    manifest = (engine.OUT / 'cexplore.runtime_deps').read_text(encoding='utf8')
    selected = package.browser_files(manifest.splitlines())
    print(f'Reviewed {len(selected)} browser runtime entries', flush=True)
    build_step('notices')


DEVTOOLS = 'third_party/devtools-frontend/src'
RECORDER = DEVTOOLS + '/front_end/panels/recorder/injected'
RECORDER_JS = 'gen/' + RECORDER + '/injected.generated.js'


def recorder_bundle():
    """Build the real GN edge first, without concurrent C++ or Node processes."""
    engine.configure()
    engine.verify_tree()
    node = engine.SRC / 'third_party/node/win/node.exe'
    output = engine.OUT / RECORDER_JS
    source = output.with_name('injected.js')
    # Keep the pinned WASM parser and Terser. Use explicit Wasm bounds checks
    # instead of reserving a large address range for hardware trap handling.
    env = dict(os.environ, NODE_OPTIONS='--disable-wasm-trap-handler')
    env.pop('DEBUG_INJECTED', None)
    subprocess.run([node, '--version'], cwd=engine.OUT, env=env, check=True)
    try:
        subprocess.run([engine.NINJA, '-C', 'out/CE8', '-j', '1', RECORDER_JS],
                       cwd=engine.SRC, env=env, check=True)
    except subprocess.CalledProcessError:
        # Chromium's node.py drops the exit code. Reproduce against the same
        # generated input, never writing a diagnostic file into Ninja's graph.
        if source.is_file():
            with tempfile.TemporaryDirectory(dir=engine.CACHE) as temp:
                result = subprocess.run([
                    node, '../../' + DEVTOOLS + '/node_modules/@rollup/wasm-node/dist/bin/rollup',
                    '--config', '../../' + RECORDER + '/rollup.config.mjs',
                    '--input', source.relative_to(engine.OUT).as_posix(),
                    '--file', Path(temp) / output.name,
                ], cwd=engine.OUT, env=env, timeout=120)
                print(f'Isolated Rollup exit: 0x{result.returncode & 0xffffffff:08x}', flush=True)
        raise
    require(output.is_file() and b'DevToolsRecorder' in output.read_bytes(),
            'Missing DevTools Recorder implementation')
    subprocess.run([node, '--check', RECORDER_JS], cwd=engine.OUT, env=env, check=True)
    print(f'Validated DevTools Recorder ({output.stat().st_size} bytes)', flush=True)


def compile_jobs():
    return min(16, max(1, os.cpu_count() or 2))


def compile_shard():
    engine.configure()
    engine.verify_tree()
    shards.compile_part(engine.NINJA, engine.OUT, compile_jobs(), engine.DOWNLOADS)


def compile_engine():
    flags = ['--from-shards'] if os.environ.get('CE8_TARGET') == 'split' else []
    build_step('compile', '-j', str(compile_jobs()), *flags)


ENGINE_STEPS = {
    'prepare': prepare_engine,
    'sync': lambda: build_step('sync', '-j', '2'),
    'generate': generate_engine,
    'recorder': recorder_bundle,
    'compile': compile_engine,
    'package': lambda: run(sys.executable, '-B', 'setup/package.py', engine.OUT, INSTALLER),
    'verify': lambda: run(sys.executable, '-B', 'tests/verify_offline.py', engine.OUT, INSTALLER),
}


def full_engine(step='engine'):
    # Actions starts each step in a new process. Restore the pinned tool
    # environment even when running one stage of the same job.
    os.environ.update(DEPOT_TOOLS_UPDATE='0', DEPOT_TOOLS_WIN_TOOLCHAIN='0',
                      DEPOT_TOOLS_METRICS='0', GIT_TERMINAL_PROMPT='0')
    os.environ['PATH'] = str(engine.DEPOT) + os.pathsep + os.environ['PATH']
    for name, action in ENGINE_STEPS.items():
        if step in ('engine', name):
            print('Supermium:', name, flush=True)
            action()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    steps = {'pin': check_pin, 'reader': reader, 'downloader': download_engine,
             'shard': compile_shard}
    parser.add_argument('step', choices=[*steps, 'engine', *ENGINE_STEPS])
    args = parser.parse_args()
    if args.step != 'pin':
        require(os.environ.get('GITHUB_ACTIONS') == 'true', 'Use a clean Actions runner')
        scratch = Path(os.environ['RUNNER_TEMP']).resolve(strict=True)
        require(engine.DOWNLOADS == scratch / 'ce8', 'Unexpected Actions scratch directory')
    if args.step in steps:
        steps[args.step]()
    else:
        full_engine(args.step)
