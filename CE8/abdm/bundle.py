"""Shared checks for the downloader class path. No JVM or network required."""
import hashlib
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
NOTICES = ('THIRD-PARTY.txt', 'LICENSE-m3u8-parser')


def check_libraries(files):
    """Check the independent project declarations, not the output's own inventory."""
    declarations = (HERE / NOTICES[0]).read_bytes()
    if files[NOTICES[0]].read_bytes() != declarations:
        raise ValueError('Unexpected ABDM third-party declarations')
    if hashlib.sha256(files[NOTICES[1]].read_bytes()).hexdigest() != (
            '84521c389e511c7ab43fe20abbc96105980af5e4044f9c3d453f1b7f57ccce88'):
        raise ValueError('Unexpected m3u8-parser license')
    coords = re.findall(r'^(?:Apache-2.0|MIT) [^:]+:([^:]+):([^\s]+)\s*$',
                        declarations.decode('utf8'), re.M)
    if len(coords) != 14 or len(set(coords)) != 14:
        raise ValueError('Check ABDM third-party declarations')
    allowed = {'lib/LICENSE-ABDM', 'lib/ce8-worker.jar', 'lib/abdm-core.jar'}
    for artifact, version in coords:
        prefix = 'lib/' + artifact + '-' + version + '-'
        matches = [n for n in files if n.startswith(prefix) and
                   re.fullmatch(r'[0-9a-f]{28,32}\.jar', n[len(prefix):])]
        if len(matches) != 1:
            raise ValueError('Check ABDM dependency: ' + artifact)
        allowed.update(matches)
    if {n for n in files if n.startswith('lib/')} != allowed:
        raise ValueError('Stale ABDM dependency')
    if not all(files[name].is_file() and files[name].stat().st_size for name in allowed):
        raise ValueError('Missing or empty ABDM library')
