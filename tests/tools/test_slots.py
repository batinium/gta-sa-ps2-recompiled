"""tools/slots.py: the job that waits longest is next, and a dead waiter stops nobody."""
import os
import subprocess
import sys
import tempfile
import time
import unittest

SLOTS = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools", "slots.py")
# writes its name, then keeps the slot until the file is there (no file named: until nothing)
NOTE = """import os, sys, time
open(sys.argv[1], 'a').write(sys.argv[2])
while sys.argv[3] and not os.path.exists(sys.argv[3]):
    time.sleep(0.05)
"""


class Slots(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.out = os.path.join(self.tmp.name, "order")
        self.env = dict(os.environ, SA_SLOT_DIR=os.path.join(self.tmp.name, "slots"))
        self.queue = self.env["SA_SLOT_DIR"] + "_queue"

    def job(self, name, until="", said=subprocess.DEVNULL):
        return subprocess.Popen([sys.executable, SLOTS, "t-x", "-n", "1", "--", sys.executable, "-c", NOTE, self.out, name, until],
                                env=self.env, stderr=said)

    def test_status_of_a_slot_that_cannot_be_read(self):  # Windows: the locked byte is closed to others
        import contextlib
        import importlib.util
        import io
        from unittest import mock
        spec = importlib.util.spec_from_file_location("slots_status", SLOTS)
        slots = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(slots)
        slots.DIR = self.env["SA_SLOT_DIR"]
        os.makedirs(slots.DIR)
        open(os.path.join(slots.DIR, "game.0"), "w").close()

        class Locked(io.StringIO):
            def read(self, *_):
                raise PermissionError(13, "Permission denied")

        out = io.StringIO()
        with mock.patch.object(slots.fcntl, "flock", side_effect=PermissionError(13, "held")), \
                mock.patch.object(slots, "open", lambda *a, **k: Locked(), create=True), contextlib.redirect_stdout(out):
            slots.status()
        self.assertIn("HELD", out.getvalue())

    def order(self):
        return open(self.out).read() if os.path.exists(self.out) else ""

    def until(self, true):
        end = time.time() + 90
        while not true():
            self.assertLess(time.time(), end, "waited too long, order so far: " + self.order())
            time.sleep(0.02)

    def test_first_come_first_served(self):
        release = os.path.join(self.tmp.name, "release")
        self.addCleanup(lambda: open(release, "w").close())  # a failure in between leaves no job behind
        jobs = [self.job("a", release)]
        self.until(lambda: self.order() == "a")
        for i, name in enumerate("bcdef"):
            jobs.append(self.job(name))
            self.until(lambda: len(os.listdir(self.queue)) == i + 1)
        self.assertEqual(self.order(), "a")
        open(release, "w").close()
        self.assertEqual([j.wait(120) for j in jobs], [0] * 6)
        self.assertEqual(self.order(), "abcdef")
        self.assertEqual(os.listdir(self.queue), [])

    def test_dead_waiter_and_other_kind(self):
        os.makedirs(self.queue)
        for name, age in (("t-x.%020d.1" % 1, 60), ("t-x.%020d.2" % 2, 9999), ("t.%020d.3" % 3, 0)):
            path = os.path.join(self.queue, name)
            open(path, "w").close()
            os.utime(path, (time.time() - age,) * 2)
        self.assertEqual(self.job("a").wait(90), 0)
        self.assertEqual(self.order(), "a")
        self.assertEqual(len(os.listdir(self.queue)), 2)  # the long dead one is cleared away

    def test_living_older_waiter_goes_first(self):
        os.makedirs(self.queue)
        path = os.path.join(self.queue, "t-x.%020d.1" % 1)
        open(path, "w").close()
        said = os.path.join(self.tmp.name, "said")
        with open(said, "w") as f:
            job = self.job("a", said=f)

        def looked():
            os.utime(path)  # the older waiter stays alive however long this takes
            return "1 waiting before this one" in open(said).read() or job.poll() is not None
        self.until(looked)
        self.assertEqual(self.order(), "")
        os.remove(path)
        self.assertEqual(job.wait(90), 0)


if __name__ == "__main__":
    unittest.main()
