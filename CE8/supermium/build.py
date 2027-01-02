"""Build CE8 against an existing, pinned, unmanaged Supermium checkout."""
import argparse
import ast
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


def progress(done, total):
    # gclient disables its dynamic project count on non-interactive stdout.
    # Report only completed, verifiable operations in the surrounding step.
    if os.environ.get('CE8_PROGRESS') == '1':
        print(f'CE8-COUNT [{done}/{total}] operations', flush=True)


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
    import ctypes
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
    progress(1, 5)
    # Use the pinned DEPS graph. Skip optional test hooks, landmines, and
    # machine-wide toolchain setup. The Windows hooks below are the ones used
    # by our standalone target with DEPOT_TOOLS_WIN_TOOLCHAIN=0.
    run([os.environ['COMSPEC'], '/d', '/c', DEPOT / 'gclient.bat', 'sync',
         '--no-history', '--nohooks', '--noprehooks', '-j', jobs], cwd=CHECKOUT)
    progress(2, 5)
    verify_tree()
    require_checkout()
    update_versions(check_revisions())
    progress(3, 5)
    rc = SRC / 'build/toolchain/win/rc/win/rc.exe'
    pin = rc.with_suffix('.exe.sha1')
    digest = pin.read_text(encoding='ascii').strip()
    if not rc.is_file() or hashlib.sha1(rc.read_bytes()).hexdigest() != digest:
        run([sys.executable, SRC / 'third_party/depot_tools/download_from_google_storage.py',
             '--no_resume', '--bucket', 'chromium-browser-clang/rc', '-s', pin])
    require(rc.is_file() and hashlib.sha1(rc.read_bytes()).hexdigest() == digest,
            'Chromium rc.exe does not match the source pin')
    progress(4, 5)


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


def ensure_gfx_buildflags():
    # Supermium's paint_vector_icon.cc includes chrome_paths.h. The stock
    # //ui/gfx target has no ordering edge to two of its generated headers.
    path = SRC / 'ui/gfx/BUILD.gn'
    data = path.read_bytes()
    newline = b'\r\n' if b'\r\n' in data else b'\n'
    paint = b'    public_deps += [ "//cc/paint" ]'
    original = newline.join([paint, b'    deps += [ "//third_party/harfbuzz-ng" ]'])
    patched = newline.join([
        paint,
        b'    deps += [',
        b'      "//extensions/buildflags",',
        b'      "//third_party/harfbuzz-ng",',
        b'      "//third_party/widevine/cdm:buildflags",',
        b'    ]',
    ])
    require(data.count(paint) == 1, 'Unexpected //ui/gfx paint dependencies')
    if patched in data:
        return
    require(original in data, 'Unexpected //ui/gfx dependencies for paint_vector_icon.cc')
    path.write_bytes(data.replace(original, patched))


def ensure_dwrite_fake():
    # The pinned Mojo interface has three more methods than its test double.
    # The fake has no unique-name index. Answer every request, including the
    # existing synchronous stubs, using the proxy's normal "not found" values.
    declarations = b"""  void GetUniqueFontLookupMode(
      GetUniqueFontLookupModeCallback callback) override;
  void GetUniqueNameLookupTableIfAvailable(
      GetUniqueNameLookupTableIfAvailableCallback callback) override;
  void GetUniqueNameLookupTable(
      GetUniqueNameLookupTableCallback callback) override;
"""
    definitions = b"""void FakeFontCollection::GetUniqueFontLookupMode(
    GetUniqueFontLookupModeCallback callback) {
  std::move(callback).Run(blink::mojom::UniqueFontLookupMode::kSingleLookups);
}

void FakeFontCollection::GetUniqueNameLookupTableIfAvailable(
    GetUniqueNameLookupTableIfAvailableCallback callback) {
  std::move(callback).Run(false, base::ReadOnlySharedMemoryRegion());
}

void FakeFontCollection::GetUniqueNameLookupTable(
    GetUniqueNameLookupTableCallback callback) {
  std::move(callback).Run(base::ReadOnlySharedMemoryRegion());
}

"""
    edits = {
        'h': [(b'  void MatchUniqueFont(', declarations + b'  void MatchUniqueFont(')],
        'cc': [
            (b'#include "base/strings/string_util.h"',
             b'#include "base/memory/read_only_shared_memory_region.h"\n'
             b'#include "base/strings/string_util.h"'),
            (b'  message_types_.push_back(MessageType::kMapCharacters);',
             b"""  message_types_.push_back(MessageType::kMapCharacters);
  if (fonts_.empty() || text.empty()) {
    std::move(callback).Run(blink::mojom::MapCharactersResult::New(
        UINT32_MAX, u"", text.size(), 1.0f, std::move(font_style)));
    return;
  }"""),
            (b'void FakeFontCollection::MatchUniqueFont(',
             definitions + b'void FakeFontCollection::MatchUniqueFont('),
            (b'MatchUniqueFontCallback callback) {}',
             b'MatchUniqueFontCallback callback) {\n  std::move(callback).Run(base::File(), 0);\n}'),
            (b'FallbackFamilyAndStyleForCodepointCallback callback) {}',
             b'FallbackFamilyAndStyleForCodepointCallback callback) {\n'
             b'  std::move(callback).Run(blink::mojom::FallbackFamilyAndStyle::New("", 0, 0, 0));\n}'),
        ],
    }
    apply_pinned_edits('DWrite fake', {
        'content/test/dwrite_font_fake_sender_win.' + suffix: replacements
        for suffix, replacements in edits.items()
    })


def apply_pinned_edits(label, edits):
    """Validate every file in a patch against the pin before writing any of them."""
    updates = {}
    for name, replacements in edits.items():
        path = SRC / name
        original = subprocess.check_output([GIT, 'cat-file', 'blob', REVISION + ':' + name], cwd=SRC)
        patched = original
        for before, after in replacements:
            require(patched.count(before) == 1, f'Unexpected {label} source: {name}')
            patched = patched.replace(before, after)
        data = path.read_bytes()
        if b'\r\n' in data:
            original = original.replace(b'\n', b'\r\n')
            patched = patched.replace(b'\n', b'\r\n')
        if data != patched:
            require(data == original, f'Unexpected {label} edits: {name}')
            updates[path] = patched
    for path, data in updates.items():
        path.write_bytes(data)


def ensure_observer_policy():
    # Supermium's base/observer_list.h takes a bool as its third argument.
    # Dropping the argument would enable reentrancy by default.
    apply_pinned_edits('ObserverList', {
        'third_party/blink/renderer/platform/scheduler/public/frame_or_worker_scheduler.h': [
            (b'base::ObserverListReentrancyPolicy::kDisallowReentrancy',
             b'/*allow_reentrancy=*/false'),
        ],
    })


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


# In this pinned graph several BUILD.gn files wrap a different source tree.
# Match complete paths before Chromium groups all third_party/gn/* together.
# A new sibling must go through the normal metadata check.
NOTICE_ALIASES = {
    'base/BUILD.gn': 'base/third_party/nspr',
    # Chromium omits the buildtools wrapper. Both CE8 binaries link libc++.
    'buildtools/third_party/libc++/BUILD.gn': 'third_party/libc++',
    'net/BUILD.gn': 'net/third_party/mozilla_win',
    'skia/BUILD.gn': 'third_party/skia',
    'third_party/crashpad/crashpad/third_party/zlib/BUILD.gn': 'third_party/zlib',
    'third_party/perfetto/protos/third_party/pprof/BUILD.gn': 'third_party/perfetto',
    'third_party/perfetto/protos/third_party/simpleperf/BUILD.gn': 'third_party/perfetto',
    'third_party/rust/temporal_capi/BUILD.gn': 'third_party/rust/temporal_capi/v0_1',
    # //url compiles Mozilla's url_parse.cc without a separate GN target.
    'url/BUILD.gn': 'url/third_party/mozilla',
}
DXC = 'third_party/dawn/third_party/dxc/'
REACTOR = 'third_party/swiftshader/src/Reactor/BUILD.gn'
SWIFT_DEPS = 'third_party/swiftshader/third_party/'
CATAPULT = 'third_party/catapult/'
TRACE_DEPS = CATAPULT + 'tracing/third_party/'
# These sources and headers are compiled inside another target. Collect
# their notices in addition to the parent target's own metadata.
NESTED_NOTICES = {
    'third_party/protobuf/BUILD.gn': (
        ('utf8_range', 'third_party/protobuf/third_party/utf8_range/LICENSE'),
    ),
    'v8/BUILD.gn': (
        ('rapidhash (V8)', 'v8/third_party/rapidhash-v8/LICENSE'),
        ('SipHash (V8)', 'v8/third_party/siphash/LICENSE'),
        ('UTF-8 decoder (V8)', 'v8/third_party/utf8-decoder/LICENSE'),
    ),
}
# generate_about_tracing flattens the viewer into content resources. These
# scripts are in the pinned viewer's load sequence, even the ones marked
# "Shipped: no" in Catapult's metadata. They have no separate GN targets.
TRACE_NOTICES = (
    ('Catapult tracing', CATAPULT + 'LICENSE', CATAPULT + 'tracing/LICENSE'),
    ('Polymer (Catapult)', CATAPULT + 'third_party/polymer/LICENSE.polymer',
     CATAPULT + 'third_party/polymer/components/polymer/LICENSE.txt'),
    ('D3 (Catapult)', TRACE_DEPS + 'd3/LICENSE'),
    ('gl-matrix (Catapult)', TRACE_DEPS + 'gl-matrix/LICENSE.md'),
    ('jpeg-js (Catapult)', TRACE_DEPS + 'jpeg-js/LICENSE'),
    ('JSZip (Catapult)', TRACE_DEPS + 'jszip/LICENSE.markdown'),
    ('Oboe (Catapult)', TRACE_DEPS + 'oboe/LICENCE'),
    ('Pako (Catapult)', TRACE_DEPS + 'pako/LICENSE'),
)
# These upstream subprojects have license texts but no usable README.chromium.
# The Open Screen URL target forwards to //url. The protocol definitions and
# DevTools client variations also use the Chromium root license.
NOTICE_FILES = {
    'third_party/openscreen/src/third_party/googleurl/BUILD.gn':
        ('Chromium URL', 'LICENSE'),
    'third_party/perfetto/protos/third_party/chromium/BUILD.gn':
        ('Chromium tracing protos', 'LICENSE'),
    'third_party/devtools-frontend/src/front_end/third_party/chromium/client-variations/BUILD.gn':
        ('Chromium client variations', 'LICENSE', 'third_party/devtools-frontend/src/LICENSE'),
    'third_party/dawn/third_party/gn/dxc/BUILD.gn':
        ('DirectX Shader Compiler', DXC + 'LICENSE.TXT', DXC + 'ThirdPartyNotices.txt'),
    'third_party/swiftshader/third_party/marl/BUILD.gn':
        ('Marl', 'third_party/swiftshader/third_party/marl/LICENSE'),
}


def trace_source_notices():
    # These attributions are embedded in the scripts, outside LICENSE files.
    deps = SRC / TRACE_DEPS
    ranks = (deps / 'mannwhitneyu/mannwhitneyu.js').read_text(encoding='utf8')
    credits = sorted(set(re.findall(r'The MIT License, Copyright \(c\) [^\n]+', ranks)))
    require(len(credits) == 2, 'Review Catapult Mann-Whitney attributions')
    # Use only the standard MIT terms, without the project's own attribution.
    terms = (HERE.parents[1] / 'LICENSE').read_text(encoding='utf8')
    _, start, body = terms.partition('Permission is hereby granted, free of charge')
    require(start and 'THE SOFTWARE IS PROVIDED' in body, 'Missing MIT terms')
    jpeg = (deps / 'jpeg-js/jpeg-js-decoder.js').read_text(encoding='utf8')
    decoder = re.search(r'/\*\s*(Copyright 2011 notmasteryet[^*]+)\*/', jpeg)
    require(decoder and 'Apache License, Version 2.0' in decoder[1],
            'Review Catapult JPEG decoder attribution')
    return '\n'.join(['-' * 20, 'Mann-Whitney U Test (Catapult)', '-' * 20,
                      *credits, start + body, '-' * 20, 'JPEG decoder (Catapult)',
                      '-' * 20, decoder[1].strip()])


def subzero_regex_notices():
    # LLVM's license lists COPYRIGHT.regex, but this subset keeps the original
    # OpenBSD notices in the sources. The public header, regex implementation
    # and strlcpy have three distinct notices. Never include the source bodies.
    support = SRC / SWIFT_DEPS / 'llvm-subzero/lib/Support'
    notices = []
    for name in ('regex_impl.h', 'regcomp.c', 'regstrlcpy.c'):
        source = support / name
        require(source.is_file(), 'Missing OpenBSD notice source: ' + name)
        header, end, _ = source.read_text(encoding='utf8').partition('*/')
        require(header.startswith('/*') and end and 'OpenBSD' in header and
                'Copyright' in header and 'THIS SOFTWARE' in header.upper(),
                'Incomplete OpenBSD notice: ' + name)
        notices.append(header + end)
    return '\n'.join(['-' * 20, 'OpenBSD (LLVM Subzero)', '-' * 20, *notices])


def chromium_notices(licenses, buildfiles):
    # Use the pinned checkout's parser, including its Rust mappings, exclusion
    # list and special cases. Its generic license_file command can silently
    # omit missing metadata, and its default GN root does not include CE8.
    root = str(SRC)
    normal = []
    aliases = set()
    extra = set()
    embedded = set()
    for name in buildfiles:
        relative = Path(os.path.relpath(name, root)).as_posix()
        extra.update(NESTED_NOTICES.get(relative, ()))
        if relative == 'third_party/angle/BUILD.gn':
            aliases.add(os.path.normpath('third_party/angle/src/common/third_party/xxhash'))
        if relative == REACTOR:
            # The pinned x64 Reactor compiles both sets of sources directly.
            # Keep Reactor in normal so SwiftShader itself is still included.
            embedded.add(subzero_regex_notices)
            extra.add(('Subzero', SWIFT_DEPS + 'subzero/LICENSE.TXT'))
            extra.add(('LLVM (Subzero)', SWIFT_DEPS + 'llvm-subzero/LICENSE.TXT'))
        require(relative != SWIFT_DEPS + 'llvm-10.0/BUILD.gn',
                'Review SwiftShader LLVM 10 licenses before switching backends')
        if relative == CATAPULT + 'tracing/BUILD.gn':
            extra.update(TRACE_NOTICES)
            embedded.add(trace_source_notices)
        elif relative in NOTICE_ALIASES:
            aliases.add(os.path.normpath(NOTICE_ALIASES[relative]))
        elif relative in NOTICE_FILES:
            extra.add(NOTICE_FILES[relative])
        else:
            normal.append(name)
    dirs = licenses.GetThirdPartyDepsFromGNDepsOutput(root, normal)
    dirs.update(aliases)
    require(os.path.normpath('third_party/blink') in dirs, 'Missing Blink in CE8 dependency graph')
    # v8 itself and its bundled notices live outside third_party/.
    dirs.update(p for p in licenses.ADDITIONAL_PATHS if Path(p).parts[0] == 'v8')
    rows = []
    for name, *paths in sorted(extra):
        for path in paths:
            file = SRC / path
            require(file.is_file() and file.stat().st_size, 'Missing license file for ' + name)
        rows.append({'Name': name, 'License File': paths})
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
    content = licenses.GenerateNoticeFilePlainText(rows, root)
    require(content.strip(), 'Missing Chromium third-party notices')
    for source_notices in sorted(embedded, key=lambda fn: fn.__name__):
        content += '\n' + source_notices()
    return content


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
    parser.add_argument('step', choices=['tools', 'sync', 'stage', 'check', 'gen', 'build',
                                         'compile', 'notices'])
    parser.add_argument('-j', type=int, help='Parallel jobs (CE8_NINJA_JOBS overrides build only)')
    parser.add_argument('--from-shards', action='store_true',
                        help='Consume checked objects from this split Actions run')
    args = parser.parse_args()
    if args.from_shards:
        require(args.step == 'compile' and os.environ.get('GITHUB_ACTIONS') == 'true'
                and os.environ.get('CE8_TARGET') == 'split', 'Expected the split compile job')
    compiling = args.step in ('build', 'compile')
    if args.j is None:
        args.j = (os.cpu_count() or 1) if compiling else 2
    require(args.j > 0, 'Use at least one build job')
    if compiling:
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
        if args.step == 'sync':
            progress(5, 5)
        print('CE8 dependency checks passed', flush=True)
        return
    if args.step == 'notices':
        stage_notices()
        return
    if args.step == 'compile':
        # CI already generated and checked this graph in the preceding step.
        for name in ('build.ninja', 'cexplore.runtime_deps', NOTICES):
            require((OUT / name).is_file(), 'Run the generate step first: missing ' + name)
    else:
        stage()
        ensure_gfx_buildflags()
        ensure_dwrite_fake()
        ensure_observer_policy()
        run([GN, 'gen', 'out/CE8', '--root-target=' + ROOT_TARGET,
             '--script-executable=' + sys.executable])
    if compiling:
        stage_abdm()
        graph = []
        if args.from_shards:
            import shards
            graph = ['-f', shards.assemble(NINJA, OUT, DOWNLOADS)]
        print(f'Ninja -j {args.j}', flush=True)
        run([NINJA, '-C', 'out/CE8', *graph, '-j', args.j, 'ce8:cexplore'])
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
