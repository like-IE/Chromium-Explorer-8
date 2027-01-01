"""Native wizard and package tests. Fixtures never launch a browser."""
import hashlib
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'setup'))
import package

BUILD = ROOT / 'build/setup'
TEST = BUILD / 'setup_test.exe'
PREVIEW = BUILD / 'CE8SetupPreview.exe'


class SetupTests(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(dir=BUILD)
        self.addCleanup(work.cleanup)
        self.dir = Path(work.name)
        self.output = self.dir / '安装测试 CE8'
        self.src = self.dir / 'fixture'
        self.src.write_bytes(bytes(range(256)) * 2500)
        self.package = self.dir / 'test.package'
        self.files = {n: self.src for n in ('cexplore.exe', 'ce8_engine.dll', 'abdm/lib/test.jar')}
        package.pack(PREVIEW, self.files, self.package)

    def check_result(self, mode, expected):
        res = subprocess.run([TEST, mode, self.package, self.output], timeout=35,
                             creationflags=subprocess.CREATE_NO_WINDOW)
        self.assertEqual(res.returncode, expected)
        self.assertFalse(list(self.dir.glob('*.install-*')))

    def test_preview_all_pages(self):
        subprocess.run([TEST, BUILD], timeout=25, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
        for idx in range(5):
            self.assertGreater((BUILD / f'{idx}.png').stat().st_size, 4096)

    def test_native_install_and_reject_existing(self):
        self.check_result('wizard', 0)
        self.check_result('verify', 3)
        for file in self.files:
            self.assertEqual((self.output / file).read_bytes(), self.src.read_bytes())

    def test_cancel(self):
        self.check_result('cancel', 1)
        self.assertFalse(self.output.exists())

    def test_corruption_even_without_readback(self):
        data = bytearray(self.package.read_bytes())
        data[-40] ^= 1
        self.package.write_bytes(data)
        self.check_result('fast', 5)
        self.assertFalse(self.output.exists())

    def test_reject_relative_escape(self):
        data = self.package.read_bytes()
        self.package.write_bytes(data.replace(b'abdm/lib/test.jar', b'../../../test.jar'))
        self.check_result('verify', 2)
        self.assertFalse(self.output.exists())
        for name in ('../a', 'x:/test', 'a//b', 'CON.exe', 'a/b.', 'a\\b', '.git/config'):
            with self.assertRaises(ValueError):
                package.validate(name)

    def test_truncated_payload(self):
        self.package.write_bytes(self.package.read_bytes()[:-8])
        self.check_result('verify', 2)
        self.assertFalse(self.output.exists())

    def test_production_rejects_cef_and_test_footer(self):
        with self.assertRaisesRegex(ValueError, 'Engine'):
            package.pack(PREVIEW, {**self.files, 'libcef.dll': self.src}, self.output)
        self.assertFalse(self.output.exists())
        self.package.write_bytes(self.package.read_bytes()[:-8] + b'CE8TST01')
        self.check_result('verify', 2)
        self.assertFalse(self.output.exists())


class RuntimeTests(unittest.TestCase):
    """Only exercise the production file selection. Never run a fixture."""

    def setUp(self):
        work = tempfile.TemporaryDirectory(dir=BUILD)
        self.addCleanup(work.cleanup)
        self.dir = Path(work.name)
        self.output = self.dir / 'unused.exe'
        root = self.root = self.dir / 'src/out/CE8'
        root.mkdir(parents=True)
        (self.dir / 'src/LICENSE').write_text('fixture')
        self.manifest = root / 'cexplore.runtime_deps'
        self.manifest.write_text('\n'.join('./' + n for n in sorted(package.BROWSER)))
        self.vs = self.dir / 'VS'
        self.sdk = self.vs / 'Windows Kits/10'
        self.ucrt = self.sdk / package.UCRT_REDIR
        self.ucrt.mkdir(parents=True)
        self.enterContext(mock.patch.dict(os.environ, {
            'CE8_WINDOWS_SDK': str(self.sdk), 'CE8_VS_ROOT': str(self.dir / 'other-vs')}))
        for name in package.UCRT:
            (self.ucrt / name).write_bytes(b'fixture SDK')
        for name in package.REQUIRED - package.UCRT:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'fixture')
        for name in ('THIRD-PARTY.txt', 'LICENSE-m3u8-parser'):
            (root / 'abdm' / name).write_bytes((ROOT / 'abdm' / name).read_bytes())
        self.jars = []
        for line in (ROOT / 'abdm/THIRD-PARTY.txt').read_text(encoding='utf8').splitlines():
            if line.startswith(('Apache-2.0 ', 'MIT ')):
                _, artifact, version = line.split(':')
                jar = root / 'abdm/lib' / (artifact + '-' + version + '-' + 'a'*32 + '.jar')
                jar.write_bytes(b'fixture')
                self.jars.append(jar)
        self.write_inventory()
        for name in ('cexplore.exe', 'ce8_engine.dll'):
            (root / name).write_bytes(b'MZ\0CE8_InitSandboxV1\0')
        (root / 'vk_swiftshader_icd.json').write_text(
            r'{"ICD":{"library_path":".\\vk_swiftshader.dll"}}')

    def write_inventory(self):
        home = self.root / 'abdm'
        (home / 'FILES.sha256').write_text(''.join(
            hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.relative_to(home).as_posix() + '\n'
            for p in home.rglob('*') if p.is_file() and p.name != 'FILES.sha256'))

    def test_browser_ucrt_comes_only_from_the_x64_sdk(self):
        self.assertEqual(len(package.UCRT), 46)
        self.assertTrue({'ucrtbase.dll', 'api-ms-win-core-kernel32-legacy-l1-1-1.dll',
                         'api-ms-win-crt-private-l1-1-0.dll'} <= package.UCRT)
        self.assertFalse(package.BROWSER & package.UCRT)
        (self.root / 'ucrtbase.dll').write_bytes(b'stale build')
        files = package.runtime(self.root)
        expected = {name: self.ucrt / name for name in package.UCRT}
        self.assertEqual({name: files[name] for name in package.UCRT}, expected)
        self.assertEqual(files['abdm/jre/bin/ucrtbase.dll'], self.root / 'abdm/jre/bin/ucrtbase.dll')
        with self.assertRaisesRegex(ValueError, 'Review runtime'):
            package.browser_files([*package.BROWSER, 'ucrtbase.dll'])
        with self.assertRaisesRegex(ValueError, 'UCRT directory'):
            package.ucrt_files(self.dir / 'missing-sdk')
        del os.environ['CE8_WINDOWS_SDK']
        os.environ['CE8_VS_ROOT'] = str(self.vs)
        self.assertEqual(package.ucrt_files(), expected)

    def test_reject_incomplete_and_unreviewed_ucrt(self):
        path = self.ucrt / 'ucrtbase.dll'
        path.write_bytes(b'')
        with self.assertRaisesRegex(ValueError, 'empty UCRT'):
            package.runtime(self.root)
        path.unlink()
        with self.assertRaisesRegex(ValueError, 'Missing UCRT'):
            package.runtime(self.root)
        path.write_bytes(b'fixture')
        (self.ucrt / 'unexpected.dll').write_bytes(b'unreviewed')
        with self.assertRaisesRegex(ValueError, 'Unexpected entry'):
            package.runtime(self.root)

    def test_reject_ucrt_links(self):
        path = self.ucrt / 'api-ms-win-crt-runtime-l1-1-0.dll'
        target = self.root / 'abdm/jre/bin/ucrtbase.dll'
        # Simulate a redirected path even on Windows without symlink privileges.
        resolve = Path.resolve
        with mock.patch.object(Path, 'resolve', lambda p: target if p == path else resolve(p)):
            with self.assertRaisesRegex(ValueError, 'runtime link'):
                package.ucrt_files(self.sdk)
        path.unlink()
        path.hardlink_to(target)
        with self.assertRaisesRegex(ValueError, 'hard link'):
            package.ucrt_files(self.sdk)

    def test_runtime_excludes_user_data(self):
        root = self.root
        for name in ('SupermiumData/History', 'unrelated.log', 'icons/stale.png',
                     'locales/stale.pak', 'locales/en-US.pak', 'locales/cache/old.pak'):
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        self.assertEqual(set(package.runtime(root)), package.REQUIRED |
                         {p.relative_to(root).as_posix() for p in self.jars} |
                         {'LICENSE-CE8.txt', 'LICENSE-Supermium.txt'})
        with self.manifest.open('a') as f:
            f.write('\n.\\locales\\en-US.pak\n./obj/link.pdb')
        files = package.runtime(root)
        self.assertIn('locales/en-US.pak', files)
        self.assertNotIn('locales/stale.pak', files)
        with self.manifest.open('a') as f:
            f.write('\n./locales/')
        with self.assertRaisesRegex(ValueError, 'Review runtime'):
            package.runtime(root)

    def test_shell_build_inputs_are_never_opened(self):
        ignored = ('content_shell.pak.info', 'test_fonts/Ahem.ttf', './libEGL.dll.pdb',
                   'gen/third_party/devtools-frontend/src/inspector_overlay/common.js',
                   'pyproto/google/protobuf/__init__.py', './test_trace_processor.dll',
                   './VkICD_mock_icd.dll', 'angledata/VkICD_mock_icd.json',
                   './VkLayer_khronos_validation.dll', 'angledata/VkLayer_khronos_validation.json',
                   '../../net/data/dns/', r'..\..\net\data\ssl' + '\\')
        with self.manifest.open('a') as f:
            f.write('\n' + '\n'.join(ignored) + '\nsnapshot_blob.bin\n')
        selected = package.runtime(self.root)
        self.assertEqual(package.BROWSER, set(selected) & package.BROWSER)
        self.assertFalse(set(ignored) & selected.keys())
        self.assertNotIn('test_trace_processor.dll', selected)

    def test_only_reviewed_paths_can_be_selected(self):
        for name in ('../../net/data/dns', '../../net/data/dns/key.pem',
                     '../../net/data/other/', '../../net/data/dns/../', '../symbols.pdb',
                     'test_fonts/../unrelated.dll', 'gen/other.js', 'pyproto/private.py',
                     'libEGL.dll/', 'unreviewed.dll', 'extra.bin', 'stale.pak', 'cache.dat'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                package.browser_files([*package.BROWSER, name])

    def test_runtime_inventory(self):
        root = self.root
        with self.assertRaisesRegex(ValueError, 'Unlisted ABDM'):
            (root / 'abdm/local.log').touch()
            package.runtime(root)
        (root / 'abdm/local.log').unlink()
        with self.assertRaisesRegex(ValueError, 'Modified ABDM'):
            (root / 'abdm/lib/ce8-worker.jar').write_bytes(b'changed')
            package.runtime(root)

    def test_incomplete_classpath_with_matching_inventory(self):
        jar = self.jars[0]
        for data, reason in ((None, 'Check ABDM dependency'), (b'', 'empty ABDM library')):
            with self.subTest(data=data):
                if data is None:
                    jar.unlink()
                else:
                    jar.write_bytes(data)
                self.write_inventory()
                with self.assertRaisesRegex(ValueError, reason):
                    package.runtime(self.root)
        jar.write_bytes(b'fixture')
        (jar.parent / 'other.jar').touch()
        self.write_inventory()
        with self.assertRaisesRegex(ValueError, 'Stale ABDM dependency'):
            package.runtime(self.root)

    def test_review_unexpected_gn_entries(self):
        original = self.manifest.read_text()
        for entry in ('../unrelated.dll', str(self.root / 'cexplore.exe'), 'libcef.dll',
                      './SupermiumData/preferences.json', './old.exe', 'icons/x.dll',
                      'locales/old.exe', 'locales/cache/stale.pak', 'missing.dll'):
            with self.subTest(entry=entry), self.assertRaises(ValueError):
                self.manifest.write_text(original + '\n' + entry)
                package.runtime(self.root)

    def test_required_gn_outputs(self):
        for name in package.BROWSER:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'Missing runtime'):
                self.manifest.write_text('\n'.join(package.BROWSER - {name}))
                package.runtime(self.root)

    def test_production_offline_files(self):
        with mock.patch.object(package, 'pack') as pack, \
                mock.patch.object(package, 'check_native') as review:
            package.offline(self.root, self.output)
            pack.assert_called_once()
            review.assert_called_once_with(pack.call_args.args[1], PREVIEW)
            self.assertIn('THIRD-PARTY-Chromium.txt', pack.call_args.args[1])
        for name in ('THIRD-PARTY-Chromium.txt', 'icons/back.png', 'v8_context_snapshot.bin'):
            path = self.root / name
            path.write_bytes(b'')
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'empty offline'):
                package.offline(self.root, self.output)
            path.unlink()
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'Missing runtime'):
                package.runtime(self.root)
            path.write_bytes(b'fixture')
        self.assertFalse(self.output.exists())

    def test_offline_rejects_test_pair_and_external_driver(self):
        for name, bad, reason in (
            ('cexplore.exe', b'MZ\0CE8_InitSandboxV1\0', 'Invalid Windows image'),
            ('ce8_engine.dll', b'MZ\0CE8_InitSandboxV1\0libcef.dll\0', 'sandbox'),
            ('vk_swiftshader_icd.json', b'{"ICD":{"library_path":"../driver.dll"}}', 'SwiftShader'),
        ):
            path = self.root / name
            original = path.read_bytes()
            path.write_bytes(bad)
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, reason):
                package.offline(self.root, self.output)
            path.write_bytes(original)
        self.assertFalse(self.output.exists())


class NativeChecks(unittest.TestCase):
    def test_debugger_dll_cannot_use_private_java_ucrt(self):
        api = 'api-ms-win-crt-private-l1-1-0.dll'
        java = Path('abdm/jre/bin') / api
        images = {
            PREVIEW: package.Image(False, True, set(), set()),
            Path('dbghelp.dll'): package.Image(True, False, {api}, set()),
            java: package.Image(True, False, set(), set()),
        }
        files = {p.as_posix(): p for p in images if p != PREVIEW}
        with mock.patch.object(package, 'read_image', side_effect=images.__getitem__):
            with self.assertRaisesRegex(ValueError, 'Missing local runtime for dbghelp'):
                package.check_native(files, PREVIEW)
            files[api] = Path('sdk') / api
            images[files[api]] = package.Image(True, False, set(), set())
            package.check_native(files, PREVIEW)

    def test_real_wizard_and_invalid_architecture(self):
        image = package.read_image(PREVIEW)
        self.assertTrue(image.gui)
        self.assertFalse(image.dll)
        self.assertIn('bcrypt.dll', image.imports)
        package.check_native({}, PREVIEW)
        # Change only a private copy of the PE header. Never execute the copy.
        with tempfile.TemporaryDirectory(dir=BUILD) as work:
            path = Path(work) / 'wrong.exe'
            data = bytearray(PREVIEW.read_bytes())
            machine = int.from_bytes(data[60:64], 'little') + 4
            data[machine:machine+2] = b'\x4c\x01'
            path.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'Windows x64'):
                package.check_native({}, path)

    def test_roles_and_private_dependencies(self):
        exe, dll = 'cexplore.exe', 'ce8_engine.dll'
        java = 'abdm/jre/bin/'
        crt = 'vcruntime140.dll'
        images = {
            PREVIEW: package.Image(False, True, {'kernel32.dll'}, set()),
            Path(exe): package.Image(False, True, set(), {b'CE8_InitSandboxV1'}),
            Path(dll): package.Image(True, True, set(), {b'CE8_GetEngineV1'}),
            Path(java + 'java.exe'): package.Image(False, False, {crt}, set()),
            Path(java + 'awt.dll'): package.Image(True, True, {'jvm.dll'}, set()),
            Path(java + 'server/jvm.dll'): package.Image(True, True, {crt}, set()),
            Path(java + crt): package.Image(True, True, set(), set()),
        }
        files = {p.as_posix(): p for p in images if p != PREVIEW}
        with mock.patch.object(package, 'read_image', side_effect=images.__getitem__):
            package.check_native(files, PREVIEW)
            for path, bad, reason in (
                (exe, dict(exports=set()), 'sandbox export'),
                (dll, dict(exports=set()), 'engine export'),
                (dll, dict(imports={'libcef.dll'}), 'CEF import'),
                (dll, dict(dll=False), 'image type'),
                (exe, dict(imports={dll}), 'standalone GUI'),
                (exe, dict(imports={crt}), 'Missing local runtime'),
                (PREVIEW, dict(imports={crt}), 'Missing local runtime'),
                (java + 'java.exe', dict(imports={'jli.dll'}), 'Missing local runtime'),
                (java + 'java.exe', dict(imports={'api-ms-win-crt-time-l1-1-0.dll'}),
                 'Missing local runtime'),
            ):
                key = Path(path)
                with self.subTest(path=path, reason=reason), \
                        mock.patch.dict(images, {key: images[key]._replace(**bad)}), \
                        self.assertRaisesRegex(ValueError, reason):
                    package.check_native(files, PREVIEW)


if __name__ == '__main__':
    unittest.main()
