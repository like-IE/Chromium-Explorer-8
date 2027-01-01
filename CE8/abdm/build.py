"""Compile the pinned ABDM core, without its Compose UI or global Gradle caches."""
from pathlib import Path
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import zipfile

HERE = Path(__file__).resolve().parent
CACHE = Path(os.environ.get('CE8_DOWNLOADS', HERE.parents[2] / 'downloads')) / 'toolcache'
WORK = CACHE / 'ce8-abdm'
SRC = WORK / 'src'
OUT = WORK / 'runtime'
KOTLIN = WORK / 'kotlinc/lib'
ABI = '361e8d2543b31722664b2d3c5b886367ab8e0b29'
KZIP = 'kotlin-compiler-2.5.0.zip'
AZIP = 'ABDownloadManager_1.12.0_windows_x64.zip'
DIGESTS = {
    KZIP: 'eed3e0c994d7588d27f74e80c5623a97118006d78ed2c5bb756af97903815a27',
    AZIP: 'af84f28988f1d0b76a3064ab205de7317f8cc7ec5fc329aa49abd48d1e3e445c',
}
DEPS = ('kotlin-stdlib-2.', 'kotlinx-coroutines-core-jvm-', 'okhttp-jvm-',
        'okhttp-coroutines-', 'okio-jvm-', 'kotlinx-datetime-jvm-',
        'kotlinx-serialization-core-jvm-', 'kotlinx-serialization-json-jvm-',
        'arrow-core-jvm-', 'arrow-atomic-jvm-', 'arrow-annotations-jvm-',
        'm3u8-parser-', 'annotations-23.', 'atomicfu-jvm-')


def engine_sources():
    core = SRC / 'downloader/core/src'
    shared = SRC / 'shared/utils/src/commonMain/kotlin/ir/amirab/util'
    platform = SRC / 'compositeBuilds/shared/platform/src/commonMain'
    common = sorted((core / 'commonMain').rglob('*.kt')) + sorted(platform.rglob('*.kt'))
    common.extend(shared / (name + '.kt') for name in (
        'FileExtensions', 'FilenameDecoder', 'FileNameValidator', 'GuardedEntry',
        'HttpUrlUtils', 'IfThen', 'lock', 'PathValidator', 'ValueHolder',
        'coroutines/debounce', 'osfileutil/FileUtils'))
    return common, sorted((core / 'desktopMain').rglob('*.kt')) + [HERE / 'Files.kt']


def prepare():
    for name, sha in DIGESTS.items():
        with (WORK / name).open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != sha:
                sys.exit('Check archive: ' + name)
    if subprocess.check_output(['git', '-C', SRC, 'rev-parse', 'HEAD'],
                               text=True).strip() != ABI:
        sys.exit('Unexpected ABDM revision')
    if subprocess.check_output(['git', '-C', SRC, 'status', '--porcelain']):
        sys.exit('ABDM source must be clean')
    OUT.mkdir(parents=True, exist_ok=True)
    # Use the verified desktop distribution as a dependency lock. Never put
    # its Java 25 desktop app, core or utils on the worker class path.
    with zipfile.ZipFile(WORK / AZIP) as archive:
        files = [n for n in archive.namelist()
                 if n.startswith('ABDownloadManager/app/') and n.endswith('.jar')]
        deps = []
        for prefix in DEPS:
            matches = [p for p in files if Path(p).name.startswith(prefix)]
            if len(matches) != 1:
                sys.exit('Unexpected dependency: ' + prefix)
            out = OUT / Path(matches[0]).name
            data = archive.read(matches[0])
            if not out.exists() or out.read_bytes() != data:
                out.write_bytes(data)
            deps.append(out)
    shutil.copyfile(SRC / 'LICENSE', OUT / 'LICENSE-ABDM')
    return deps


def compile_jar(name, sources, deps, common=None):
    plugin = KOTLIN / 'kotlinx-serialization-compiler-plugin.jar'
    args = ['-no-stdlib', '-no-reflect', '-Xjdk-release=11', '-classpath',
            os.pathsep.join(map(str, deps)), '-d', str(OUT / name)]
    if common:
        args += ['-Xmulti-platform', '-Xexpect-actual-classes', '-Xplugin=' + str(plugin),
                 '-Xcommon-sources=' + ','.join(map(str, common))]
    args.extend(map(str, sources))
    file = WORK / (name + '.args')
    file.write_text('\n'.join('"' + s.replace('\\', '/') + '"' for s in args),
                    encoding='utf8')
    subprocess.run(['java', '-Xmx768m', '-XX:ActiveProcessorCount=2', '-XX:-UsePerfData',
                    '-Duser.home=' + str(CACHE / 'home'), '-Djava.io.tmpdir=' + str(CACHE), '-cp',
                    str(KOTLIN / '*'), 'org.jetbrains.kotlin.cli.jvm.K2JVMCompiler',
                    '@' + str(file)], cwd=WORK, check=True)


def main():
    global OUT
    parser = argparse.ArgumentParser()
    parser.add_argument('--win7', action='store_true', help='Build next to the Liberica image')
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--worker-only', action='store_true')
    group.add_argument('--core-only', action='store_true')
    flags = parser.parse_args()
    if flags.win7:
        OUT = WORK / 'win7/abdm/lib'
    deps = prepare()
    if not flags.worker_only:
        common, platform = engine_sources()
        compile_jar('abdm-core.jar', common + platform, deps, common)
    if not flags.core_only:
        compile_jar('ce8-worker.jar', [HERE / 'Worker.kt'], deps + [OUT / 'abdm-core.jar'])
    print('Built', OUT)


if __name__ == '__main__':
    main()
