"""Build CE8's private Windows x64 image from a pinned BellSoft archive."""
import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import subprocess
import tempfile
from urllib.request import urlopen
import zipfile

HERE = Path(__file__).resolve().parent
WORK = Path(os.environ.get('CE8_DOWNLOADS', HERE.parents[2] / 'downloads')) / 'toolcache/ce8-abdm'
VERSION = '21.0.13.1+5'
ARCHIVE = 'bellsoft-jdk' + VERSION + '-windows-amd64.zip'
SIZE = 218925978
SHA256 = 'b4d68808004778046cf4b8ba45fe141261eca14498a6848fee8f25e85f55cb32'
MODULES = ('java.base,java.desktop,java.logging,java.management,java.naming,'
           'java.net.http,java.sql,jdk.crypto.ec,jdk.unsupported')
ROOT = WORK / 'win7'
IMAGE = ROOT / 'abdm/jre'


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def verify(path):
    check(path.is_file() and path.stat().st_size == SIZE, 'Wrong Liberica ZIP size')
    with path.open('rb') as f:
        check(hashlib.file_digest(f, 'sha256').hexdigest() == SHA256,
              'Wrong Liberica ZIP digest')


def archive(fetch):
    path = WORK / ARCHIVE
    if not path.exists() and fetch:
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            part = Path(tmp) / 'jdk.zip'
            url = 'https://github.com/bell-sw/Liberica/releases/download/' + VERSION + '/' + ARCHIVE
            with urlopen(url, timeout=90) as response, part.open('xb') as out:
                while chunk := response.read(1024 * 1024):
                    check(out.tell() + len(chunk) <= SIZE, 'Oversized archive')
                    out.write(chunk)
            verify(part)
            part.rename(path)
    verify(path)
    return path


def matches_runtime(stderr):
    # Only compare the three properties needed for the pinned runtime. Never
    # include the full settings dump (including user paths) in an error.
    props = {}
    for line in stderr.decode('utf8', errors='replace').splitlines():
        key, separator, value = line.partition(' = ')
        if separator and key.strip() in ('java.vendor', 'java.runtime.version', 'os.arch'):
            props[key.strip()] = value.strip()
    return (props.get('java.vendor') == 'BellSoft' and
            props.get('java.runtime.version', '').split('-')[0] == VERSION and
            props.get('os.arch') == 'amd64')


def check_image(image):
    info = (image / 'release').read_text(encoding='utf8')
    # jlink's release file does not preserve all vendor metadata.
    # Verify the linked VM itself, keeping system properties out of logs.
    modules = next(line for line in info.splitlines() if line.startswith('MODULES='))
    check(set(MODULES.split(',')) <= set(modules.split('"')[1].split()), 'Missing modules')
    for name in ('lib/modules', 'bin/java.exe', 'bin/server/jvm.dll', 'legal/java.base/LICENSE'):
        check((image / name).is_file(), 'Incomplete image: ' + name)
    probe = subprocess.run([image / 'bin/java.exe', '-XX:-UsePerfData',
                            '-XshowSettings:properties', '-version'],
                           cwd=ROOT, check=True, timeout=60, capture_output=True)
    check(matches_runtime(probe.stderr), 'Unexpected Java runtime')
    print('Verified BellSoft x64', VERSION, flush=True)


def build(fetch):
    ROOT.mkdir(exist_ok=True)
    if IMAGE.exists():
        check_image(IMAGE)
        return
    path = archive(fetch)
    with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
        work = Path(tmp)
        with zipfile.ZipFile(path) as z:
            for name in z.namelist():
                rel = PurePosixPath(name)
                check(not rel.is_absolute() and '..' not in rel.parts and
                      ':' not in name and '\\' not in name, 'Invalid ZIP path')
            z.extractall(work)
        jlink, = work.glob('*/bin/jlink.exe')
        jdk = jlink.parents[1]
        image = work / 'image'
        subprocess.run([jlink, '-J-Xmx512m', '-J-XX:ActiveProcessorCount=2',
                        '-J-XX:-UsePerfData', '-J-Duser.home=' + str(work),
                        '-J-Djava.io.tmpdir=' + str(work), '--module-path', jdk / 'jmods',
                        '--add-modules', MODULES, '--no-header-files', '--no-man-pages',
                        '--strip-debug', '--compress=zip-6', '--output', image],
                       check=True, cwd=work)
        check_image(image)
        IMAGE.parent.mkdir(exist_ok=True)
        image.rename(IMAGE)
    print('Liberica image checked and staged', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--fetch', action='store_true', help='Fetch the pinned JDK if absent')
    build(parser.parse_args().fetch)
