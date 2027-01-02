"""Offline checks for object-only Actions transfers and GN graph selection."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile

TESTS = Path(__file__).resolve().parent
with patch.object(sys, 'path', [str(TESTS.parent)] +
                  [p for p in sys.path if Path(p).resolve() != TESTS]):
    import ci
    from supermium import shards


def command(name, flags=b''):
    return shards.COMPILE + b'file.cc /Fo' + name.encode('ascii') + b' /nologo ' + flags + b'\r\n'


NAMES = [f'obj/core/part{i}.obj' for i in range(36)]
LINES = list(map(command, NAMES))
DATA = b'\x64\x86' + b'\0' * 40


class ShardTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.src = self.root / 'src'
        self.out = self.src / 'out/CE8'
        (self.out / 'obj/core').mkdir(parents=True)
        self.archive = self.root / 'objects.zip'
        self.part = {NAMES[0]: 'command'}
        self.obj = self.out / NAMES[0]
        self.obj.write_bytes(DATA)
        self.dest = self.root / 'restore'
        env = patch.dict(os.environ, GITHUB_SHA='a' * 40, GITHUB_RUN_ID='12',
                         GITHUB_RUN_ATTEMPT='1', ImageVersion='test')
        env.start()
        self.addCleanup(env.stop)

    def test_disjoint_complete_order_independent_and_no_pch(self):
        parts = shards.partition(LINES + [
            command('obj/header.obj', b'/Ycbuild/precompile.h'),
            command('other/obj/x.obj'), b'link.exe /Foobj/a.obj',
            b'python run.py ' + command('obj/wrapped.obj')])
        self.assertEqual(len(parts), 6)
        self.assertEqual(parts, shards.partition(reversed(LINES)))
        self.assertCountEqual([name for part in parts for name in part], NAMES)

    def test_unknown_empty_and_ambiguous_plans_are_rejected(self):
        for lines in (LINES + [LINES[0]], LINES + [command('obj/../x.obj')],
                      LINES + [command('obj/CORE/part0.obj')]):
            with self.assertRaises(SystemExit):
                shards.partition(lines)
        with patch.object(subprocess, 'Popen') as execute:
            for rc, lines in ((0, []), (0, LINES[:1]), (1, LINES)):
                execute.return_value.__enter__.return_value = Mock(stdout=lines, returncode=rc)
                with self.assertRaises(SystemExit):
                    shards.plan(None, self.out)
        with patch.dict(os.environ, CE8_SHARD='6'), self.assertRaises(SystemExit):
            shards.compile_part(None, self.out, 2, self.root)

    def test_identity_binds_run_attempt_image_args_compiler_and_commands(self):
        clang = self.src / shards.CLANG
        clang.parent.mkdir(parents=True)
        clang.write_bytes(b'compiler')
        args = self.out / 'args.gn'
        args.write_bytes(b'target_cpu="x64"\n')
        parts = shards.partition(LINES)
        key = shards.identity(self.out, parts)
        self.assertEqual(key, shards.identity(self.out, shards.partition(reversed(LINES))))
        for field in ('GITHUB_SHA', 'GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT', 'ImageVersion'):
            with patch.dict(os.environ, {field: 'changed'}):
                self.assertNotEqual(key, shards.identity(self.out, parts))
        for file in (clang, args):
            old = file.read_bytes()
            file.write_bytes(b'changed')
            self.assertNotEqual(key, shards.identity(self.out, parts))
            file.write_bytes(old)
        changed = shards.partition([command(NAMES[0], b'/O2'), *LINES[1:]])
        self.assertNotEqual(key, shards.identity(self.out, changed))

    def test_only_selected_objects_round_trip_and_no_overwrite(self):
        (self.out / 'ce8_engine.dll').write_bytes(b'not an object')
        (self.out / 'obj/core/stale.obj').write_bytes(DATA)
        shards.write_objects(self.out, self.archive, self.part, 'key')
        with zipfile.ZipFile(self.archive) as archive:
            self.assertCountEqual(archive.namelist(), [NAMES[0], 'manifest.json'])
        shards.restore_objects(self.dest, self.archive, self.part, 'key')
        self.assertEqual((self.dest / NAMES[0]).read_bytes(), DATA)
        with self.assertRaises(FileExistsError):
            shards.restore_objects(self.dest, self.archive, self.part, 'key')

    def test_missing_empty_and_executable_are_rejected(self):
        self.obj.unlink()
        for i, contents in enumerate((None, b'', b'MZ' + DATA)):
            if contents is not None:
                self.obj.write_bytes(contents)
            with self.assertRaises(SystemExit):
                shards.write_objects(self.out, self.root / f'{i}.zip', self.part, 'key')

    def test_corrupt_stale_and_extra_members_rejected(self):
        shards.write_objects(self.out, self.archive, self.part, 'key')
        with self.assertRaisesRegex(SystemExit, 'Mismatched'):
            shards.restore_objects(self.dest, self.archive, self.part, 'stale')
        with zipfile.ZipFile(self.archive) as archive:
            manifest = archive.read('manifest.json')
        with zipfile.ZipFile(self.archive, 'w') as archive:
            archive.writestr('manifest.json', manifest)
            archive.writestr(NAMES[0], DATA + b'corrupt')
        with self.assertRaisesRegex(SystemExit, 'Invalid shard object'):
            shards.restore_objects(self.dest, self.archive, self.part, 'key')
        with zipfile.ZipFile(self.archive, 'a') as archive:
            archive.writestr('../outside.obj', DATA)
        with self.assertRaisesRegex(SystemExit, 'unexpected object'):
            shards.restore_objects(self.dest, self.archive, self.part, 'key')
        self.assertFalse((self.dest / NAMES[0]).exists())
        self.assertFalse((self.root / 'outside.obj').exists())

    def test_all_six_parts_required_before_import(self):
        (self.root / 'parts/ce8-objects-1-0').mkdir(parents=True)
        with patch.object(shards, 'plan', return_value=shards.partition(LINES)), \
                self.assertRaisesRegex(SystemExit, 'Incomplete CE8 shard set'):
            shards.assemble(None, self.out, self.root)

    def test_overlay_keeps_other_rules_and_original_files(self):
        original = (b'build obj/core/part0.obj: cxx ../../file.cc | deps\r\n'
                    b'  source_file_part = file.cc\r\n  source_name_part = file\r\n'
                    b'build obj/core/pch.obj: cxx precompile.cc\r\n  flags = /Yc\r\n'
                    b'build core.lib: alink obj/core/part0.obj obj/core/pch.obj\r\n')
        child = self.out / 'obj/core/core.ninja'
        child.write_bytes(original)
        (self.out / 'toolchain.ninja').write_bytes(b'subninja obj/core/core.ninja\r\n')
        (self.out / 'build.ninja').write_bytes(b'subninja toolchain.ninja\r\nsubninja host.ninja\r\n')
        overlay = Path('overlay')
        shards.link_graph(self.out, overlay, self.part)
        self.assertEqual(child.read_bytes(), original)
        self.assertEqual((self.out / overlay / 'obj/core/core.ninja').read_bytes(),
                         original[original.index(b'build obj/core/pch'):])
        self.assertEqual((self.out / overlay / shards.LINK_GRAPH).read_bytes(),
                         b'subninja overlay/toolchain.ninja\r\nsubninja host.ninja\r\n')
        with self.assertRaisesRegex(SystemExit, 'Unmatched'):
            shards.link_graph(self.out, Path('other'), ['obj/absent.obj'])

    def test_only_split_uses_imported_objects(self):
        for mode in ('auto', 'components', 'dedicated', 'split'):
            with patch.dict(os.environ, CE8_TARGET=mode), patch.object(ci, 'build_step') as step, \
                    patch.object(os, 'cpu_count', return_value=4):
                ci.compile_engine()
                flags = ['--from-shards'] if mode == 'split' else []
                step.assert_called_once_with('compile', '-j', '4', *flags)
        self.assertNotIn('shard', ci.ENGINE_STEPS)


@unittest.skipUnless(ci.engine.NINJA.is_file() and (ci.engine.SRC / shards.CLANG).is_file(),
                     'Requires the pinned Windows checkout')
class NinjaSmokeTest(unittest.TestCase):
    def test_six_clean_compiles_and_separate_link(self):
        # Use a tiny stand-alone graph with the pinned tools. No CE8 output,
        # SDK, network, installation or execution of the resulting DLL.
        with tempfile.TemporaryDirectory() as work, \
                patch.dict(os.environ, GITHUB_SHA='a' * 40, GITHUB_RUN_ID='12',
                           GITHUB_RUN_ATTEMPT='1', ImageVersion='fixture'):
            root = Path(work).resolve()
            src = root / 'src'
            ninja = ci.engine.NINJA
            clang = src / shards.CLANG
            clang.parent.mkdir(parents=True)
            shutil.copyfile(ci.engine.SRC / shards.CLANG, clang)
            linker = (ci.engine.SRC / shards.CLANG).with_name('lld-link.exe')
            rules = ('rule cc\n  command = ' + shards.COMPILE.decode() +
                     '$in /nologo /Fo$out\nrule link\n'
                     f'  command = "{linker}" /dll /noentry /nodefaultlib /out:$out $in\n'
                     'subninja obj/parts.ninja\n')
            edges = []
            for i, name in enumerate(NAMES):
                (src / f'{i}.c').write_text(
                    f'__declspec(dllexport) int fn{i}(void) {{ return {i}; }}\n', encoding='ascii')
                edges.append(f'build {name}: cc ../../{i}.c\n')
            edges.append('build tiny.dll: link ' + ' '.join(NAMES) + '\n')
            for i in range(shards.COUNT + 1):
                out = src / 'out' / str(i)
                (out / 'obj').mkdir(parents=True)
                (out / 'args.gn').touch()
                (out / 'build.ninja').write_bytes(
                    b'subninja toolchain.ninja\nbuild ce8$:cexplore: phony tiny.dll\n')
                (out / 'toolchain.ninja').write_text(rules, encoding='ascii')
                (out / 'obj/parts.ninja').write_text(''.join(edges), encoding='ascii')
                if i < shards.COUNT:
                    os.environ['CE8_SHARD'] = str(i)
                    transfer = root / 'parts' / f'ce8-objects-1-{i}'
                    transfer.mkdir(parents=True)
                    shards.compile_part(ninja, out, 2, transfer)
                    self.assertFalse((out / 'tiny.dll').exists())
            graph = shards.assemble(ninja, out, root)
            command_line = [ninja, '-f', graph]
            remaining = subprocess.check_output([*command_line, '-t', 'commands', shards.TARGET],
                                                cwd=out)
            self.assertEqual(len(remaining.splitlines()), 1)
            self.assertIn(b'lld-link.exe', remaining)
            subprocess.run([*command_line, shards.TARGET], cwd=out, check=True)
            self.assertTrue((out / 'tiny.dll').stat().st_size)


if __name__ == '__main__':
    unittest.main()
