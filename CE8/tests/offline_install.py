"""Local-only offline installation regression. Never produces a release build."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

CE8 = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CE8 / 'setup'), str(CE8 / 'supermium')]
import package
import build

OUT = CE8 / 'build/setup'
NAME = 'CE8-Offline-CEF119-Test-x64.exe'


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def check(ok, message):
    if not ok:
        raise ValueError(message)


def fixture(folder, cef, crt):
    root = CE8 / 'build'
    files = {name: root / name for name in ('cexplore.exe', 'ce8_engine.dll')}
    check(b'libcef.dll' in files['ce8_engine.dll'].read_bytes().lower(), 'Expected CEF test engine')
    # Explicit distribution inputs only. Never include browser profiles or caches.
    files['LICENSE-CE8.txt'] = CE8.parent / 'LICENSE'
    files['LICENSE-CEF.txt'] = cef / 'LICENSE.txt'
    for name in ('chrome_elf.dll', 'd3dcompiler_47.dll', 'libcef.dll', 'libEGL.dll',
                 'libGLESv2.dll', 'snapshot_blob.bin', 'v8_context_snapshot.bin',
                 'vk_swiftshader_icd.json', 'vk_swiftshader.dll', 'vulkan-1.dll'):
        files[name] = cef / 'Release' / name
    for name in ('chrome_100_percent.pak', 'chrome_200_percent.pak', 'icudtl.dat', 'resources.pak'):
        files[name] = cef / 'Resources' / name
    for path in (cef / 'Resources/locales').glob('*.pak'):
        files['locales/' + path.name] = path
    for path in (CE8 / 'icons').glob('*.png'):
        files['icons/' + path.name] = path
    for name in ('msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'msvcp140_atomic_wait.dll',
                 'msvcp140_codecvt_ids.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'concrt140.dll'):
        files[name] = crt / name
    note = folder / 'TEST-ONLY.txt'
    note.write_text('仅供本地验证离线安装。CEF 119 未启用沙箱，请勿用于上网或发布。'
                    '下载组件仅用于安装验证，未接入 CEF。正式内核为 Supermium 144。'
                    '包含 Microsoft Visual C++ 运行库，适用其原有许可。', encoding='utf-8-sig')
    files[note.name] = note
    build.OUT = folder / 'stage'
    build.stage_abdm()
    for path in (build.OUT / 'abdm').rglob('*'):
        if path.is_file():
            files[path.relative_to(build.OUT).as_posix()] = path
    package.check_abdm(files)
    check({'locales/zh-CN.pak', 'locales/en-US.pak', 'icons/ce.png'} <= files.keys(),
          'Missing locales or icons')
    check(all(p.is_file() for p in files.values()), 'Incomplete local fixture')
    return files


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('cef', type=Path)
    parser.add_argument('crt', type=Path)
    args = parser.parse_args()
    target = OUT / NAME
    check(not target.exists(), 'Test installer already exists')
    with tempfile.TemporaryDirectory(dir=OUT) as td:
        folder = Path(td)
        files = fixture(folder, args.cef, args.crt)
        source = folder / 'standalone'
        source.mkdir()
        exe = source / NAME
        package.pack(OUT / 'CE8RegressionStub.exe', files, exe, regression=True)
        check(len(list(source.iterdir())) == 1, 'Sidecar file in source directory')
        expected = {name: digest(path) for name, path in files.items()}
        dest = folder / '离线 安装测试'
        # Run the native wizard code against only the single packaged EXE.
        env = dict(os.environ, PATH=str(Path(os.environ['SystemRoot']) / 'System32'))
        def run(cmd, timeout=240):
            return subprocess.run(cmd, cwd=source, env=env, capture_output=True, timeout=timeout,
                                  creationflags=subprocess.CREATE_NO_WINDOW).returncode
        check(run([OUT / 'setup_test.exe', 'verify', exe, dest]) == 2 and not dest.exists(),
              'Release wizard accepted test package')
        check(run([OUT / 'setup_regression_test.exe', 'wizard', exe, dest]) == 0,
              'Native offline installation failed')
        actual = {p.relative_to(dest).as_posix(): digest(p) for p in dest.rglob('*') if p.is_file()}
        check(actual == expected, 'Installed inventory or digest mismatch')
        java = dest / 'abdm/jre/bin/java.exe'
        check(run([java, '-XX:-UsePerfData', '-Duser.home=' + str(dest),
                   '-Djava.io.tmpdir=' + str(folder), '-version'], 40) == 0, 'Private Java failed')
        check(run([OUT / 'setup_regression_test.exe', 'verify', exe, dest]) == 3,
              'Existing installation was not rejected')
        check(not any(folder.glob('*.install-*')), 'Leftover installer files')
        print('CEF119 TEST ONLY. Verified offline files', len(actual), 'bytes', exe.stat().st_size,
              'SHA256', digest(exe), flush=True)
        exe.rename(target)


if __name__ == '__main__':
    main()
