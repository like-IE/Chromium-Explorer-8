"""Offline checks for the checkout guards and CE8 staging boundary."""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'supermium'))
import build


class BuildTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / 'src'
        (self.src / '.git').mkdir(parents=True)
        self.out = self.src / 'out' / 'CE8'
        override = patch.multiple(build, CHECKOUT=self.root, SRC=self.src, OUT=self.out)
        override.start()
        self.addCleanup(override.stop)

    def test_fresh_checkout_receives_tools_during_sync(self):
        events = []
        with patch.object(sys, 'argv', ['build.py', 'sync']), \
                patch.object(build, 'configure'), patch.object(build, 'verify_tree'), \
                patch.object(build, 'sync_dependencies', side_effect=lambda j: events.append('sync')), \
                patch.object(build, 'check_tools', side_effect=lambda: events.append('tools')), \
                patch.object(build, 'check_dependencies', side_effect=lambda: events.append('deps')):
            build.main()
        self.assertEqual(events, ['sync', 'tools', 'deps'])

    @patch.object(build, 'configure')
    @patch.object(build, 'verify_tree')
    @patch.object(build, 'check_tools')
    @patch.object(build, 'check_dependencies')
    @patch.object(build, 'stage')
    @patch.object(build, 'stage_abdm')
    @patch.object(build, 'stage_notices')
    def test_job_limits(self, *_):
        self.out.mkdir(parents=True)
        for name in ('cexplore.exe', 'ce8_engine.dll', 'content_shell.pak', 'icudtl.dat',
                     'cexplore.runtime_deps'):
            (self.out / name).touch()
        with patch.dict(os.environ, {}), patch.object(os, 'cpu_count', return_value=4), \
                patch.object(build, 'run') as run, patch.object(build, 'sync_dependencies') as sync:
            os.environ.pop('CE8_NINJA_JOBS', None)
            for flags, expected in [([], 4), (['-j', '1'], 1)]:
                with patch.object(sys, 'argv', ['build.py', 'build', *flags]):
                    build.main()
                run.assert_called_with([build.NINJA, '-C', 'out/CE8', '-j', expected, 'ce8:cexplore'])

            # An already queued PowerShell process passes -j 2 to every step.
            os.environ['CE8_NINJA_JOBS'] = '4'
            with patch.object(sys, 'argv', ['build.py', 'sync', '-j', '2']):
                build.main()
            sync.assert_called_once_with(2)
            with patch.object(sys, 'argv', ['build.py', 'build', '-j', '2']):
                run.reset_mock()
                build.main()
                run.assert_called_with([build.NINJA, '-C', 'out/CE8', '-j', 4, 'ce8:cexplore'])
                run.reset_mock()
                for bad in ('0', '-1', 'invalid'):
                    os.environ['CE8_NINJA_JOBS'] = bad
                    with self.assertRaisesRegex(SystemExit, 'CE8_NINJA_JOBS'):
                        build.main()
                run.assert_not_called()

    def test_notices_for_custom_root_and_shipped_libraries(self):
        self.out.mkdir(parents=True)
        (self.out / 'build.ninja').touch()
        parser = Mock(NO='no', ADDITIONAL_PATHS=['v8', 'chrome/test'])
        blink = os.path.normpath('third_party/blink')
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = {blink}
        parser.LicenseError = ValueError
        def metadata(folder, *_args, **_kwargs):
            return ([{'Name': folder, 'Shipped': 'yes', 'License File': ['LICENSE']},
                     {'Name': 'test', 'Shipped': 'no', 'License File': []}], [])
        parser.ParseDir.side_effect = metadata
        parser.GenerateNoticeFilePlainText.return_value = 'notices'
        graph = str(self.src / blink / 'BUILD.gn')
        with patch.dict(sys.modules, licenses=parser), \
                patch.object(build, 'run', return_value='warning\n' + graph) as run:
            build.stage_notices()
            self.assertIn('--root-target=//ce8:cexplore', run.call_args.args[0])
            parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_once_with(str(self.src), [graph])
            rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
            self.assertEqual([row['Name'] for row in rows], [blink, 'v8'])
            self.assertEqual((self.out / build.NOTICES).read_text(), 'notices')

    def test_incomplete_third_party_metadata_blocks_notices(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=[])
        parser.LicenseError = ValueError
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = set()
        with self.assertRaisesRegex(SystemExit, 'Blink'):
            build.chromium_notices(parser, [])
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = {os.path.normpath('third_party/blink')}
        parser.ParseDir.return_value = ([], ['Missing file'])
        with self.assertRaisesRegex(SystemExit, 'Incomplete license'):
            build.chromium_notices(parser, [])
        parser.ParseDir.side_effect = ValueError
        with self.assertRaisesRegex(SystemExit, 'Missing license'):
            build.chromium_notices(parser, [])
        parser.GenerateNoticeFilePlainText.assert_not_called()

    def test_locked_checkout_blocks_all_writes(self):
        lock = self.src / '.git/index.lock'
        lock.touch()
        with patch.object(build, 'run') as run:
            for step in (build.stage, build.check_dependencies, lambda: build.sync_dependencies(2)):
                with self.assertRaisesRegex(SystemExit, 'existing checkout'):
                    step()
            run.assert_not_called()
        self.assertTrue(lock.is_file())
        self.assertFalse((self.root / '.gclient').exists())
        self.assertFalse((self.src / 'ce8').exists())

    def test_download_runtime_staging(self):
        with patch.object(build, 'CACHE', self.root):
            work = self.root / 'ce8-abdm/win7/abdm'
            with self.assertRaisesRegex(SystemExit, 'Missing ABDM'):
                build.stage_abdm()
            notices = (build.HERE.parent / 'abdm/THIRD-PARTY.txt').read_text(encoding='utf8')
            jars = []
            for line in notices.splitlines():
                if line.startswith(('Apache-2.0 ', 'MIT ')):
                    _, artifact, version = line.split(':')
                    jars.append(f'lib/{artifact}-{version}-' + 'a' * 32 + '.jar')
            for name in ('lib/ce8-worker.jar', 'lib/abdm-core.jar', 'lib/LICENSE-ABDM',
                         'jre/bin/java.exe', 'jre/lib/modules', 'jre/release',
                         'jre/legal/java.base/LICENSE', *jars):
                path = work / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'test')
            build.stage_abdm()
            for name in ('lib/ce8-worker.jar', 'lib/abdm-core.jar', 'lib/LICENSE-ABDM', 'jre/bin/java.exe'):
                self.assertEqual((self.out / 'abdm' / name).read_bytes(), b'test')
            self.assertTrue((self.out / 'abdm/FILES.sha256').is_file())
            (self.out / 'abdm/lib/old.jar').touch()
            with self.assertRaisesRegex(SystemExit, 'Stale ABDM'):
                build.stage_abdm()

    def test_sparse_or_incomplete(self):
        with patch.object(build, 'run', return_value='true'):
            with self.assertRaisesRegex(SystemExit, 'sparse-checkout'):
                build.stage()
        with patch.object(build, 'run', return_value='false'):
            with self.assertRaisesRegex(SystemExit, 'base/BUILD.gn'):
                build.stage()

    def test_client_is_unmanaged(self):
        build.client_config()
        config = self.root / '.gclient'
        original = config.read_text(encoding='utf8')
        for broken in (original.replace('"managed": False', '"managed": True'),
                       original.replace('win32ss/', 'another/'),
                       original + '\nhooks = []\n'):
            config.write_text(broken, encoding='utf8')
            with self.assertRaises(SystemExit):
                build.client_config()
            self.assertEqual(config.read_text(encoding='utf8'), broken)

    def test_dawn_must_match_deps(self):
        pins = {'v8': 'a' * 40, 'third_party/angle': 'b' * 40,
                'third_party/skia': 'c' * 40, 'third_party/dawn': 'd' * 40}
        deps = self.src / 'DEPS'
        with deps.open('w', encoding='ascii') as out:
            for path, pin in pins.items():
                (self.src / path / '.git').mkdir(parents=True)
                (self.src / path / 'BUILD.gn').touch()
                out.write(f"  '{Path(path).name}_revision': '{pin}',\n")
        with patch.object(build, 'run', side_effect=list(pins.values())):
            self.assertEqual(build.check_revisions()['third_party/dawn'], 'd' * 40)
        wrong = dict(pins)
        wrong['third_party/dawn'] = 'e' * 40
        with patch.object(build, 'run', side_effect=list(wrong.values())):
            with self.assertRaisesRegex(SystemExit, 'third_party/dawn'):
                build.check_revisions()
        deps.write_text(deps.read_text().replace('dawn_revision', 'other'), encoding='ascii')
        with patch.object(build, 'run', side_effect=list(pins.values())):
            with self.assertRaisesRegex(SystemExit, 'dawn_revision'):
                build.check_revisions()

    def test_shallow_version_outputs(self):
        pins = {'.': build.REVISION, 'third_party/skia': 'c' * 40, 'third_party/dawn': 'd' * 40}
        outputs = {
            'build/util/LASTCHANGE': f'LASTCHANGE={build.REVISION}\nLASTCHANGE_YEAR=2024\n',
            'build/util/LASTCHANGE.committime': '1704067200',
            'gpu/config/gpu_lists_version.h': f'#define GPU_LISTS_VERSION "{build.REVISION}"',
            'skia/ext/skia_commit_hash.h': '#define SKIA_COMMIT_HASH "' + 'c' * 40 + '"',
            'gpu/webgpu/dawn_commit_hash.h': '#define DAWN_COMMIT_HASH "' + 'd' * 40 + '"',
            'gpu/webgpu/DAWN_VERSION': 'd' * 40,
        }
        for name, content in outputs.items():
            file = self.src / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(content, encoding='ascii')
        with patch.object(build, 'run', return_value='1704067200') as run:
            build.update_versions(pins)
            calls = [call.args[0] for call in run.call_args_list
                     if call.args[0][0] == sys.executable]
            self.assertEqual([args[args.index('-s') + 1] for args in calls], list(pins))
            for args in calls:
                self.assertIn('--filter=.*', args)
                self.assertIn('--revision-id-only', args)
            self.assertIn('build/util/LASTCHANGE', calls[0])
            self.assertIn('gpu/webgpu/DAWN_VERSION', calls[2])

            for name, content in outputs.items():
                with self.subTest(name=name):
                    file = self.src / name
                    bad = content.replace(build.REVISION, '0' * 40).replace('c' * 40, '0' * 40)
                    bad = bad.replace('d' * 40, '0' * 40).replace('1704067200', '0')
                    file.write_text(bad, encoding='ascii')
                    with self.assertRaisesRegex(SystemExit, 'Stale'):
                        build.check_versions(pins)
                    file.write_text(content, encoding='ascii')
            (self.src / 'gpu/webgpu/DAWN_VERSION').write_text('', encoding='ascii')
            with self.assertRaisesRegex(SystemExit, 'DAWN_VERSION'):
                build.update_versions(pins)

    @patch.object(build, 'require_checkout')
    def test_generated_directory_only(self, _):
        folder = self.src / 'ce8'
        folder.mkdir()
        with self.assertRaisesRegex(SystemExit, 'Refusing to overwrite'):
            build.stage()
        self.assertFalse(self.out.exists())

    @patch.object(build, 'require_checkout')
    def test_staging_preserves_args_and_excludes_cef(self, _):
        self.out.mkdir(parents=True)
        args = self.out / 'args.gn'
        args.write_text('symbol_level = 1\n', encoding='ascii')
        build.stage()
        generated = self.src / 'ce8'
        for name in ('BUILD.gn', 'engine.cc', 'page.cc', 'permissions.h', 'download_delegate.cc',
                     'download_dialog.cc', 'abdm_process.cc', 'download_session.cc',
                     'sandbox.cc', 'sandbox_startup.h', 'src/engine.h', 'src/main.cpp'):
            self.assertTrue((generated / name).is_file(), name)
        self.assertFalse((generated / 'src/cef_engine.cpp').exists())
        self.assertTrue((self.out / 'icons/ce.png').is_file())
        self.assertEqual(args.read_text(encoding='ascii'), 'symbol_level = 1\n')


if __name__ == '__main__':
    os.environ['TEMP'] = os.environ['TMP'] = str(build.CACHE)
    unittest.main()
