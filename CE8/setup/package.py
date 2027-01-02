"""Append a reviewed, explicit CE8 runtime file list to the Win32 installer."""
import argparse
from contextlib import closing
import hashlib
import json
import mmap
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import struct
import sys
import tempfile
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'abdm'))
from bundle import check_libraries
sys.path.pop(0)

MAGIC = b'CE8PKG01'
NOTICE = 'THIRD-PARTY-Chromium.txt'
# Native Windows x64 with CE8's pinned args.gn. CE8's data_deps supply the
# snapshot, Crashpad and shell resources. //ui/gl supplies the graphics stack.
BROWSER = {'cexplore.exe', 'ce8_engine.dll', 'content_shell.pak', 'icudtl.dat',
           'v8_context_snapshot.bin', 'snapshot_blob.bin', 'crashpad_handler.exe',
           'dbghelp.dll', 'dbgcore.dll', 'dxil.dll', 'dxcompiler.dll',
           'libEGL.dll', 'libGLESv2.dll', 'd3dcompiler_47.dll', 'vulkan-1.dll',
           'vk_swiftshader.dll', 'vk_swiftshader_icd.json'}
# The SDK's debugger DLLs import CRT API sets. Keep the complete x64
# redistributable together, including the core API sets used by ucrtbase.
UCRT_REDIR = 'Redist/10.0.26100.0/ucrt/DLLs/x64'
UCRT = frozenset(
    {'ucrtbase.dll'} |
    {'api-ms-win-crt-' + part + '-l1-1-0.dll' for part in (
        'conio', 'convert', 'environment', 'filesystem', 'heap', 'locale', 'math',
        'multibyte', 'private', 'process', 'runtime', 'stdio', 'string', 'time', 'utility')} |
    {'api-ms-win-core-' + part + '.dll' for part in (
        'console-l1-1-0', 'console-l1-2-0', 'datetime-l1-1-0', 'debug-l1-1-0',
        'errorhandling-l1-1-0', 'fibers-l1-1-0', 'fibers-l1-1-1', 'file-l1-1-0',
        'file-l1-2-0', 'file-l2-1-0', 'handle-l1-1-0', 'heap-l1-1-0',
        'interlocked-l1-1-0', 'kernel32-legacy-l1-1-1', 'libraryloader-l1-1-0',
        'localization-l1-2-0', 'memory-l1-1-0', 'namedpipe-l1-1-0',
        'processenvironment-l1-1-0', 'processthreads-l1-1-0', 'processthreads-l1-1-1',
        'profile-l1-1-0', 'rtlsupport-l1-1-0', 'string-l1-1-0', 'synch-l1-1-0',
        'synch-l1-2-0', 'sysinfo-l1-1-0', 'sysinfo-l1-2-0', 'timezone-l1-1-0',
        'util-l1-1-0')})
# content_shell is testonly. GN reports the test harness, debug symbols and
# DevTools inputs as well as the files needed by an installed browser. Keep
# these exceptions separate from the positive list of files we may open.
NET_TEST_DIRS = {'../../net/data/' + d + '/' for d in (
    'cert_net_fetcher_impl_unittest', 'dns', 'ov_name_constraints',
    'parse_certificate_unittest', 'ssl', 'url_request_unittest')}
BUILD_ONLY = {'content_shell.pak.info', 'test_trace_processor.dll',
              'VkLayer_khronos_validation.dll', 'VkICD_mock_icd.dll',
              'angledata/VkLayer_khronos_validation.json', 'angledata/VkICD_mock_icd.json'}
ICONS = {'icons/' + p.name for p in (HERE.parent / 'icons').glob('*.png')}
REQUIRED = BROWSER | UCRT | ICONS | {NOTICE, 'icons/ce.png',
            'abdm/lib/abdm-core.jar', 'abdm/lib/ce8-worker.jar',
            'abdm/lib/LICENSE-ABDM', 'abdm/jre/bin/java.exe', 'abdm/jre/lib/modules',
            'abdm/jre/legal/java.base/LICENSE', 'abdm/THIRD-PARTY.txt',
            'abdm/LICENSE-m3u8-parser', 'abdm/FILES.sha256', 'abdm/jre/release',
            'abdm/jre/bin/server/jvm.dll', 'abdm/jre/bin/java.dll', 'abdm/jre/bin/jli.dll',
            'abdm/jre/bin/msvcp140.dll', 'abdm/jre/bin/vcruntime140.dll',
            'abdm/jre/bin/vcruntime140_1.dll', 'abdm/jre/bin/ucrtbase.dll'}


def validate(name):
    parts = name.split('/')
    if (len(name) > 220 or not re.fullmatch(r'[-+A-Za-z0-9_./ $()@]+', name) or
            any(not p or p != p.strip(' .') or
                re.fullmatch(r'(?i)(aux|prn|con|nul|com\d|lpt\d)(\..*)?', p)
                for p in parts)):
        raise ValueError('Invalid package path')


def check_abdm(files):
    inventory = 'abdm/FILES.sha256'
    remaining = {name for name in files if name.startswith('abdm/') and name != inventory}
    for line in files[inventory].read_text(encoding='utf8').splitlines():
        digest, _, rel = line.partition('  ')
        name = 'abdm/' + rel
        if name not in remaining or not re.fullmatch(r'[0-9a-f]{64}', digest):
            raise ValueError('Unexpected ABDM inventory entry')
        remaining.remove(name)
        with files[name].open('rb') as stream:
            if hashlib.file_digest(stream, 'sha256').hexdigest() != digest:
                raise ValueError('Modified ABDM runtime file')
    if remaining:
        raise ValueError('Unlisted ABDM runtime file')
    check_libraries({name[5:]: file for name, file in files.items() if name.startswith('abdm/')})


def local(root, name):
    path = root / name
    if path.resolve() != path:
        raise ValueError('Unexpected runtime link')
    return path


def ucrt_files(sdk=None):
    """Read only the reviewed SDK redistributable, independent of GN and Java."""
    if sdk is None:
        vs = Path(os.environ.get('CE8_VS_ROOT', r'F:\VS2022'))
        sdk = os.environ.get('CE8_WINDOWS_SDK', vs / 'Windows Kits/10')
    folder = local(Path(sdk).absolute(), UCRT_REDIR)
    if not folder.is_dir():
        raise ValueError('Missing Windows SDK x64 UCRT directory: ' + UCRT_REDIR)
    entries = {p.name for p in folder.iterdir()}
    if entries - UCRT:
        raise ValueError('Unexpected entry in Windows SDK x64 UCRT directory')
    if UCRT - entries:
        raise ValueError('Missing UCRT files: ' + ', '.join(sorted(UCRT - entries)))
    files = {}
    for name in sorted(UCRT):
        path = local(folder, name)
        if not path.is_file() or not path.stat().st_size:
            raise ValueError('Missing or empty UCRT file: ' + name)
        if path.stat().st_nlink > 1:
            raise ValueError('Unexpected UCRT hard link: ' + name)
        files[name] = path
    return files


def browser_files(lines):
    """Review GN output without dereferencing any path, even on a partial build."""
    selected = set()
    for line in lines:
        raw = line.strip().replace('\\', '/')
        if not raw or raw in NET_TEST_DIRS:
            continue
        entry = PureWindowsPath(raw)
        if entry.anchor or '..' in entry.parts:
            raise ValueError('External runtime dependency, review before staging')
        name = entry.as_posix()
        validate(name)
        if (name in BUILD_ONLY or entry.suffix.lower() in ('.pdb', '.exp', '.lib') or
                name.startswith(('gen/third_party/devtools-frontend/src/',
                                 'pyproto/google/protobuf/', 'test_fonts/'))):
            continue
        if raw.endswith('/') or not (name in BROWSER or
                                     re.fullmatch(r'locales/[\w-]+\.pak', name)):
            raise ValueError('Review runtime output: ' + name)
        selected.add(name)
    if not BROWSER <= selected:
        raise ValueError('Missing runtime files: ' + ', '.join(sorted(BROWSER - selected)))
    return selected


def runtime(root):
    # Never recurse through out/CE8 (profiles, logs, compiler intermediates).
    root = root.resolve(strict=True)
    manifest = local(root, 'cexplore.runtime_deps')
    names = browser_files(manifest.read_text(encoding='utf8').splitlines())
    files = {name: local(root, name) for name in names}
    files.update(ucrt_files())
    # These files are staged separately. Stale icons and unlisted locale packs
    # from other builds must not enter a clean installer.
    for name in ICONS | {NOTICE}:
        path = local(root, name)
        if path.is_file():
            files[name] = path
    for path in local(root, 'abdm').rglob('*'):
        name = path.relative_to(root).as_posix()
        validate(name)
        if local(root, name).is_file():
            files[name] = path
    if not REQUIRED <= files.keys():
        raise ValueError('Missing runtime files: ' + ', '.join(sorted(REQUIRED - files.keys())))
    if not all(p.is_file() for p in files.values()):
        raise ValueError('Missing runtime dependency listed by GN')
    check_abdm(files)
    files['LICENSE-CE8.txt'] = HERE.parents[1] / 'LICENSE'
    files['LICENSE-Supermium.txt'] = root.parents[1] / 'LICENSE'
    return files


def report(done, total):
    if os.environ.get('CE8_PROGRESS') == '1':
        print(f'CE8-COUNT [{done}/{total}] completed', flush=True)


def pack(stub, files, output, *, regression=False):
    # Only the dedicated, visibly labelled regression wizard reads test payloads.
    if any(Path(n).name.lower() == 'libcef.dll' for n in files) != regression:
        raise ValueError('Engine and wizard do not match')
    if regression and (stub.name != 'CE8RegressionStub.exe' or 'content_shell.pak' in files):
        raise ValueError('Expected the isolated CEF test wizard')
    if not 0 < len(files) <= 20000 or len({n.lower() for n in files}) != len(files):
        raise ValueError('Empty, oversized or ambiguous package')
    if output.exists():
        raise FileExistsError(output)
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        tmp = Path(work) / 'setup.tmp'
        with stub.open('rb') as src, tmp.open('xb') as out:
            shutil.copyfileobj(src, out)
            start = out.tell()
            for done, (name, path) in enumerate(sorted(files.items()), 1):
                validate(name)
                with path.open('rb') as f:
                    digest = hashlib.file_digest(f, 'sha256').digest()
                    size = f.seek(0, 2)
                    f.seek(0)
                    out.write(struct.pack('<IQ32s', len(name), size, digest))
                    out.write(name.encode('ascii'))
                    shutil.copyfileobj(f, out, 1024 * 1024)
                if done % 25 == 1 and done < len(files):
                    report(done, len(files))
            out.write(struct.pack('<QI8s', start, len(files), b'CE8TST01' if regression else MAGIC))
        tmp.rename(output)
        report(len(files), len(files))


class Image(NamedTuple):
    dll: bool
    gui: bool
    imports: set[str]
    exports: set[bytes]


def read_image(path):
    # Use only the developer checkout's reader. Never import code from the
    # proposed package directory or load a DLL to discover its dependencies.
    downloads = Path(os.environ.get('CE8_DOWNLOADS', HERE.parents[2] / 'downloads'))
    reader = (downloads / 'supermium/src/third_party/pefile_py3').resolve()
    if not (reader / 'pefile.py').is_file():
        raise ValueError('Missing Supermium PE reader')
    sys.path.insert(0, str(reader))
    try:
        import pefile
    finally:
        sys.path.pop(0)
    if Path(pefile.__file__).resolve() != reader / 'pefile.py':
        raise ValueError('Unexpected PE reader')
    try:
        with closing(pefile.PE(str(path), fast_load=True)) as pe:
            if pe.FILE_HEADER.Machine != 0x8664 or pe.OPTIONAL_HEADER.Magic != 0x20b:
                raise ValueError('Expected Windows x64 image: ' + path.name)
            tables = ('DIRECTORY_ENTRY_IMPORT', 'DIRECTORY_ENTRY_DELAY_IMPORT')
            pe.parse_data_directories(directories=[0, 1, 13])  # exports, imports, delay imports
            imports = {item.dll.decode('ascii').lower() for table in tables
                       for item in getattr(pe, table, ())}
            exports = {item.name for item in getattr(getattr(pe, 'DIRECTORY_ENTRY_EXPORT', None),
                                                     'symbols', ())
                       if item.name and item.address and not item.forwarder}
            return Image(pe.is_dll(), pe.OPTIONAL_HEADER.Subsystem == 2, imports, exports)
    except (pefile.PEFormatError, UnicodeError, struct.error) as exc:
        raise ValueError('Invalid Windows image: ' + path.name) from exc


def check_native(files, stub):
    # Each process must find its own redistributables without using the
    # developer's PATH. In particular, Java's private CRT cannot supply CE8's.
    java = 'abdm/jre/bin/'
    browser_libs = {name.lower() for name in files if '/' not in name}
    java_libs = {name[len(java):].lower() for name in files if name.startswith(java)}
    # The JLI launcher loads this VM before the JDK's native libraries,
    # such as awt.dll, import it by basename.
    if 'server/jvm.dll' in java_libs:
        java_libs.add('jvm.dll')
    runtime = re.compile(r'(?:api-ms-win-crt-[\w-]+|ucrtbase[d]?|(?:msvcp|msvcr|vcruntime|'
                         r'concrt|vcomp)\d+[\w-]*|java|jvm|jli|jimage|verify|zip)\.dll')
    for name, path in [('', stub), *files.items()]:
        if path.suffix.lower() not in ('.exe', '.dll'):
            continue
        image = read_image(path)
        if image.dll != (path.suffix.lower() == '.dll'):
            raise ValueError('Wrong Windows image type: ' + path.name)
        if 'libcef.dll' in image.imports:
            raise ValueError('Unexpected CEF import: ' + path.name)
        if not name or name == 'cexplore.exe':
            if not image.gui or 'ce8_engine.dll' in image.imports:
                raise ValueError('Expected standalone GUI executable: ' + path.name)
        if name == 'cexplore.exe' and b'CE8_InitSandboxV1' not in image.exports:
            raise ValueError('Missing sandbox export')
        if name == 'ce8_engine.dll' and b'CE8_GetEngineV1' not in image.exports:
            raise ValueError('Missing engine export')
        local_libs = java_libs if name.startswith(java) else browser_libs if name else set()
        for lib in sorted(image.imports - local_libs):
            if runtime.fullmatch(lib):
                raise ValueError('Missing local runtime for ' + path.name + ': ' + lib)


def reviewed_runtime(root):
    files = runtime(root)
    for name, path in files.items():
        if not path.is_file() or ((name in REQUIRED or not name.startswith('abdm/'))
                                  and not path.stat().st_size):
            raise ValueError('Missing or empty offline dependency: ' + name)
    # The engine resolves the EXE's sandbox API dynamically, by name.
    with files['ce8_engine.dll'].open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as pe:
        if pe.find(b'libcef.dll') != -1 or pe.find(b'CE8_InitSandboxV1\0') == -1:
            raise ValueError('Expected the Supermium sandbox build: ce8_engine.dll')
    icd = json.loads(files['vk_swiftshader_icd.json'].read_text(encoding='utf8'))
    if PureWindowsPath(icd['ICD']['library_path']) != PureWindowsPath('vk_swiftshader.dll'):
        raise ValueError('Expected the packaged SwiftShader DLL')
    check_native(files, HERE.parent / 'build/setup/CE8SetupPreview.exe')
    return files


def offline(root, output):
    pack(HERE.parent / 'build/setup/CE8SetupPreview.exe', reviewed_runtime(root), output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('root', type=Path, help='GN output directory out/CE8')
    parser.add_argument('output', type=Path, help='New setup executable')
    args = parser.parse_args()
    offline(args.root, args.output)
