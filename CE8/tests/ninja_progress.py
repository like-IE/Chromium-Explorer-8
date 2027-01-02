"""Offline checks for the CI progress wrapper. No compiler or network required."""
from contextlib import redirect_stdout
from io import BytesIO, StringIO
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ninja_progress as progress


def line(done, total=100):
    return f'CE8-NINJA [{done}/{total}] CXX object.cc\r\n'.encode()


class ReporterTests(unittest.TestCase):
    def test_only_marked_numeric_counters_reach_the_check(self):
        reporter = progress.Reporter(Mock())
        for invalid in (b'[2/10] CXX', line(101), line(-1), line(0, 0), line(10**9, 10**9),
                        b'log: ' + line(2), b'CE8-NINJA [1/2]bad'):
            reporter.observe(invalid, 100)
        self.assertIsNone(reporter.latest)
        reporter.observe(line(0), 100)
        reporter.observe(line(1), 109)
        reporter.observe(line(1), 110)
        self.assertEqual(reporter.latest, (100, 0, 109, 1, 100))

    def test_rolling_sample_and_graph_resets(self):
        reporter = progress.Reporter(Mock())
        for tick in range(1001):
            reporter.observe(line(tick, 2000), tick)
        self.assertEqual(reporter.latest, (120, 120, 1000, 1000, 2000))
        self.assertLessEqual(len(reporter.history), 31)
        for tick, done, total in [(1010, 1001, 3000), (1020, 8, 3000),
                                  (1015, 9, 3000), (2000, 10, 3000)]:
            reporter.observe(line(done, total), tick)
            self.assertEqual(reporter.latest, (tick, done, tick, done, total))

    def test_slow_check_does_not_block_pipe_and_final_update_is_flushed(self):
        entered, release = threading.Event(), threading.Event()
        samples = []

        def send(sample):
            samples.append(sample)
            entered.set()
            release.wait(timeout=3)

        reporter = progress.Reporter(Mock(send=send))
        reporter.worker.start()
        try:
            reporter.observe(line(1), 100)
            self.assertTrue(entered.wait(timeout=3))
            for count in range(2, 101):
                reporter.observe(line(count), 100 + count)
            self.assertEqual(len(samples), 1)
        finally:
            release.set()
            reporter.finish()
        self.assertEqual(samples, [(100, 1, 100, 1, 100), (100, 1, 200, 100, 100)])
        self.assertFalse(reporter.worker.is_alive())

    def test_no_sample_no_request(self):
        check = Mock()
        reporter = progress.Reporter(check)
        reporter.worker.start()
        reporter.finish()
        check.send.assert_not_called()
        self.assertFalse(reporter.worker.is_alive())

    def test_child_stdout_and_failure_are_preserved_when_reporting_fails(self):
        # A small Python child exercises the actual pipe. It emits arbitrary bytes
        # as well as the status prefix inherited by the real build.
        script = (
            "import os,sys\n"
            "assert not any(k in os.environ for k in ('GH_TOKEN','GITHUB_TOKEN','CE8_CHECK_TOKEN'))\n"
            "prefix = os.environ['NINJA_STATUS'].replace('%f','8').replace('%t','10')\n"
            "sys.stdout.buffer.write(b'raw\\xff\\n' + prefix.encode() + b'LINK\\r\\nlast')\n"
            "sys.exit(17)\n")
        check = Mock()
        check.send.side_effect = subprocess.TimeoutExpired('gh', 5)
        reporter = progress.Reporter(check)
        output, messages = BytesIO(), StringIO()
        with patch.dict(os.environ, GH_TOKEN='unused', GITHUB_TOKEN='unused',
                        CE8_CHECK_TOKEN='unused'), redirect_stdout(messages):
            code = progress.compile_with_progress([sys.executable, '-I', '-B', '-c', script],
                                                 [reporter], output)
        self.assertEqual(code, 17)
        self.assertEqual(output.getvalue(), b'raw\xff\nCE8-NINJA [8/10] LINK\r\nlast')
        self.assertEqual(check.send.call_args.args[0][3:], (8, 10))
        self.assertIn('progress unavailable (timeout)', messages.getvalue())
        self.assertFalse(reporter.worker.is_alive())

    def test_transient_errors_back_off_then_report_only_the_newest_count(self):
        check = Mock()
        check.send.side_effect = [OSError('private diagnostic')] * 3 + [None, None]
        reporter = progress.Reporter(check)
        reporter.observe(line(1), 100)
        delays = []

        def advance(delay):
            delays.append(delay)
            reporter.observe(line(1 + len(delays)), 100 + sum(delays))
            if len(delays) == 4:
                reporter.stop.set()

        with patch.object(reporter.stop, 'wait', side_effect=advance), redirect_stdout(StringIO()) as log:
            reporter.report()
        self.assertEqual(delays, [60, 120, 120, 30])
        self.assertEqual([call.args[0][3] for call in check.send.call_args_list], [1, 2, 3, 4, 5])
        self.assertEqual(log.getvalue().count('progress unavailable (request failed)'), 1)
        self.assertNotIn('private diagnostic', log.getvalue())

    def test_disabled_reporting_keeps_build_output(self):
        output = BytesIO()
        self.assertEqual(progress.compile_with_progress(
            [sys.executable, '-I', '-B', '-c', 'print(42)'], [], output), 0)
        self.assertEqual(output.getvalue().strip(), b'42')

    def test_ninja_and_object_transfer_use_independent_counters(self):
        build = progress.Reporter(Mock())
        archive = progress.Reporter(Mock(), progress.COUNT)
        script = ("import os\nassert os.environ['CE8_PROGRESS'] == '1'\n"
                  "print('CE8-NINJA [125/125] finished')\n"
                  "print('CE8-COUNT [2/1] invalid')\n"
                  "print('CE8-COUNT [4/58] archived')\n")
        self.assertEqual(progress.compile_with_progress(
            [sys.executable, '-I', '-B', '-c', script], [build, archive], BytesIO()), 0)
        self.assertEqual(build.check.send.call_args.args[0][3:], (125, 125))
        self.assertEqual(archive.check.send.call_args.args[0][3:], (4, 58))


class CheckTests(unittest.TestCase):
    @patch.object(progress, 'compile_with_progress', return_value=0)
    def test_split_publishers_never_share_an_id_or_leak_their_token(self, execute):
        env = dict(GITHUB_ACTIONS='true', GITHUB_REF='refs/heads/main', GITHUB_EVENT_NAME='workflow_dispatch',
                   GITHUB_REPOSITORY=progress.REPOSITORY, GITHUB_SERVER_URL='https://github.com',
                   GITHUB_SHA='a' * 40, GITHUB_RUN_ID='72', GITHUB_RUN_ATTEMPT='2', CE8_TARGET='split')
        ids = set()
        for shard in [None, *map(str, range(6))]:
            steps = progress.OBJECT_STEPS if shard is not None else set(progress.PHASES) - {'shard', 'probe'}
            for step in steps:
                with patch.dict(os.environ, env, clear=True):
                    if shard is not None:
                        os.environ['CE8_SHARD'] = shard
                    os.environ['CE8_CHECK_TOKEN'] = 'fixture'
                    self.assertEqual(progress.main(step), 0)
                    self.assertNotIn('CE8_CHECK_TOKEN', os.environ)
                command, reporters, _ = execute.call_args.args
                self.assertEqual(command, [sys.executable, '-B', 'ci.py', step])
                self.assertEqual(len(reporters), 2 if step in ('shard', 'compile') else 1)
                for reporter in reporters:
                    key = reporter.check.external_id
                    self.assertNotIn(key, ids)
                    ids.add(key)
                    if shard is not None:
                        self.assertIn(':objects-' + shard + ':', key)
        self.assertIn('ce8-ninja:72:2', ids)
        self.assertIn('ce8-progress:72:2:build:restore', ids)
        for index in ('', '00', '-1', '6', '0/1'):
            with patch.dict(os.environ, dict(env, CE8_SHARD=index), clear=True), self.assertRaises(SystemExit):
                progress.main('shard')

    @patch.object(progress.subprocess, 'run')
    def test_create_neutral_once_then_update_only_its_output(self, execute):
        execute.return_value = subprocess.CompletedProcess([], 0, b'12345678901\r\n')
        check = progress.Check('fixture', 'a' * 40, '72', '2')
        check.send((100, 4, 130, 20, 100))
        check.send((100, 4, 160, 30, 100))
        first, second = execute.call_args_list
        path = f'repos/{progress.REPOSITORY}/check-runs'
        for call, method, endpoint in [(first, 'POST', path), (second, 'PATCH', path + '/12345678901')]:
            self.assertEqual(call.args[0], ['gh', 'api', '--hostname', 'github.com', '--method',
                                           method, endpoint, '--input', '-', '--jq', '.id'])
            self.assertNotIn(b'fixture', call.kwargs['input'])
            self.assertIs(call.kwargs['stderr'], subprocess.DEVNULL)
            self.assertEqual(call.kwargs['timeout'], progress.REQUEST_TIMEOUT)
            self.assertLess(call.kwargs['timeout'], progress.INTERVAL)
        self.assertEqual(json.loads(first.kwargs['input']), {
            'name': 'CE8 Ninja progress', 'head_sha': 'a' * 40,
            'external_id': 'ce8-ninja:72:2', 'conclusion': 'neutral',
            'output': {'title': 'Ninja 20/100 (20.0%)', 'summary': 'CE8-NINJA/1 100 4 130 20 100'}})
        self.assertEqual(json.loads(second.kwargs['input']), {
            'output': {'title': 'Ninja 30/100 (30.0%)', 'summary': 'CE8-NINJA/1 100 4 160 30 100'}})

    @patch.object(progress.subprocess, 'run')
    def test_rejects_bad_response_without_reprinting_details(self, execute):
        check = progress.Check('fixture', 'b' * 40, '72', '1')
        for status, result in [(1, b'99'), (0, b'0'), (0, b'diagnostic'), (0, b'1/2')]:
            execute.return_value = subprocess.CompletedProcess([], status, result)
            with self.assertRaisesRegex(OSError, '^Progress update failed$'):
                check.send((10, 1, 40, 5, 100))
            self.assertIsNone(check.check_id)

    @patch.object(progress, 'compile_with_progress', return_value=9)
    def test_only_the_expected_workflow_context_enables_reporting(self, compile_step):
        env = dict(GITHUB_ACTIONS='true', GITHUB_REF='refs/heads/main', GITHUB_EVENT_NAME='workflow_dispatch',
                   GITHUB_REPOSITORY=progress.REPOSITORY.lower(), GITHUB_SERVER_URL='https://github.com',
                   GITHUB_SHA='a' * 40, GITHUB_RUN_ID='72', GITHUB_RUN_ATTEMPT='2', CE8_CHECK_TOKEN='fixture')
        for change in ({}, dict(GITHUB_REF='refs/heads/dev'), dict(GITHUB_REPOSITORY='other/repo'),
                       dict(GITHUB_EVENT_NAME='pull_request'), dict(GITHUB_RUN_ID=''),
                       dict(GITHUB_SERVER_URL=''), dict(CE8_CHECK_TOKEN='')):
            with patch.dict(os.environ, {**env, **change}, clear=True):
                self.assertEqual(progress.main(), 9)
                self.assertNotIn('CE8_CHECK_TOKEN', os.environ)
                command, reporter, _ = compile_step.call_args.args
                self.assertEqual(command, [sys.executable, '-B', 'ci.py', 'compile'])
                self.assertEqual(bool(reporter), not change)
        compile_step.reset_mock()
        with patch.dict(os.environ, {}, clear=True), self.assertRaises(SystemExit):
            progress.main()
        compile_step.assert_not_called()


if __name__ == '__main__':
    unittest.main()
