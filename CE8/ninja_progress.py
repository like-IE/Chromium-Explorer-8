"""Mirror CI output and publish numeric Ninja samples to a neutral GitHub check."""
from collections import deque
import json
import os
import re
import subprocess
import sys
import threading
import time

REPOSITORY = 'like-IE/Chromium-Explorer-8'
INTERVAL = 30
PREFIX = 'CE8-NINJA [%f/%t] '
COUNTER = re.compile(rb'^CE8-NINJA \[([0-9]{1,9})/([1-9][0-9]{0,8})\] ')


class Check:
    """One check per run attempt. Never leave a pending check on cancellation."""
    def __init__(self, token, sha, run, attempt):
        self.token = token
        self.sha = sha
        self.external_id = f'ce8-ninja:{run}:{attempt}'
        self.check_id = None

    def send(self, sample):
        start, before, stamp, done, total = sample
        # Keep a single neutral check. Even if the job is cancelled abruptly
        # it cannot leave a pending check or claim that the build passed.
        data = {'output': {
            'title': f'Ninja {done}/{total} ({done * 1000 // total / 10:.1f}%)',
            'summary': f'CE8-NINJA/1 {start} {before} {stamp} {done} {total}',
        }}
        path = f'repos/{REPOSITORY}/check-runs'
        if self.check_id is None:
            method = 'POST'
            data.update(name='CE8 Ninja progress', head_sha=self.sha,
                        external_id=self.external_id, conclusion='neutral')
        else:
            method = 'PATCH'
            path += f'/{self.check_id}'
        result = subprocess.run(
            ['gh', 'api', '--hostname', 'github.com', '--method', method,
             path, '--input', '-', '--jq', '.id'],
            input=json.dumps(data).encode('ascii'), stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, timeout=5,
            env=dict(os.environ, GH_TOKEN=self.token, GH_PROMPT_DISABLED='1',
                     GH_NO_UPDATE_NOTIFIER='1', GH_NO_EXTENSION_UPDATE_NOTIFIER='1',
                     GH_DEBUG='', GH_PAGER=''))
        if result.returncode or not re.fullmatch(rb'[1-9][0-9]{0,19}', result.stdout.strip()):
            raise OSError('Progress update failed')
        if self.check_id is None:
            self.check_id = int(result.stdout)


class Reporter:
    """The pipe reader never waits on the network or queues compiler output."""
    def __init__(self, check):
        self.check = check
        self.history = deque()
        self.latest = None
        self.ready = threading.Event()
        self.stop = threading.Event()
        self.worker = threading.Thread(target=self.report, daemon=True)

    def observe(self, line, now):
        match = COUNTER.match(line)
        if not match:
            return
        done, total = map(int, match.groups())
        if done > total:
            return
        if self.latest:
            _, _, stamp, last, count = self.latest
            if total != count or done < last or now < stamp:
                self.history.clear()
            elif done == last:
                return
        while self.history and now - self.history[0][0] > 900:
            self.history.popleft()
        if not self.history or now - self.history[-1][0] >= INTERVAL:
            self.history.append((now, done))
        start, before = self.history[0]
        self.latest = (start, before, now, done, total)
        self.ready.set()

    def report(self):
        self.ready.wait()
        sent = None
        retry = INTERVAL
        while True:
            final = self.stop.is_set()
            sample = self.latest
            if sample and sample != sent:
                try:
                    self.check.send(sample)
                    sent, retry = sample, INTERVAL
                except (OSError, subprocess.TimeoutExpired, ValueError):
                    if retry == INTERVAL:
                        print('CE8: progress unavailable; continuing the build.', flush=True)
                    retry = min(300, retry * 2)
            if final:
                return
            self.stop.wait(retry)

    def finish(self):
        self.stop.set()
        self.ready.set()
        self.worker.join(timeout=6)


def compile_with_progress(command, reporter, output):
    env = dict(os.environ, NINJA_STATUS=PREFIX)
    for name in ('CE8_CHECK_TOKEN', 'GH_TOKEN', 'GITHUB_TOKEN'):
        env.pop(name, None)
    if reporter:
        reporter.worker.start()
    try:
        with subprocess.Popen(command, stdout=subprocess.PIPE, env=env) as child:
            for line in child.stdout:
                output.write(line)
                output.flush()
                if reporter and line.startswith(b'CE8-NINJA '):
                    reporter.observe(line, int(time.time()))
            return child.wait()
    finally:
        if reporter:
            reporter.finish()


def main():
    # The build, depot_tools, and all compiler subprocesses inherit no check token.
    token = os.environ.pop('CE8_CHECK_TOKEN', '')
    if os.environ.get('GITHUB_ACTIONS') != 'true':
        raise SystemExit('Use an Actions runner')
    reporter = None
    if (token and os.environ.get('GITHUB_REPOSITORY', '').lower() == REPOSITORY.lower()
            and os.environ.get('GITHUB_SERVER_URL') == 'https://github.com'
            and os.environ.get('GITHUB_REF') == 'refs/heads/main'
            and os.environ.get('GITHUB_EVENT_NAME') == 'workflow_dispatch'
            and re.fullmatch('[0-9a-f]{40}', os.environ.get('GITHUB_SHA', ''))
            and all(re.fullmatch('[1-9][0-9]*', os.environ.get(key, ''))
                    for key in ('GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT'))):
        reporter = Reporter(Check(token, os.environ['GITHUB_SHA'], os.environ['GITHUB_RUN_ID'],
                                  os.environ['GITHUB_RUN_ATTEMPT']))
    return compile_with_progress([sys.executable, '-B', 'ci.py', 'compile'],
                                 reporter, sys.stdout.buffer)


if __name__ == '__main__':
    raise SystemExit(main())
