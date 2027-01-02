"""One-run Windows object shards for CE8. Only GN's normal C/C++ edges move."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import zipfile


COUNT = 6
TARGET = 'ce8:cexplore'
LINK_GRAPH = 'ce8-link.ninja'
CLANG = 'third_party/llvm-build/Release+Asserts/bin/clang-cl.exe'
COMPILE = ('../../' + CLANG).replace('/', '\\').encode('ascii') + b' /c '
OUTPUT = re.compile(rb' /Fo(obj/[-+.\w/]+\.obj)(?=\s|$)')
EDGE = re.compile(rb'^build (obj/[-+.\w/]+\.obj): (?:cc|cxx) .*?\n(?:  [^\n]*\n)*', re.M)


def require(condition, reason):
    if not condition:
        raise SystemExit(reason)


def shard_index(name):
    return int.from_bytes(hashlib.sha256(name.encode('ascii')).digest()[:4], 'big') % COUNT


def partition(lines):
    """Use the actual target closure, not every test/host tool GN generated."""
    parts = [{} for _ in range(COUNT)]
    seen = set()
    for line in lines:
        if not line.startswith(COMPILE) or b' /Yc' in line:
            continue  # PCH creators have side outputs local to their own machine.
        match = OUTPUT.search(line)
        if not match:
            continue  # Other toolchains and unusual paths stay in the link job.
        name = match[1].decode('ascii')
        require(not any(not p or p.endswith('.') for p in name.split('/')) and
                name.lower() not in seen, 'Invalid or duplicate object in GN graph')
        seen.add(name.lower())
        # Spread the large Blink and V8 targets across workers, independent of
        # the order in which GN enumerated their input files.
        index = shard_index(name)
        parts[index][name] = hashlib.sha256(line.rstrip(b'\r\n')).hexdigest()
    return parts


def plan(ninja, out):
    with subprocess.Popen([ninja, '-t', 'commands', TARGET], cwd=out,
                          stdout=subprocess.PIPE) as child:
        parts = partition(child.stdout)
    require(child.returncode == 0,
            f'Cannot read CE8 Ninja commands (0x{child.returncode & 0xffffffff:08x})')
    require(all(parts), 'Incomplete CE8 compile plan')
    print('CE8 object counts:', *(len(part) for part in parts), flush=True)
    return parts


def worker_graph(file, part):
    # Avoid the Windows command-line length limit. Let Ninja schedule the
    # original edges with all their transitive prerequisites, including PCHs.
    with file.open('x', encoding='ascii', newline='\n') as stream:
        stream.write('include build.ninja\nbuild ce8-objects: phony')
        for name in sorted(part):
            stream.write(' $\n  ' + name)
        stream.write('\n')


def link_graph(out, directory, names):
    """Make verified objects external inputs in a separate, disposable graph.

    GN's original files remain intact for gn desc, notices and diagnostics.
    Keep every unmatched edge, including other toolchains and the real links.
    """
    pending = {name.encode('ascii') for name in names}

    def omit(match):
        if match[1] not in pending:
            return match[0]
        pending.remove(match[1])
        return b''

    def rewrite(relative):
        original = (out / relative).read_bytes()
        data = EDGE.sub(omit, original)
        if relative == 'toolchain.ninja':
            def redirect(match):
                child = match[1].decode('ascii')
                if rewrite(child):
                    return b'subninja ' + (directory / child).as_posix().encode('ascii')
                return match[0]
            data = re.sub(rb'^subninja (obj/[-+.\w/]+\.ninja)(?=\r?$)', redirect, data, flags=re.M)
        if data == original:
            return False
        dest = directory / relative
        (out / dest).parent.mkdir(exist_ok=True, parents=True)
        (out / dest).write_bytes(data)
        return True

    require(rewrite('toolchain.ninja') and not pending, 'Unmatched CE8 object edges')
    graph = (out / 'build.ninja').read_bytes()
    graph, count = re.subn(rb'^subninja toolchain\.ninja(?=\r?$)',
                           b'subninja ' + (directory / 'toolchain.ninja').as_posix().encode('ascii'),
                           graph, flags=re.M)
    require(count == 1, 'Unexpected GN root toolchain')
    (out / directory / LINK_GRAPH).write_bytes(graph)


def identity(out, parts):
    """Bind every artifact to the same run attempt, toolchain and compiler flags."""
    context = {key: os.environ[key] for key in
               ('GITHUB_SHA', 'GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT', 'ImageVersion')}
    with (out.parents[1] / CLANG).open('rb') as stream:
        compiler = hashlib.file_digest(stream, 'sha256').hexdigest()
    args = (out / 'args.gn').read_text(encoding='utf8')
    data = [context, compiler, args, parts]
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


def local(out, name):
    path = out / name
    require(path.resolve() == path, 'Unexpected link in CE8 object directory')
    return path


def check_object(data):
    # AMD64 COFF, including clang-cl's bigobj variant. No PE images.
    require(len(data) >= 20 and (data.startswith(b'\x64\x86') or
            data.startswith(b'\x00\x00\xff\xff\x02\x00\x64\x86')),
            'Expected a Windows x64 object')


def write_objects(out, archive, part, key):
    # The upload action receives only this file, never a directory glob.
    digests = {}
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, compresslevel=1) as bundle:
        for name in sorted(part):
            path = local(out, name)
            require(path.is_file() and path.stat().st_size and path.stat().st_nlink == 1,
                    'Missing, empty or linked object: ' + name)
            data = path.read_bytes()
            check_object(data)
            digests[name] = hashlib.sha256(data).hexdigest()
            bundle.writestr(name, data)
            if len(digests) % 100 == 1 and os.environ.get('CE8_PROGRESS') == '1':
                print(f'CE8-COUNT [{len(digests)}/{len(part)}] objects archived', flush=True)
        bundle.writestr('manifest.json', json.dumps({'key': key, 'files': digests}))
    if os.environ.get('CE8_PROGRESS') == '1':
        print(f'CE8-COUNT [{len(part)}/{len(part)}] objects archived', flush=True)


def restore_objects(out, archive, part, key, offset=0, total=None):
    # Derive destinations exclusively from the link job's own GN graph.
    with zipfile.ZipFile(archive) as bundle:
        require(len(bundle.infolist()) == len(part) + 1 and
                set(bundle.namelist()) == set(part) | {'manifest.json'},
                'Missing, duplicate or unexpected object in shard')
        manifest = json.loads(bundle.read('manifest.json'))
        require(manifest['key'] == key and manifest['files'].keys() == part.keys(),
                'Mismatched CE8 run, compiler or command list')
        for done, name in enumerate(sorted(part), offset + 1):
            path = local(out, name)
            path.parent.mkdir(parents=True, exist_ok=True)
            data = bundle.read(name)
            check_object(data)
            require(hashlib.sha256(data).hexdigest() == manifest['files'][name],
                    'Invalid shard object: ' + name)
            with path.open('xb') as dest:
                dest.write(data)
            if total and (done % 100 == 1 or done == total) and os.environ.get('CE8_PROGRESS') == '1':
                print(f'CE8-COUNT [{done}/{total}] objects verified and imported', flush=True)


def compile_part(ninja, out, jobs, downloads):
    index = int(os.environ['CE8_SHARD'])
    require(0 <= index < COUNT, 'Unknown CE8 shard')
    parts = plan(ninja, out)
    part = parts[index]
    key = identity(out, parts)
    graph = 'ce8-objects.ninja'
    worker_graph(out / graph, part)
    subprocess.run([ninja, '-f', graph, '-j', str(jobs), 'ce8-objects'], cwd=out, check=True)
    write_objects(out, downloads / 'objects.zip', part, key)
    print(f'Built {len(part)} objects in shard {index}', flush=True)


def assemble(ninja, out, downloads):
    parts = plan(ninja, out)
    root = downloads / 'parts'
    prefix = 'ce8-objects-' + os.environ['GITHUB_RUN_ATTEMPT'] + '-'
    expected = {prefix + str(i) for i in range(COUNT)}
    require({path.name for path in root.iterdir()} == expected, 'Incomplete CE8 shard set')
    key = identity(out, parts)
    total = sum(map(len, parts))
    offset = 0
    for i, part in enumerate(parts):
        archive = root / (prefix + str(i)) / 'objects.zip'
        restore_objects(out, archive, part, key, offset, total)
        offset += len(part)
        print(f'Checked {len(part)} objects from shard {i}', flush=True)
    directory = Path('ce8-assembly')
    link_graph(out, directory, set().union(*parts))
    return (directory / LINK_GRAPH).as_posix()
