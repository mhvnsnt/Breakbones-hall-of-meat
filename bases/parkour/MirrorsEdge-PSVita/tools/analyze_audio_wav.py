#!/usr/bin/env python3
"""Numerical s16 WAV audit. Requires numpy; does not play or contact a device."""
import argparse
import hashlib
import json
import wave
import numpy as np


def read(path):
    with wave.open(path, 'rb') as w:
        assert w.getsampwidth() == 2
        return w.getframerate(), np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').reshape(-1, w.getnchannels()).astype(float)


def audit(path):
    rate, x = read(path)
    diff = np.diff(x, axis=0)
    # Average Hann-window periodograms, omitting the initial silent second.
    n = 8192
    windows = x[rate:rate + ((len(x)-rate)//n)*n].reshape(-1, n, x.shape[1])
    spectrum = np.mean(abs(np.fft.rfft(windows * np.hanning(n)[None, :, None], axis=1))**2, axis=(0,2))
    freq = np.fft.rfftfreq(n, 1/rate)
    total = spectrum.sum()
    return dict(path=path, sha256=hashlib.sha256(open(path, 'rb').read()).hexdigest(), frames=len(x), rate=rate,
                rms=np.sqrt(np.mean(x*x, axis=0)).tolist(), peak=abs(x).max(axis=0).tolist(), dc=x.mean(axis=0).tolist(),
                full_scale_share=float(np.mean(abs(x) >= 32767)),
                rms_per_second=[np.sqrt(np.mean(part*part, axis=0)).tolist() for part in (x[i:i+rate] for i in range(0, len(x), rate))],
                dominant_hz=float(freq[np.argmax(spectrum)]) if total else None,
                spectrum_power_share={f'{lo}-{hi}':float(spectrum[(freq>=lo)&(freq<hi)].sum()/total) if total else 0.0 for lo,hi in [(0,100),(100,1000),(1000,5000),(5000,12000),(12000,24001)]},
                adjacent_delta_rms=float(np.sqrt(np.mean(diff*diff))), adjacent_delta_peak=float(abs(diff).max()),
                # 512 here is OUTPUT-frame phase, not each voice's source phase.
                output_boundary_delta={str(period):dict(rms=float(np.sqrt(np.mean(diff[period-1::period]**2))),peak=float(abs(diff[period-1::period]).max())) for period in [512,1024]})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('wav', nargs='+')
    args = parser.parse_args()
    result = dict(waves=[audit(p) for p in args.wav])
    if len(args.wav) == 2:
        rate, a = read(args.wav[0]); other_rate, b = read(args.wav[1])
        assert rate == other_rate and a.shape == b.shape
        delta = b-a
        result['difference'] = dict(rms=float(np.sqrt(np.mean(delta**2))), peak=float(abs(delta).max()), changed_sample_share=float(np.mean(delta != 0)), relative_db=float(20*np.log10(np.sqrt(np.mean(delta**2))/np.sqrt(np.mean(a**2)))))
    print(json.dumps(result, indent=2))
