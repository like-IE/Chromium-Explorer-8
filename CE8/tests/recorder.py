"""Offline regression tests for the Windows Recorder preflight."""
from contextlib import redirect_stdout
from io import StringIO
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

# tests/abdm.py would otherwise shadow the abdm/ namespace imported by ci.
TESTS = Path(__file__).resolve().parent
with patch.object(sys, 'path', [str(TESTS.parent)] +
                  [p for p in sys.path if Path(p).resolve() != TESTS]):
    import ci


class RecorderTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / 'src'
        self.out = self.src / 'out/CE8'
        self.output = self.out / ci.RECORDER_JS
        self.output.parent.mkdir(parents=True)
        self.source = self.output.with_name('injected.js')
        self.node = self.src / 'third_party/node/win/node.exe'
        self.ninja = self.src / 'ninja.exe'
        paths = patch.multiple(ci.engine, SRC=self.src, OUT=self.out, CACHE=self.root,
                               NINJA=self.ninja, configure=Mock(), verify_tree=Mock())
        paths.start()
        self.addCleanup(paths.stop)

    @patch.object(subprocess, 'run')
    def test_production_bundle_precedes_compile_and_is_checked(self, run):
        stages = list(ci.ENGINE_STEPS)
        self.assertLess(stages.index('generate'), stages.index('recorder'))
        self.assertLess(stages.index('recorder'), stages.index('compile'))
        self.output.write_bytes(b'window.DevToolsRecorder={};')
        with patch.dict(os.environ, DEBUG_INJECTED='true', NODE_OPTIONS='--trace-warnings'):
            ci.recorder_bundle()
            self.assertEqual(os.environ['NODE_OPTIONS'], '--trace-warnings')
        version, build, check = run.call_args_list
        self.assertEqual(version.args[0], [self.node, '--version'])
        self.assertEqual(build.args[0], [self.ninja, '-C', 'out/CE8', '-j', '1', ci.RECORDER_JS])
        self.assertEqual(build.kwargs['cwd'], self.src)
        self.assertEqual(check.args[0], [self.node, '--check', ci.RECORDER_JS])
        self.assertEqual(check.kwargs['cwd'], self.out)
        for call in run.call_args_list:
            self.assertTrue(call.kwargs['check'])
            self.assertNotIn('DEBUG_INJECTED', call.kwargs['env'])
            self.assertEqual(call.kwargs['env']['NODE_OPTIONS'], '--disable-wasm-trap-handler')

    @patch.object(subprocess, 'run')
    def test_missing_empty_or_wrong_bundle_fails(self, run):
        for content in (None, b'', b'console.log(1)'):
            if content is not None:
                self.output.write_bytes(content)
            with self.assertRaisesRegex(SystemExit, 'Missing DevTools'):
                ci.recorder_bundle()
        self.assertEqual(run.call_count, 6)

    @patch.object(subprocess, 'run')
    def test_diagnostics_are_separate_and_never_replace_failed_edge(self, run):
        error = subprocess.CalledProcessError(1, 'ninja')
        run.side_effect = [None, error]
        with self.assertRaises(subprocess.CalledProcessError):
            ci.recorder_bundle()
        self.assertEqual(run.call_count, 2)
        self.source.write_bytes(b'window.DevToolsRecorder={};')
        for rc in (0, 0xc0000005):
            run.side_effect = [None, error, subprocess.CompletedProcess([], rc)]
            stream = StringIO()
            with redirect_stdout(stream), self.assertRaises(subprocess.CalledProcessError) as exc:
                ci.recorder_bundle()
            self.assertIs(exc.exception, error)
            self.assertIn(f'0x{rc:08x}', stream.getvalue())
            cmd = run.call_args.args[0]
            self.assertEqual(cmd[0], self.node)
            self.assertTrue(cmd[1].endswith('/@rollup/wasm-node/dist/bin/rollup'))
            self.assertEqual(self.out / cmd[cmd.index('--input') + 1], self.source)
            self.assertFalse(cmd[-1].is_relative_to(self.out))
            self.assertFalse(cmd[-1].parent.exists())
            self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
