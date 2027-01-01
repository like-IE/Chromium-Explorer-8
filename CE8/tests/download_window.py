"""Run the native CE8 controller against the loopback ABDM fixture."""
from abdm import AB, WorkerTest
import subprocess
import time
import unittest


class WindowTest(unittest.TestCase):
    setUp = WorkerTest.setUp
    verify = WorkerTest.verify

    def run_session(self, mode, endpoint='range'):
        url = f'http://127.0.0.1:{self.server.server_port}/{endpoint}\n'
        result = subprocess.run([AB / 'ce8_dl_test.exe', mode, AB / 'abdm', self.dest],
                                input=url, text=True, timeout=110,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        print(mode, 'exit', result.returncode, 'distinct offsets', len(self.server.offsets),
              'peak concurrent GETs', self.server.peak, flush=True)
        self.assertEqual(result.returncode, 0)

    def test_multithread_pause_resume(self):
        self.run_session('pause')
        self.assertGreater(self.server.peak, 1)
        self.assertGreater(len(self.server.offsets), self.server.peak)
        self.verify()

    def test_no_ranges(self):
        self.run_session('plain', 'plain')
        self.assertEqual(self.server.offsets, {0})
        self.verify()

    def test_auto_close(self):
        self.run_session('auto')
        self.verify()

    def test_cancel(self):
        self.run_session('cancel')
        self.assertTrue(self.server.offsets)
        self.assertFalse(any(self.folder.iterdir()))

    def test_browser_exit(self):
        self.run_session('shutdown')
        self.assertTrue(self.server.offsets)
        self.assertFalse(any(self.folder.iterdir()))

    def test_exit_blocked_range_reads(self):
        try:
            self.run_session('shutdown', 'stall')
            self.assertTrue(self.server.stalled.is_set())
            self.assertFalse(any(self.folder.iterdir()))
        finally:
            # A failing build may leave its JVM behind. Release the fixture
            # before TemporaryDirectory cleanup, without masking the failure.
            self.server.release.set()
            until = time.monotonic() + 15
            while any(self.folder.iterdir()) and time.monotonic() < until:
                time.sleep(.05)

    def test_before_start(self):
        for mode in ('dismiss', 'immediate', 'missing'):
            with self.subTest(mode=mode):
                self.run_session(mode)
                self.assertFalse(self.server.offsets)
                self.assertFalse(any(self.folder.iterdir()))

    def test_parallel_windows_and_shutdown_during_picker(self):
        self.run_session('two')
        self.verify()

    def test_real_picker_shutdown(self):
        self.run_session('picker')
        self.assertFalse(self.server.offsets)
        self.assertFalse(any(self.folder.iterdir()))

    def test_cancel_after_publish_never_opens_or_auto_closes(self):
        self.run_session('late')
        self.assertFalse(self.server.offsets)
        self.assertFalse(any(self.folder.iterdir()))

    def test_disconnected(self):
        self.run_session('error', 'offline')
        self.assertFalse(any(self.folder.iterdir()))

    def test_denied(self):
        self.run_session('error', 'denied')
        self.assertFalse(any(self.folder.iterdir()))


if __name__ == '__main__':
    unittest.main()
