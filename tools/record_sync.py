#!/usr/bin/env python3
"""Measure the audio / video offset of a recording made with SA_RECORD_SYNCTEST=1 (docs/RECORDING.md "Checking").

That test mode draws a white square in the top-left corner for 100 ms every 2 s from the start of the recording and
puts a 1 kHz beep of 100 ms at the same moments into the recording's sound. This tool decodes both with ffmpeg (on
the PATH) and prints, per flash, when the square appears in the video and when the beep starts in the sound.

    python3 tools/record_sync.py recordings/sa_20261122-120000.mp4
"""
import argparse
import json
import math
import struct
import subprocess
import sys


def probe(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-of", "json", path], check=True,
                         capture_output=True, text=True).stdout
    return json.loads(out)["streams"]


def video_onsets(path, fps):
    # the top-left 16x16 corner of every frame, grey, as raw bytes
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vf", "crop=16:16:0:0,format=gray", "-fps_mode", "passthrough",
                          "-f", "rawvideo", "-"],
                         check=True, capture_output=True).stdout
    frames = [raw[i:i + 256] for i in range(0, len(raw) - 255, 256)]
    times = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "frame=pts_time",
                            "-of", "csv=p=0", path], check=True, capture_output=True, text=True).stdout.split()
    times = [t.strip(",") for t in times]
    onsets, was = [], False
    for i, f in enumerate(frames):
        bright = sum(f) / len(f) > 200
        if bright and not was:
            onsets.append(float(times[i]) if i < len(times) else i / fps)
        was = bright
    return onsets


def audio_onsets(path):
    rate = 48000
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:a:0", "-ac", "1", "-ar", str(rate), "-f", "s16le", "-"],
                         check=True, capture_output=True).stdout
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw[:len(raw) // 2 * 2])
    win = rate // 1000  # 1 ms windows
    onsets, was = [], False
    for i in range(0, len(samples) - win, win):
        rms = math.sqrt(sum(s * s for s in samples[i:i + win]) / win)
        loud = rms > 6000
        if loud and not was:
            onsets.append(i / rate)
        was = loud
    # the game's own sound may be loud too: keep onsets near the 2 s grid
    return [t for t in onsets if abs(t - round(t / 2) * 2) < 0.4]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    a = ap.parse_args()
    streams = probe(a.file)
    v = next(s for s in streams if s["codec_type"] == "video")
    num, den = v["r_frame_rate"].split("/")
    fps = float(num) / float(den)
    vo, ao = video_onsets(a.file, fps), audio_onsets(a.file)
    diffs = []
    for t in vo:
        near = [x for x in ao if abs(x - t) < 0.5]
        if near:
            d = min(near, key=lambda x: abs(x - t)) - t
            diffs.append(d)
            print(f"flash {t:7.3f} s  beep {t + d:7.3f} s  audio - video {d * 1000:+6.1f} ms")
        else:
            print(f"flash {t:7.3f} s  no beep found")
    if not diffs:
        sys.exit("no flash / beep pairs found (recorded with SA_RECORD_SYNCTEST=1?)")
    mean = sum(diffs) / len(diffs)
    print(f"{len(diffs)} pairs: mean {mean * 1000:+.1f} ms, min {min(diffs) * 1000:+.1f}, max {max(diffs) * 1000:+.1f} "
          f"(one video frame is {1000 / fps:.1f} ms)")
    sys.exit(0 if all(abs(d) < 0.1 for d in diffs) else 1)


if __name__ == "__main__":
    main()
