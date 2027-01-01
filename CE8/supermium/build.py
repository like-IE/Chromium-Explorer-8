"""Build CE8 against an existing, pinned, unmanaged Supermium checkout."""
import argparse
import ast
import ctypes
import datetime
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'abdm'))
from bundle import NOTICES as ABDM_NOTICES, check_libraries
sys.path.pop(0)

DOWNLOADS = Path(os.environ.get('CE8_DOWNLOADS', HERE.parents[2] / 'downloads')).resolve()
CHECKOUT = DOWNLOADS / 'supermium'
SRC = CHECKOUT / 'src'
DEPOT = CHECKOUT / 'depot_tools'
CACHE = DOWNLOADS / 'toolcache'
OUT = SRC / 'out' / 'CE8'
VCVARS = Path(os.environ.get('CE8_VCVARS', r'F:\VS2022\vcvars64.bat')).resolve()
# The portable toolchain has vcvars64.bat in its root. VS Installer puts
# the batch file under VC/Auxiliary/Build and the SDK outside VS.
VS_ROOT = Path(os.environ.get('CE8_VS_ROOT', VCVARS.parent)).resolve()
SDK = Path(os.environ.get('CE8_WINDOWS_SDK', VS_ROOT / 'Windows Kits' / '10')).resolve()
REVISION = '82756ad44eee3166e8ac4fa7605632690ac70bc9'
TOOLS = CACHE / 'ce8-tools'
GN = TOOLS / 'gn.exe' if TOOLS.is_dir() else SRC / 'buildtools/win/gn.exe'
NINJA = TOOLS / 'ninja.exe' if TOOLS.is_dir() else SRC / 'third_party/ninja/ninja.exe'
GIT = shutil.which('git.exe') or 'git.exe'
ROOT_TARGET = '//ce8:cexplore'
NOTICES = 'THIRD-PARTY-Chromium.txt'
VERSION_HEADERS = (
    ('.', 'GPU_LISTS_VERSION', 'gpu/config/gpu_lists_version.h'),
    ('third_party/skia', 'SKIA_COMMIT_HASH', 'skia/ext/skia_commit_hash.h'),
    ('third_party/dawn', 'DAWN_COMMIT_HASH', 'gpu/webgpu/dawn_commit_hash.h'),
)


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def run(args, cwd=SRC, capture=False):
    result = subprocess.run([str(x) for x in args], cwd=cwd, check=True,
                            text=True, encoding='utf8', errors='replace',
                            stdout=subprocess.PIPE if capture else None)
    return result.stdout.strip() if capture else None


def copy(src, dst):
    if not dst.exists() or src.read_bytes() != dst.read_bytes():
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)


def configure():
    ctypes.windll.kernel32.SetErrorMode(0x8003)
    home = CACHE / 'home'
    for path in (home, home / 'AppData/Local', home / 'AppData/Roaming'):
        path.mkdir(parents=True, exist_ok=True)
    env = os.environ
    # lastchange.py otherwise substitutes one external revision for all repos.
    env.pop('BASE_COMMIT_SUBMISSION_MS', None)
    env.update({k: str(v) for k, v in {
        'TEMP': CACHE, 'TMP': CACHE, 'TMPDIR': CACHE, 'CE8_TEMP': CACHE,
        'HOME': home, 'USERPROFILE': home, 'HOMEDRIVE': home.drive,
        'HOMEPATH': str(home)[len(home.drive):],
        'APPDATA': home / 'AppData/Roaming', 'LOCALAPPDATA': home / 'AppData/Local',
        'CIPD_CACHE_DIR': CACHE / 'cipd', 'UV_CACHE_DIR': CACHE / 'uv',
        'VPYTHON_VIRTUALENV_ROOT': CACHE / 'vpython',
        'CARGO_HOME': CACHE / 'cargo', 'RUSTUP_HOME': CACHE / 'rustup',
        'XDG_CACHE_HOME': CACHE / 'xdg', 'PIP_CACHE_DIR': CACHE / 'pip',
        'PYTHONPYCACHEPREFIX': CACHE / 'pycache',
        'DEPOT_TOOLS_WIN_TOOLCHAIN': 0, 'DEPOT_TOOLS_UPDATE': 0,
        'DEPOT_TOOLS_METRICS': 0, 'GIT_TERMINAL_PROMPT': 0,
        'GCM_INTERACTIVE': 'Never',
        'CE8_VCVARS': VCVARS, 'vs2022_install': VS_ROOT,
        'WINDOWSSDKDIR': SDK, 'PYTHONNOUSERSITE': 1,
        'PATH': os.pathsep.join([str(DEPOT), str(GN.parent), env['PATH']]),
    }.items()})
    # Inherit any command-local Git settings. Avoid editing the user's global
    # configuration or invoking an interactive credential helper for public DEPS.
    count = int(env.get('GIT_CONFIG_COUNT', '0'))
    # The Windows CRT removes environment variables assigned an empty string.
    for key, value in [('http.sslBackend', 'openssl'), ('core.longpaths', 'true'),
                       ('core.autocrlf', 'false')]:
        env[f'GIT_CONFIG_KEY_{count}'] = key
        env[f'GIT_CONFIG_VALUE_{count}'] = value
        count += 1
    env['GIT_CONFIG_COUNT'] = str(count)
    require(VCVARS.is_file(), f'Missing {VCVARS}')
    overlay = CACHE / 'win32-target'
    if overlay.is_dir():
        # Keep the original installation and its x64-only vcvarsall untouched.
        copy(HERE / 'vcvarsall.bat', overlay / 'VC/vcvarsall.bat')
        for folder in ('DIA SDK', 'VC/Redist'):
            origin = VS_ROOT / folder
            for path in origin.rglob('*'):
                if path.is_file() and (path.suffix.lower() == '.dll' or
                                       path.name == 'Microsoft.VCRedistVersion.default.txt'):
                    copy(path, overlay / path.relative_to(VS_ROOT))
        env['GYP_MSVS_OVERRIDE_PATH'] = str(overlay)
    else:
        env['GYP_MSVS_OVERRIDE_PATH'] = str(VS_ROOT)


def verify_tree():
    head = run([GIT, 'rev-parse', 'HEAD'], capture=True)
    require(head == REVISION, f'Unexpected Supermium revision {head}')
    print('Supermium', head, flush=True)


def check_tools():
    version = run([GN, '--version'], capture=True)
    ninja = run([NINJA, '--version'], capture=True)
    require('6e0b557db44b' in version and ninja == '1.12.1', 'Check GN/Ninja pins in DEPS')
    print('GN', version, 'Ninja', ninja)
    run([GN, 'format', '--dry-run', HERE / 'BUILD.gn'])
    run([GN, 'format', '--dry-run', HERE / 'args.gn'])
    check = CACHE / 'ce8-probe'
    check.mkdir(exist_ok=True)
    info = run([sys.executable, SRC / 'build/vs_toolchain.py', 'get_toolchain_dir'],
               cwd=check, capture=True)
    require('10.0.26100.0' in info and '2022' in info, 'Wrong SDK or toolset')
    for cpu in ('x86', 'x64'):
        probe = SRC / 'build/toolchain/win/setup_toolchain.py'
        name = 'environment.' + cpu
        flags = run([sys.executable, probe, os.environ['GYP_MSVS_OVERRIDE_PATH'],
                     SDK, '', 'win', cpu, name], cwd=check, capture=True)
        block = dict(pair.split('=', 1) for pair in
                     (check / name).read_text(encoding='utf8').split('\0') if pair)
        require(re.search(r'vc_bin_dir = .*Hostx64.*' + cpu, flags, re.I),
                f'Wrong compiler for {cpu}')
        libs = [Path(directory) for directory in block['LIB'].split(';') if directory]
        for lib in ('libcmt.lib', 'atls.lib', 'user32.lib', 'ucrt.lib'):
            require(any((folder / lib).is_file() for folder in libs), f'{cpu} missing {lib}')
        print(cpu, 'MSVC/ATL/SDK OK', flush=True)


def require_checkout():
    require(not (SRC / '.git/index.lock').exists(), 'Wait for the existing checkout')
    sparse = run([GIT, 'config', '--bool', '--default', 'false', '--get',
                  'core.sparseCheckout'], capture=True)
    require(sparse == 'false', 'Supermium is still in sparse-checkout mode')
    for name in ('base/BUILD.gn', 'content/shell/BUILD.gn', 'third_party/blink/public/BUILD.gn',
                 'ui/views/BUILD.gn', 'tools/clang/scripts/update.py'):
        require((SRC / name).is_file(), 'Incomplete Supermium tree: ' + name)


def client_config():
    config = CHECKOUT / '.gclient'
    if not config.exists():
        copy(HERE / 'gclient.template', config)
    # Only accept a single unmanaged solution. Do not let an unrelated .gclient
    # switch the root branch, redirect DEPS, or install custom hooks.
    settings = {}
    for node in ast.parse(config.read_text(encoding='utf-8-sig')).body:
        require(isinstance(node, ast.Assign) and len(node.targets) == 1 and
                isinstance(node.targets[0], ast.Name) and
                node.targets[0].id in ('solutions', 'target_os'),
                'Unexpected .gclient directive')
        settings[node.targets[0].id] = ast.literal_eval(node.value)
    solutions = settings.get('solutions', [])
    require(settings.get('target_os') == ['win'] and len(solutions) == 1,
            'Expected exactly one Windows solution in .gclient')
    root = solutions[0]
    require(root.get('managed') is False and root.get('name') == 'src' and
            root.get('url') == 'https://github.com/win32ss/supermium.git' and
            root.get('deps_file', 'DEPS') == 'DEPS' and
            not set(root).difference({'name', 'url', 'managed', 'deps_file', 'custom_vars'}),
            'Expected an unmanaged Supermium checkout in .gclient')


def sync_dependencies(jobs):
    require_checkout()
    client_config()
    # Use the pinned DEPS graph. Skip optional test hooks, landmines, and
    # machine-wide toolchain setup. The Windows hooks below are the ones used
    # by our standalone target with DEPOT_TOOLS_WIN_TOOLCHAIN=0.
    run([os.environ['COMSPEC'], '/d', '/c', DEPOT / 'gclient.bat', 'sync',
         '--no-history', '--nohooks', '--noprehooks', '-j', jobs], cwd=CHECKOUT)
    verify_tree()
    require_checkout()
    update_versions(check_revisions())
    rc = SRC / 'build/toolchain/win/rc/win/rc.exe'
    pin = rc.with_suffix('.exe.sha1')
    digest = pin.read_text(encoding='ascii').strip()
    if not rc.is_file() or hashlib.sha1(rc.read_bytes()).hexdigest() != digest:
        run([sys.executable, SRC / 'third_party/depot_tools/download_from_google_storage.py',
             '--no_resume', '--bucket', 'chromium-browser-clang/rc', '-s', pin])
    require(rc.is_file() and hashlib.sha1(rc.read_bytes()).hexdigest() == digest,
            'Chromium rc.exe does not match the source pin')


def check_revisions():
    deps = (SRC / 'DEPS').read_text(encoding='utf8')
    pins = {'.': REVISION}
    missing = []
    for path, var in [('v8', 'v8'), ('third_party/angle', 'angle'),
                      ('third_party/skia', 'skia'), ('third_party/dawn', 'dawn')]:
        match = re.search(r"'" + var + r"_revision': '([a-f0-9]{40})'", deps)
        require(match and match[1] != '0' * 40, f'Invalid {var}_revision in DEPS')
        expected = pins[path] = match[1]
        repo = SRC / path
        actual = (run([GIT, 'rev-parse', 'HEAD'], cwd=repo, capture=True)
                  if (repo / '.git').exists() else 'missing')
        if actual != expected or not (repo / 'BUILD.gn').is_file():
            missing.append(f'{path}: {actual}, expected {expected} from DEPS')
    require(not missing, 'Incomplete checkout:\n' + '\n'.join(missing))
    return pins


def update_versions(pins):
    # HEAD is pinned above. A shallow Supermium checkout has no earlier
    # Gerrit Change-Id to find with lastchange.py's default log filter.
    for path, macro, header in VERSION_HEADERS:
        flags = [sys.executable, SRC / 'build/util/lastchange.py', '--filter=.*',
                 '--revision-id-only', '-s', path, '-m', macro, '--header', header]
        if path == '.':
            flags.extend(['-o', 'build/util/LASTCHANGE'])
        elif path == 'third_party/dawn':
            flags.extend(['--revision', 'gpu/webgpu/DAWN_VERSION'])
        run(flags, cwd=SRC)
    check_versions(pins)


def check_versions(pins):
    # The upstream script can exit successfully after writing a dummy hash.
    def lines(name):
        file = SRC / name
        require(file.is_file(), f'Missing {name}')
        return file.read_text(encoding='utf8').splitlines()

    for path, macro, header in VERSION_HEADERS:
        require(f'#define {macro} "{pins[path]}"' in lines(header), f'Stale {header}')
    require(lines('gpu/webgpu/DAWN_VERSION') == [pins['third_party/dawn']],
            'Stale gpu/webgpu/DAWN_VERSION')
    timestamp = run([GIT, 'log', '-1', '--format=%ct', 'HEAD'], cwd=SRC, capture=True)
    require(timestamp.isdigit() and int(timestamp) > 0, 'Invalid Supermium commit time')
    year = datetime.datetime.fromtimestamp(int(timestamp), datetime.timezone.utc).year
    require(lines('build/util/LASTCHANGE') ==
            [f'LASTCHANGE={REVISION}', f'LASTCHANGE_YEAR={year}'], 'Stale LASTCHANGE')
    require(lines('build/util/LASTCHANGE.committime') == [timestamp],
            'Stale LASTCHANGE.committime')


def check_dependencies():
    require_checkout()
    check_versions(check_revisions())
    missing = []
    for path in ('build/config/gclient_args.gni', 'build/toolchain/win/rc/win/rc.exe',
                 'third_party/llvm-build/Release+Asserts/bin/clang-cl.exe',
                 'third_party/llvm-build/Release+Asserts/bin/lld-link.exe',
                 'third_party/rust-toolchain/bin/rustc.exe',
                 'buildtools/win/gn.exe', 'third_party/ninja/ninja.exe'):
        if not (SRC / path).is_file():
            missing.append(path)
    require(not missing, 'Incomplete checkout:\n' + '\n'.join(missing))


def stage():
    require_checkout()
    dest = SRC / 'ce8'
    marker = dest / '.ce8-generated'
    require(not dest.exists() or marker.is_file(), f'Refusing to overwrite {dest}')
    dest.mkdir(exist_ok=True)
    marker.write_text(REVISION + '\n', encoding='ascii')
    for path in ('BUILD.gn', 'engine.cc', 'page.cc', 'page.h', 'permissions.h', 'sandbox.cc',
                 'sandbox_startup.h',
                 'abdm_process.h', 'abdm_process.cc', 'download_dialog.h', 'download_dialog.cc',
                 'download_session.h', 'download_session.cc', 'download_delegate.h', 'download_delegate.cc'):
        copy(HERE / path, dest / path)
    for path in (HERE.parent / 'src').iterdir():
        if path.suffix in ('.h', '.cpp') and path.name != 'cef_engine.cpp':
            copy(path, dest / 'src' / path.name)
    OUT.mkdir(parents=True, exist_ok=True)
    if not (OUT / 'args.gn').exists():
        copy(HERE / 'args.gn', OUT / 'args.gn')
    for icon in (HERE.parent / 'icons').glob('*.png'):
        copy(icon, OUT / 'icons' / icon.name)
    print('Staged', dest, flush=True)


def stage_abdm():
    # The previous Temurin test kit is deliberately kept separate.
    root = CACHE / 'ce8-abdm/win7/abdm'
    notices = HERE.parent / 'abdm'
    files = {}
    for folder in ('lib', 'jre'):
        source = root / folder
        for item in source.rglob('*'):
            require(item.resolve() == item.absolute(), 'Unexpected runtime link')
            if item.is_file():
                files[item.relative_to(root).as_posix()] = item
    for name in ABDM_NOTICES:
        files[name] = notices / name
    for name in ('lib/ce8-worker.jar', 'lib/abdm-core.jar', 'lib/LICENSE-ABDM',
                 'jre/bin/java.exe', 'jre/lib/modules', 'jre/release', 'jre/legal/java.base/LICENSE',
                 'THIRD-PARTY.txt', 'LICENSE-m3u8-parser'):
        require(name in files and files[name].is_file() and files[name].stat().st_size,
                'Missing ABDM runtime file: ' + name)
    try:
        check_libraries(files)
    except ValueError as exc:
        raise SystemExit(str(exc)) from None
    target = OUT / 'abdm'
    manifest = 'FILES.sha256'
    for item in target.rglob('*'):
        require(item.resolve() == item.absolute(), 'Unexpected output link')
        if item.is_file():
            name = item.relative_to(target).as_posix()
            require(name in files or name == manifest, 'Stale ABDM dependency in build output')
    rows = []
    for name, item in sorted(files.items()):
        copy(item, target / name)
        with item.open('rb') as stream:
            rows.append(hashlib.file_digest(stream, 'sha256').hexdigest() + '  ' + name)
    (target / manifest).write_text('\n'.join(rows) + '\n', encoding='utf8')


def chromium_notices(licenses, buildfiles):
    # Use the pinned checkout's parser, including its Rust mappings, exclusion
    # list and special cases. Its generic license_file command can silently
    # omit missing metadata, and its default GN root does not include CE8.
    root = str(SRC)
    dirs = licenses.GetThirdPartyDepsFromGNDepsOutput(root, buildfiles)
    require(os.path.normpath('third_party/blink') in dirs, 'Missing Blink in CE8 dependency graph')
    # v8 itself and its bundled notices live outside third_party/.
    dirs.update(p for p in licenses.ADDITIONAL_PATHS if Path(p).parts[0] == 'v8')
    rows = []
    for folder in sorted(dirs):
        try:
            entries, errors = licenses.ParseDir(folder, root, require_license_file=True)
        except licenses.LicenseError:
            raise SystemExit(f'Missing license metadata for {folder}') from None
        require(entries and not errors, f'Incomplete license metadata for {folder}')
        for entry in entries:
            if entry['Shipped'] == licenses.NO:
                continue
            require(entry['License File'], f'Missing license file for {folder}')
            rows.append(entry)
    require(rows, 'Missing shipped Chromium licenses')
    rows.sort(key=lambda m: m['Name'].casefold())
    # The root Supermium LICENSE is packaged separately.
    return licenses.GenerateNoticeFilePlainText(rows, root)


def stage_notices():
    require((OUT / 'build.ninja').is_file(), 'Missing generated CE8 graph')
    graph = run([GN, 'desc', OUT, ROOT_TARGET, 'deps', '--all', '--as=buildfile',
                 '--root-target=' + ROOT_TARGET, '--script-executable=' + sys.executable],
                cwd=SRC, capture=True)
    buildfiles = [line.strip() for line in graph.splitlines() if line.endswith('BUILD.gn')]
    sys.path.insert(0, str(SRC / 'tools/licenses'))
    try:
        import licenses
        content = chromium_notices(licenses, buildfiles)
    finally:
        sys.path.remove(str(SRC / 'tools/licenses'))
    require(content.strip(), 'Missing Chromium third-party notices')
    with tempfile.TemporaryDirectory(dir=OUT) as work:
        tmp = Path(work) / NOTICES
        tmp.write_text(content, encoding='utf8')
        tmp.replace(OUT / NOTICES)
    print('Built', OUT / NOTICES, flush=True)


def ninja_jobs(jobs):
    # A queued sync may already have a smaller -j value for the hard disk.
    # This process-local override applies only to compilation.
    try:
        jobs = int(os.environ.get('CE8_NINJA_JOBS', jobs))
    except ValueError:
        raise SystemExit('Invalid CE8_NINJA_JOBS') from None
    require(jobs > 0, 'CE8_NINJA_JOBS must be positive')
    return jobs


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('step', choices=['tools', 'sync', 'stage', 'check', 'gen', 'build', 'notices'])
    parser.add_argument('-j', type=int, help='Parallel jobs (CE8_NINJA_JOBS overrides build only)')
    args = parser.parse_args()
    if args.j is None:
        args.j = (os.cpu_count() or 1) if args.step == 'build' else 2
    require(args.j > 0, 'Use at least one build job')
    if args.step == 'build':
        args.j = ninja_jobs(args.j)
    configure()
    verify_tree()
    if args.step == 'stage':
        stage()
        return
    if args.step == 'sync':
        # A clean runner receives pinned GN and Ninja via DEPS during sync.
        sync_dependencies(args.j)
    check_tools()
    if args.step == 'tools':
        return
    check_dependencies()
    if args.step in ('check', 'sync'):
        print('CE8 dependency checks passed', flush=True)
        return
    if args.step == 'notices':
        stage_notices()
        return
    stage()
    run([GN, 'gen', 'out/CE8', '--root-target=' + ROOT_TARGET,
         '--script-executable=' + sys.executable])
    if args.step == 'build':
        stage_abdm()
        print(f'Ninja -j {args.j}', flush=True)
        run([NINJA, '-C', 'out/CE8', '-j', args.j, 'ce8:cexplore'])
        for file in ('cexplore.exe', 'ce8_engine.dll', 'content_shell.pak', 'icudtl.dat',
                     'cexplore.runtime_deps'):
            require((OUT / file).is_file(), 'Missing runtime file ' + file)
        stage_notices()
        print('Built', OUT / 'cexplore.exe')


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f'{Path(exc.cmd[0]).name} failed ({exc.returncode})')
