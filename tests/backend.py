"""Run the actual local server with a disposable profile and private ports."""
from contextlib import contextmanager
from hashlib import sha256
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time
from uuid import uuid4


HOST = '127.0.0.1'
ROOT = Path(__file__).resolve().parents[1]


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def digest(data):
    return sha256(data).hexdigest().upper()


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind((HOST, 0))
        return probe.getsockname()[1]


class Client:
    def __init__(self, app, profile):
        self.app = Path(app).resolve()
        self.env = dict(os.environ, HOME=profile, LOCALAPPDATA=profile, XDG_STATE_HOME=profile)
        self.udp = free_port(socket.SOCK_DGRAM)
        self.http = free_port(socket.SOCK_STREAM)
        self.cmd = [self.app, '--quiet', '--web', '--http', str(self.http), '--udp', str(self.udp)]
        self.session = ''
        version = subprocess.check_output([self.app, '--version'], env=self.env, timeout=5, encoding='utf-8')
        self.version = dict(line.split(' ', 1) for line in version.splitlines() if ' ' in line)
        self.build = self.version['Build']
        self.api = int(self.version['API'])

    def fetch(self, path, data=None, language='en'):
        conn = http.client.HTTPConnection(HOST, self.http, timeout=10)
        try:
            body = None if data is None else json.dumps(data, separators=(',', ':')).encode()
            conn.request('GET' if data is None else 'POST', path, body,
                         {'Content-Type': 'application/json', 'Accept-Language': language})
            reply = conn.getresponse()
            content = reply.read()
            check(reply.status == 200, f'{path} HTTP {reply.status}: {content[:200]}')
            return content
        finally:
            conn.close()

    def call(self, op, language='en', **args):
        packet = dict(v=1, player=1, session='' if op == 'hello' else self.session,
                      request=str(uuid4()), body=dict(op=op, **args))
        return json.loads(self.fetch('/api', packet, language))

    def connect(self):
        hello = self.call('hello', web_version=self.build, api=self.api)
        check(hello.get('ok') and hello.get('session') and hello['build'] == self.build and hello['api'] == self.api, hello.get('error'))
        self.session = hello['session']
        return hello

    def job(self, op, accept='static', *, timeout=10, **args):
        job = self.call(op, accept=accept, **args)
        check(job.get('job_id'), f'{op} not accepted: {job.get("error")}')
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            result = self.call('status', job_id=job['job_id'])
            check(result.get('state'), result.get('error', 'job status missing'))
            if result['state'] != 'running':
                return result
            time.sleep(.25 if timeout > 10 else .015)
        raise TimeoutError(op)


@contextmanager
def backend(app, *options, terminate=False, preferences=None, state_home=None, cwd=None):
    with tempfile.TemporaryDirectory(prefix='fcc-') as tmp:
        profile = str(state_home or tmp)
        if preferences is not None:
            state = Path(profile)
            if sys.platform == 'darwin':
                state /= 'Library/Application Support'
            folder = state / 'FactoryCC'
            folder.mkdir(parents=True, exist_ok=True)
            (folder / 'terminal.json').write_text(json.dumps(preferences), encoding='utf-8')
        client = Client(app, profile)
        client.cmd.extend(options)
        with subprocess.Popen(client.cmd, cwd=cwd or tmp, env=client.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
            banner = []
            reader = threading.Thread(target=lambda: banner.append(proc.stdout.readline()))
            reader.start()
            try:
                reader.join(8)
                check(banner and banner[0].startswith(('FactoryCC ' + client.version['FactoryCC'] + ' ').encode()),
                      'missing server banner or wrong build')
                yield client
                if terminate:
                    proc.terminate()
                else:
                    client.fetch('/exit', {})
                check(proc.wait(timeout=5) == 0, 'local service exited abnormally')
            finally:
                if proc.poll() is None:
                    proc.kill()
                proc.wait()
                reader.join()
                if proc.returncode:
                    print(proc.stderr.read().decode('utf-8', errors='replace'))
