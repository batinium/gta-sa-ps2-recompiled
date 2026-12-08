#!/usr/bin/env python3
"""A tool for tools/launcher_mobile_page_check.py: the launcher runs it as a task (`GTASALauncher --fake-task`) so the Mobile
page can be checked coming back from a task that went well or badly, with no phone, no Xcode and nothing installed.

It prints a stage and a few lines, then ends well, or (SA_FAKE_ERROR=<code>) fails with that tool error code."""
import json
import os
import sys
import time

print("@sa " + json.dumps({"stage": "fake", "title": "A fake step"}), flush=True)
for i in range(3):
    print("line %d of the fake tool" % i, flush=True)
    time.sleep(0.05)
code = os.environ.get("SA_FAKE_ERROR", "")
if code:
    print("@sa " + json.dumps({"error": code, "message": "the fake tool failed on purpose"}), flush=True)
    sys.exit(3)
print("@sa " + json.dumps({"result": "ok"}), flush=True)
