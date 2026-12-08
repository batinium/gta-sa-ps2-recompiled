#!/usr/bin/env python3
"""A tool that fails, for tools/launcher_tasklog_check.py: the launcher runs it as a task (`GTASALauncher --task-test`).

It prints on both streams, things that must not leave the computer (a user name, a device serial, a token), waits until the
check has seen its first line in the task's log file (SA_FAKE_GATE appears), then fails with the exit code 3 and a tool
error event. SA_FAKE_ERROR=<code> picks the error code the event carries."""
import json
import os
import sys
import time

gate = os.environ.get("SA_FAKE_GATE", "")
user = os.environ.get("SA_FAKE_USER", "someone")
print("FIRST-LINE the build starts in /Users/%s/game" % user, flush=True)
print("adb -s EMULATOR5554SERIAL install app.apk", flush=True)
print("00008110-001A2B3C4D5E6F78 is the iPad", flush=True)
sys.stderr.write("STDERR-LINE storepass=hunter2 and token: abcdef123456\n")
sys.stderr.flush()
if gate:
    end = time.time() + 60
    while not os.path.exists(gate) and time.time() < end:
        time.sleep(0.05)
print("LAST-LINE after the gate", flush=True)
code = os.environ.get("SA_FAKE_ERROR", "disk_full")
print("@sa " + json.dumps({"error": code, "message": "the fake tool failed on purpose"}), flush=True)
sys.exit(3)
