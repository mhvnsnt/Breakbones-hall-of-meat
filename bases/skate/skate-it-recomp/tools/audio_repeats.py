#!/usr/bin/env python3
"""Finds repeated 3 ms output blocks (the "robotic" buzz) in a --dump-audio WAV.

usage: audio_repeats.py audio.wav
A loud 96-sample block that exactly equals one of the previous two blocks is
audio the game did not regenerate in time.
"""
import sys
import wave

import numpy as np

w = wave.open(sys.argv[1])
rate = w.getframerate()
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").reshape(-1, 2).astype(np.int32)
B = 96
n = len(a) // B
blocks = a[: n * B].reshape(n, B, 2)
amp = blocks.max(axis=(1, 2)) - blocks.min(axis=(1, 2))
rep = [i for i in range(2, n)
       if amp[i] > 400 and (np.array_equal(blocks[i], blocks[i - 1]) or np.array_equal(blocks[i], blocks[i - 2]))]
silent_gaps = 0
for i in range(1, n - 1):  # sudden full-silence block between loud ones (dropout)
    if amp[i] == 0 and amp[i - 1] > 2000 and amp[i + 1] > 2000:
        silent_gaps += 1
print("duration %.1fs, repeated loud blocks %d, dropouts %d" % (len(a) / rate, len(rep), silent_gaps))
for i in rep[:20]:
    print("  t=%.2fs amp %d" % (i * B / rate, amp[i]))
