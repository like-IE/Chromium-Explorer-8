"""Mirror a CI step and publish only numeric samples, outside the build process."""
import argparse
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
# A loaded Windows runner can take several seconds just to start gh. Keep
# publishing off the build thread, but allow the in-flight request to finish.
REQUEST_TIMEOUT = 15
MAX_RETRY = 120
PREFIX = 'CE8-NINJA [%f/%t] '
COUNTER = re.compile(rb'\[([0-9]{1,9})/([1-9][0-9]{0,8})\] ')
NINJA = b'CE8-NINJA '
COUNT = b'CE8-COUNT '
# Only these ci.py commands can be wrapped. Two steps have two distinct
# counters: compile after import, or archive after a shard's Ninja run.
PHASES = {
    'checks': ('checks',),
    'reader': ('reader',), 'downloader': ('downloader',), 'prepare': ('prepare',),
    'sync': ('sync',), 'generate': ('generate',), 'recorder': ('recorder',),
    'probe': ('probe',), 'shard': ('shard', 'archive'), 'compile': ('compile',),
    'package': ('package',), 'verify': ('verify',),
}
NINJA_PHASES = {'compile', 'shard', 'recorder', 'probe'}
OBJECT_STEPS = {'checks', 'prepare', 'sync', 'generate', 'recorder', 'probe', 'shard'}


class Check:
    """Separate jobs and phases, preserving the original build counter's ID."""
    def __init__(self, token, sha, run, attempt, lane='build', phase='compile'):
        self.token = token
        self.sha = sha
        self.name = f'CE8 progress / {lane} / {phase}'
        self.external_id = f'ce8-progress:{run}:{attempt}:{lane}:{phase}'
        self.schema = 'CE8-PROGRESS/1'
        self.label = phase.capitalize()
        if phase == 'compile':
            self.name = 'CE8 Ninja progress'
            self.external_id = f'ce8-ninja:{run}:{attempt}'
            self.schema = 'CE8-NINJA/1'
            self.label = 'Ninja'
        self.check_id = None

    def send(self, sample):
        start, before, stamp, done, total = sample
        # Keep a single neutral check. Even if the job is cancelled abruptly
        # it cannot leave a pending check or claim that the build passed.
        data = {'output': {
            'title': f'{self.label} {done}/{total} ({done * 1000 // total / 10:.1f}%)',
            'summary': f'{self.schema} {start} {before} {stamp} {done} {total}',
        }}
        path = f'repos/{REPOSITORY}/check-runs'
        if self.check_id is None:
            method = 'POST'
            data.update(name=self.name, head_sha=self.sha,
                        external_id=self.external_id, conclusion='neutral')
        else:
            method = 'PATCH'
            path += f'/{self.check_id}'
        result = subprocess.run(
            ['gh', 'api', '--hostname', 'github.com', '--method', method,
             path, '--input', '-', '--jq', '.id'],
            input=json.dumps(data).encode('ascii'), stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, timeout=REQUEST_TIMEOUT,
            env=dict(os.environ, GH_TOKEN=self.token, GH_PROMPT_DISABLED='1',
                     GH_NO_UPDATE_NOTIFIER='1', GH_NO_EXTENSION_UPDATE_NOTIFIER='1',
                     GH_DEBUG='', GH_PAGER=''))
        if result.returncode or not re.fullmatch(rb'[1-9][0-9]{0,19}', result.stdout.strip()):
            raise OSError('Progress update failed')
        if self.check_id is None:
            self.check_id = int(result.stdout)


class Reporter:
    """The pipe reader never waits on the network or queues compiler output."""
    def __init__(self, check, marker=NINJA):
        self.check = check
        self.marker = marker
        self.history = deque()
        self.latest = None
        self.ready = threading.Event()
        self.stop = threading.Event()
        self.worker = threading.Thread(target=self.report, daemon=True)

    def observe(self, line, now):
        if not line.startswith(self.marker):
            return
        match = COUNTER.match(line, len(self.marker))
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
                except (OSError, subprocess.TimeoutExpired, ValueError) as exc:
                    if retry == INTERVAL:
                        # Do not print subprocess arguments, response bodies, or credentials.
                        reason = 'timeout' if isinstance(exc, subprocess.TimeoutExpired) else 'request failed'
                        print(f'CE8: progress unavailable ({reason}); continuing the build.', flush=True)
                    retry = min(MAX_RETRY, retry * 2)
            if final:
                return
            self.stop.wait(retry)

    def finish(self):
        self.stop.set()
        self.ready.set()
        self.worker.join(timeout=REQUEST_TIMEOUT + 1)


def compile_with_progress(command, reporters, output):
    env = dict(os.environ, NINJA_STATUS=PREFIX, CE8_PROGRESS='1')
    for name in ('CE8_CHECK_TOKEN', 'GH_TOKEN', 'GITHUB_TOKEN'):
        env.pop(name, None)
    for reporter in reporters:
        reporter.worker.start()
    try:
        with subprocess.Popen(command, stdout=subprocess.PIPE, env=env) as child:
            for line in child.stdout:
                output.write(line)
                output.flush()
                if line.startswith((NINJA, COUNT)):
                    for reporter in reporters:
                        reporter.observe(line, int(time.time()))
            return child.wait()
    finally:
        for reporter in reporters:
            reporter.finish()


def main(step='compile'):
    # The build, depot_tools, and all compiler subprocesses inherit no check token.
    token = os.environ.pop('CE8_CHECK_TOKEN', '')
    if os.environ.get('GITHUB_ACTIONS') != 'true':
        raise SystemExit('Use an Actions runner')
    shard = os.environ.get('CE8_SHARD')
    if shard is not None:
        if (step not in OBJECT_STEPS or os.environ.get('CE8_TARGET') != 'split'
                or not re.fullmatch('[0-5]', shard)):
            raise SystemExit('Expected a split object job')
    elif step == 'shard':
        raise SystemExit('Missing shard index')
    lane = 'build' if shard is None else 'objects-' + shard
    phases = PHASES[step]
    if step == 'compile' and os.environ.get('CE8_TARGET') == 'split':
        phases = ('restore', 'compile')
    reporters = []
    if (token and os.environ.get('GITHUB_REPOSITORY', '').lower() == REPOSITORY.lower()
            and os.environ.get('GITHUB_SERVER_URL') == 'https://github.com'
            and os.environ.get('GITHUB_REF') == 'refs/heads/main'
            and os.environ.get('GITHUB_EVENT_NAME') == 'workflow_dispatch'
            and re.fullmatch('[0-9a-f]{40}', os.environ.get('GITHUB_SHA', ''))
            and all(re.fullmatch('[1-9][0-9]*', os.environ.get(key, ''))
                    for key in ('GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT'))):
        for phase in phases:
            check = Check(token, os.environ['GITHUB_SHA'], os.environ['GITHUB_RUN_ID'],
                          os.environ['GITHUB_RUN_ATTEMPT'], lane, phase)
            reporters.append(Reporter(check, NINJA if phase in NINJA_PHASES else COUNT))
    return compile_with_progress([sys.executable, '-B', 'ci.py', step],
                                 reporters, sys.stdout.buffer)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', nargs='?', choices=PHASES, default='compile')
    raise SystemExit(main(parser.parse_args().step))
