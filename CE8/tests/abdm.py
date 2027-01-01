"""Exercise the real ABDM worker using deterministic loopback responses."""
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import queue
import re
import subprocess
import tempfile
import threading
import time
import unittest

AB = Path(os.environ['CE8_ABDM'])
DATA = hashlib.shake_256(b'CE8 range test').digest(12 * 1024 * 1024 + 257)
DIGEST = hashlib.sha256(DATA).digest()


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def handle(self):
        try:
            super().handle()
        except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
            # A paused/cancelled range closes the keep-alive socket as well.
            pass

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.send_file(False)

    def do_GET(self):
        self.send_file(True)

    def send_file(self, body):
        if self.path == '/headers':
            # Accept the connection but never send the response headers.
            self.server.stalled.set()
            self.server.release.wait(30)
            self.close_connection = True
            return
        if self.path == '/offline':
            self.close_connection = True
            return
        if self.path == '/denied':
            return self.send_error(403)
        start, end = 0, len(DATA) - 1
        ranged = self.path in ('/range', '/stall')
        request = self.headers.get('Range')
        if request and ranged:
            m = re.fullmatch(r'bytes=(\d+)-(\d*)', request)
            if not m:
                return self.send_error(416)
            start, end = int(m[1]), min(end, int(m[2] or end))
            if start > end:
                return self.send_error(416)
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{end}/{len(DATA)}')
        else:
            self.send_response(200)
        self.send_header('Accept-Ranges', 'bytes' if ranged else 'none')
        self.send_header('Content-Type', 'application/octet-stream')
        self.send_header('ETag', '"v1"')
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        if not body:
            return
        with self.server.lock:
            self.server.offsets.add(start)
            self.server.active += 1
            self.server.peak = max(self.server.active, self.server.peak)
        try:
            for pos in range(start, end + 1, 32768):
                self.wfile.write(DATA[pos:min(pos + 32768, end + 1)])
                if self.path == '/stall' and end - pos >= 32768:
                    # Let the small range probe finish. Block actual writers
                    # in socket reads, not in our own client-side test code.
                    self.server.stalled.set()
                    self.server.release.wait(30)
                    self.close_connection = True
                    return
                time.sleep(.024 if ranged else .001)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass
        finally:
            with self.server.lock:
                self.server.active -= 1


class WorkerTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=AB)
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.dest = self.folder / '浏览器 测试.bin'
        srv = self.server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        srv.lock = threading.Lock()
        srv.stalled = threading.Event()
        srv.release = threading.Event()
        srv.offsets = set()
        srv.active = srv.peak = 0
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        self.addCleanup(srv.release.set)

    def run_transfer(self, endpoint='range', pause=False, cancel=False, size=len(DATA),
                     conflict=False):
        java = Path(os.environ['CE8_JAVA_HOME']) / 'bin/java.exe'
        command = [java, '-Xmx128m', '-XX:-UsePerfData', '-XX:ActiveProcessorCount=2',
                   '-Duser.home=' + str(AB), '-Djava.io.tmpdir=' + str(AB),
                   '-cp', str(AB / 'abdm/lib/*'), 'ce8.WorkerKt']
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, text=True, encoding='utf8',
                              creationflags=subprocess.CREATE_NO_WINDOW) as p:
            def send(line):
                p.stdin.write(line + '\n')
                p.stdin.flush()
            def read_messages():
                for line in p.stdout:
                    messages.put(line.strip().split())
                messages.put(['EOF'])
            messages = queue.Queue()
            threading.Thread(target=read_messages, daemon=True).start()
            try:
                send(f'http://127.0.0.1:{self.server.server_port}/{endpoint}')
                send(str(self.dest))
                send(str(size))
                send('"v1"')
                if endpoint == 'headers':
                    self.assertTrue(self.server.stalled.wait(30))
                    started = time.monotonic()
                    p.stdin.close()  # Browser pipe vanished before resume() returned.
                until = time.monotonic() + 100
                pending = paused = False
                peak = 0
                while True:
                    fields = messages.get(timeout=max(.1, until - time.monotonic()))
                    status = fields[0]
                    if status not in ('ACTIVE', 'PAUSED', 'BUSY'):
                        break
                    peak = max(peak, int(fields[4]))
                    if status == 'ACTIVE' and int(fields[1]) > 0 and not pending:
                        if cancel or pause or conflict:
                            pending = True
                            if conflict:
                                # The browser checked for existence before starting.
                                # Simulate a file appearing before publication.
                                with self.dest.open('xb') as out:
                                    out.write(b'other writer')
                            else:
                                send('PAUSE' if pause else 'CANCEL')
                    if status == 'PAUSED' and not paused:
                        paused = True
                        self.assertFalse(self.dest.exists())
                        if not cancel:
                            time.sleep(.35)
                        send('CANCEL' if cancel else 'RESUME')
                # CANCELLED acknowledges disk cleanup, not just command receipt.
                if status == 'CANCELLED':
                    self.assertFalse(any(self.folder.iterdir()))
                code = p.wait(timeout=20)
                self.assertIn(status, ('DONE', 'ERROR', 'CANCELLED'))
                self.assertEqual(code, 1 if status == 'ERROR' else 0)
                if endpoint == 'headers':
                    elapsed = time.monotonic() - started
                    print('headers EOF', status, 'exit', code, 'ms', round(elapsed * 1000),
                          flush=True)
                    self.assertLess(elapsed, 5)
                print(endpoint, 'exit', code, 'status', status, 'parts', peak,
                      'distinct offsets', len(self.server.offsets),
                      'peak concurrent GETs', self.server.peak, 'paused', paused, flush=True)
                if pause:
                    self.assertTrue(paused)
                return status
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait(timeout=10)

    def verify(self):
        self.assertEqual(hashlib.sha256(self.dest.read_bytes()).digest(), DIGEST)
        self.assertIn(b'ZoneId=3', Path(str(self.dest) + ':Zone.Identifier').read_bytes())
        self.assertEqual(len(list(self.folder.iterdir())), 1)

    def test_multithread_pause_resume(self):
        self.assertEqual(self.run_transfer(pause=True), 'DONE')
        self.assertGreater(len(self.server.offsets), 1)
        self.assertGreater(self.server.peak, 1)
        self.verify()

    def test_no_ranges(self):
        self.assertEqual(self.run_transfer('plain'), 'DONE')
        self.assertEqual(self.server.offsets, {0})
        self.verify()

    def test_cancel(self):
        self.assertEqual(self.run_transfer(cancel=True), 'CANCELLED')
        self.assertFalse(any(self.folder.iterdir()))

    def test_exit_waiting_for_headers(self):
        self.assertEqual(self.run_transfer('headers'), 'CANCELLED')
        self.assertFalse(any(self.folder.iterdir()))

    def test_cancel_while_paused(self):
        self.assertEqual(self.run_transfer(pause=True, cancel=True), 'CANCELLED')
        self.assertFalse(any(self.folder.iterdir()))

    def test_destination_appears_during_transfer(self):
        self.assertEqual(self.run_transfer(conflict=True), 'ERROR')
        self.assertGreater(self.server.peak, 1)
        self.assertEqual(self.dest.read_bytes(), b'other writer')
        self.assertEqual(len(list(self.folder.iterdir())), 1)

    def test_no_overwrite(self):
        self.dest.write_bytes(b'untouched')
        self.assertEqual(self.run_transfer(), 'ERROR')
        self.assertEqual(self.dest.read_bytes(), b'untouched')
        self.assertFalse(self.server.offsets)

    def test_mismatch(self):
        self.assertEqual(self.run_transfer('plain', size=len(DATA) + 1), 'ERROR')
        self.assertFalse(any(self.folder.iterdir()))

    def test_denied(self):
        self.assertEqual(self.run_transfer('denied'), 'ERROR')
        self.assertFalse(self.server.offsets)
        self.assertFalse(any(self.folder.iterdir()))


if __name__ == '__main__':
    unittest.main()
