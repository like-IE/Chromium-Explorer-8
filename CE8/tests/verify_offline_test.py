"""Exercise verification and publication boundaries without running any EXE."""
import os
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import verify_offline as verify


class VerifyTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=verify.CACHE)
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.root = self.work / 'output'
        self.keep = self.work / '验收目录'
        self.installer = self.work / 'fixture.exe'
        stub = self.work / 'CE8SetupPreview.exe'
        stub.write_bytes(b'MZ fixture only')
        # Exercise publication and the two Java probes here. setup.py checks
        # the full inventory. Keep failure scenarios small on a rotating disk.
        self.enterContext(patch.object(verify.package, 'REQUIRED', {
            'cexplore.exe', 'ce8_engine.dll', 'abdm/jre/bin/java.exe', 'abdm/lib/ce8-worker.jar',
        }))
        self.files = {name: self.root / name for name in verify.package.REQUIRED}
        for name, path in self.files.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode('ascii'))
        verify.package.pack(stub, self.files, self.installer)
        self.enterContext(patch.multiple(verify, BUILD=self.work, CACHE=self.work))
        self.enterContext(patch.object(verify.package, 'reviewed_runtime', return_value=self.files))
        self.enterContext(patch.object(subprocess, 'run', side_effect=self.simulate))
        self.calls = []
        self.case = ''

    def simulate(self, cmd, *, cwd, env, **options):
        self.assertEqual(env['PATH'], str(Path(os.environ['SystemRoot']) / 'System32'))
        self.assertFalse({'JAVA_HOME', 'CLASSPATH', '_JAVA_OPTIONS', 'JAVA_TOOL_OPTIONS'} & env.keys())
        self.assertEqual(Path(env['TEMP']), cwd.parent)
        self.assertEqual([p.name for p in cwd.iterdir()], ['CE8.exe'])
        self.assertEqual((cwd / 'CE8.exe').read_bytes(), self.installer.read_bytes())
        if self.case == 'race' and cmd[-1] == 'ce8.WorkerKt':
            # An unrelated installation appeared after the version probe.
            # The worker must still run from the private staging directory.
            self.assertEqual([p.name for p in self.keep.iterdir()], ['prior'])
        else:
            self.assertFalse(self.keep.exists())
        self.calls.append(cmd[0].name)
        if cmd[0].name == 'java.exe':
            self.assertEqual(cmd[0], self.dest / 'abdm/jre/bin/java.exe')
            if cmd[-1] == 'ce8.WorkerKt':
                self.assertEqual(cmd[-3:-1], ['-cp', str(self.dest / 'abdm/lib/*')])
                self.assertEqual(options['input'], b'\n')
                reply = b'' if self.case == 'worker' else b'ERROR INVALID\r\n'
                return subprocess.CompletedProcess(cmd, 1, stdout=reply)
            self.assertIn('-version', cmd)
            if self.case == 'race':
                self.keep.mkdir()
                (self.keep / 'prior').touch()
            version = verify.VERSION + '0' if self.case == 'java' else verify.VERSION
            info = f'java.runtime.version = {version}-LTS\njava.vendor = BellSoft\nos.arch = amd64'
            return subprocess.CompletedProcess(cmd, 0, stderr=info.encode('ascii'))
        self.assertEqual(cmd[0], self.work / 'setup_test.exe')
        self.assertEqual(cmd[2], cwd / 'CE8.exe')
        if cmd[1] == 'wizard':
            self.dest = cmd[3]
            shutil.copytree(self.root, self.dest)
            if self.case == 'sidecar':
                (cwd / 'extra').touch()
            if self.case == 'leftover':
                (cwd.parent / 'test.install-123').mkdir()
            return subprocess.CompletedProcess(cmd, 0)
        self.assertEqual(cmd[1], 'verify')
        self.assertEqual(cmd[3], self.dest)
        if self.case == 'damage':
            (self.dest / 'abdm/jre/bin/java.exe').write_bytes(b'changed')
        if self.case == 'extra':
            (self.dest / 'unlisted').touch()
        return subprocess.CompletedProcess(cmd, 0 if self.case == 'duplicate' else 3)

    def test_verified_only_then_publish(self):
        result = verify.verify(self.root, self.installer, self.keep)
        self.assertEqual(result, (len(self.files), verify.digest(self.installer)))
        self.assertEqual(self.calls, ['setup_test.exe', 'setup_test.exe', 'java.exe', 'java.exe'])
        self.assertTrue((self.keep / 'cexplore.exe').is_file())
        self.assertFalse(self.dest.parent.exists())
        with self.assertRaisesRegex(verify.OfflineError, 'already exists'):
            verify.verify(self.root, self.installer, self.keep)
        self.assertEqual(len(self.calls), 4)

    def test_temporary_by_default(self):
        verify.verify(self.root, self.installer)
        self.assertFalse(self.dest.parent.exists())

    def test_package_and_verification_progress_only_finish_on_success(self):
        with patch.dict(os.environ, CE8_PROGRESS='1'), redirect_stdout(StringIO()) as output:
            verify.package.pack(self.work / 'CE8SetupPreview.exe', self.files, self.work / 'other.exe')
            self.assertIn('CE8-COUNT [4/4]', output.getvalue())
            self.case = 'damage'
            with self.assertRaises(verify.OfflineError):
                verify.verify(self.root, self.installer)
            self.assertIn('CE8-COUNT [4/6]', output.getvalue())
            self.assertNotIn('CE8-COUNT [6/6]', output.getvalue())
            self.case = ''
            verify.verify(self.root, self.installer)
            self.assertIn('CE8-COUNT [6/6]', output.getvalue())

    def test_bad_stub_or_marker(self):
        data = self.installer.read_bytes()
        for bad in (b'ZZ' + data[2:], data[:-8] + b'CE8TST01'):
            self.installer.write_bytes(bad)
            with self.assertRaises(verify.OfflineError):
                verify.verify(self.root, self.installer, self.keep)
            self.assertFalse(self.calls)
            self.assertFalse(self.keep.exists())

    def test_failed_checks_never_publish(self):
        for case in ('sidecar', 'leftover', 'duplicate', 'damage', 'extra', 'java', 'worker'):
            with self.subTest(case=case):
                self.case = case
                self.calls.clear()
                with self.assertRaises(verify.OfflineError):
                    verify.verify(self.root, self.installer, self.keep)
                self.assertEqual(self.calls.count('java.exe'), {'java': 1, 'worker': 2}.get(case, 0))
                self.assertFalse(self.keep.exists())
                self.assertFalse(self.dest.parent.exists())

    def test_late_destination_preserved(self):
        self.case = 'race'
        with self.assertRaises(FileExistsError):
            verify.verify(self.root, self.installer, self.keep)
        self.assertEqual(self.calls, ['setup_test.exe', 'setup_test.exe', 'java.exe', 'java.exe'])
        self.assertEqual([p.name for p in self.keep.iterdir()], ['prior'])
        self.assertFalse(self.dest.parent.exists())


if __name__ == '__main__':
    unittest.main()
