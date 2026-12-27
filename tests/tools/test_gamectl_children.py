#!/usr/bin/env python3
"""A test that is cut off does not leave its game running (tools/gamectl.py end_with_parent)."""
import os
import signal
import subprocess
import sys
import time
import unittest

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools")
PARENT = """
import subprocess, sys, time
sys.path.insert(0, sys.argv[1])
import gamectl
game = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
gamectl.end_with_parent(game)
print(game.pid, flush=True)
time.sleep(60)
"""


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


@unittest.skipIf(os.name == "nt", "signals")
class EndWithParent(unittest.TestCase):
    def test_a_terminated_parent_takes_its_game_along(self):
        with subprocess.Popen([sys.executable, "-c", PARENT, TOOLS], stdout=subprocess.PIPE, text=True) as parent:
            pid = int(parent.stdout.readline())
            try:
                parent.send_signal(signal.SIGTERM)
                parent.wait(20)
                for _ in range(100):  # the killed game is reaped by init
                    if not alive(pid):
                        break
                    time.sleep(0.05)
                self.assertFalse(alive(pid), "the game outlived the test")
            finally:
                if alive(pid):
                    os.kill(pid, signal.SIGKILL)


if __name__ == "__main__":
    unittest.main()
