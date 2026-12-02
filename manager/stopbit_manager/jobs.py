"""Background jobs the page polls: a title, steps as they happen, and a result or an error."""
import os
import sys
import threading
import time
import traceback

from .server import ApiError

KEEP_S = 3600


class Failed(Exception):
    """A job's expected end: its message says it all (no traceback is logged). ApiError is too."""


class Job:
    def __init__(self, jid, title):
        self.id, self.title, self.state = jid, title, "running"
        self.steps, self.result, self.error = [], None, None
        self.finished = None

    def step(self, text):
        self.steps.append(text)

    def done(self, result=None):
        self.result, self.state, self.finished = result, "done", time.monotonic()

    def fail(self, message):
        self.error, self.state, self.finished = message, "failed", time.monotonic()

    def view(self):
        return {"id": self.id, "title": self.title, "state": self.state, "steps": list(self.steps),
                "result": self.result, "error": self.error}


class Jobs:
    def __init__(self):
        self._lock, self._jobs = threading.Lock(), {}

    def start(self, title, fn):
        job = Job(os.urandom(8).hex(), title)
        now = time.monotonic()
        with self._lock:
            self._jobs = {k: j for k, j in self._jobs.items() if j.finished is None or now - j.finished < KEEP_S}
            self._jobs[job.id] = job

        def run():
            try:
                fn(job)
                if job.state == "running":
                    job.done(None)
            except Exception as e:
                if not isinstance(e, (ApiError, Failed)):          # a bug, or a reply nobody expected
                    traceback.print_exc(file=sys.stderr)
                job.fail(str(getattr(e, "message", None) or e) or type(e).__name__)
        threading.Thread(target=run, daemon=True, name="job").start()
        return job.id

    def get(self, jid):
        with self._lock:
            job = self._jobs.get(jid)
            return job.view() if job else None
