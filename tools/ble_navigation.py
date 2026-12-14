"""On-demand, local-only route snapshots. Never pair from a web request."""
import json
import subprocess
import threading
import time


class DemoNavigation:
    def snapshot(self):
        return dict(active=True, km=9.6, minutes=20, arrival_percent=94)

    def close(self):
        pass


class Navigation:
    """One monitor per dashboard, shared across tabs. USB status never waits on BLE."""
    def __init__(self, root):
        self.root = root
        self.tool = root / '.deps/tesla-mac/nav'
        for file in [self.tool, *(self.tool.parent / 'private' / k for k in ('vin', 'monitor.key'))]:
            if not file.is_file():
                raise FileNotFoundError('请先完成 Mac 蓝牙监测工具的构建和配对')
        self.lock = threading.Lock()
        self.expires = self.retry = self.fresh_until = 0
        self.route = self.worker = None
        self.closed = threading.Event()

    def snapshot(self):
        with self.lock:
            now = time.monotonic()
            if not self.closed.is_set():
                self.expires = now + 2.5
                if self.worker is None and now >= self.retry:
                    self.worker = threading.Thread(target=self._stream, daemon=True)
                    self.worker.start()
                if now < self.fresh_until and self.route is not None:
                    return self.route.copy()
            return {'state': 'unavailable' if now < self.retry else 'connecting'}

    def _stream(self):
        failed = False
        try:
            with subprocess.Popen([str(self.tool), '-count', '600', 'read'],
                                  cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  text=True, encoding='utf-8') as reader:
                try:
                    deadline = time.monotonic() + 30
                    def consume():
                        for line in reader.stdout:
                            try:
                                item = json.loads(line)
                                if type(item.get('active')) is not bool: break
                            except (ValueError, AttributeError): break
                            with self.lock:
                                self.route = item
                                self.fresh_until = time.monotonic() + 8
                    consumer = threading.Thread(target=consume, daemon=True)
                    consumer.start()
                    while not self.closed.wait(.25):
                        with self.lock:
                            now = time.monotonic()
                            if now >= self.expires: break
                            if reader.poll() is not None or not consumer.is_alive() or now > (self.fresh_until or deadline):
                                failed = True
                                break
                finally:
                    if reader.poll() is None:
                        reader.terminate()
                        try: reader.wait(timeout=1)
                        except subprocess.TimeoutExpired: reader.kill(); reader.wait()
                    consumer.join(timeout=1)
        except OSError:
            failed = True
        finally:
            with self.lock:
                self.worker = self.route = None
                self.fresh_until = 0
                self.retry = time.monotonic() + 10 if failed else 0

    def close(self):
        self.closed.set()
        with self.lock:
            worker = self.worker
        if worker: worker.join(timeout=3)
