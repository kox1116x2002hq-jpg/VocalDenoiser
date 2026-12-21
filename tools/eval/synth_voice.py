"""Deterministic synthetic vocal used as a clean reference in the evaluation.

It is NOT a real voice: a glottal pulse train with vibrato and glides through vowel formants,
plus breath noise and fricative / plosive bursts. It only stands in until real dry vocal
recordings are available, so that the evaluation can measure what each module does to a
voice-like signal.
"""
import numpy as np

VOWELS = {  # F1, F2, F3 (Hz) and bandwidths
    "a": ((800, 80), (1200, 90), (2500, 120)),
    "i": ((300, 60), (2300, 100), (3000, 120)),
    "u": ((350, 60), (800, 80), (2400, 120)),
    "e": ((500, 70), (1800, 100), (2600, 120)),
    "o": ((500, 70), (900, 80), (2500, 120)),
}


def _resonator(x, f, bw, sr):
    r = np.exp(-np.pi * bw / sr)
    c = 2 * r * np.cos(2 * np.pi * f / sr)
    y = np.zeros_like(x)
    y1 = y2 = 0.0
    g = 1 - r
    for i in range(len(x)):
        v = g * x[i] + c * y1 - r * r * y2
        y[i] = v
        y2, y1 = y1, v
    return y


def synth_voice(sr=48000, seconds=6.0, seed=7, rms_dbfs=-20.0):
    rng = np.random.default_rng(seed)
    n = int(sr * seconds)
    t = np.arange(n) / sr

    # Phrase: notes (f0 in Hz, start, end, vowel) with gaps between them.
    notes = [(220, 0.20, 1.10, "a"), (247, 1.25, 2.05, "e"), (330, 2.20, 3.30, "i"),
             (294, 3.45, 4.40, "o"), (196, 4.55, 5.70, "u")]
    out = np.zeros(n)
    for f0, a, b, v in notes:
        i0, i1 = int(a * sr), int(b * sr)
        m = i1 - i0
        tt = np.arange(m) / sr
        f = f0 * (1 + 0.012 * np.sin(2 * np.pi * 5.5 * tt) * np.clip(tt / 0.3, 0, 1))
        f *= 1 + 0.03 * np.exp(-tt / 0.05) * -1          # small scoop into the note
        phase = np.cumsum(f) / sr
        frac = phase % 1.0
        # Rosenberg-like glottal pulse derivative approximated by a skewed sawtooth.
        pulse = np.where(frac < 0.6, np.sin(np.pi * frac / 0.6) ** 2, 0.0)
        src = np.diff(np.concatenate([[0.0], pulse]))
        src += 0.02 * rng.standard_normal(m)               # breathiness
        y = np.zeros(m)
        for (fc, bw) in VOWELS[v]:
            y += _resonator(src, fc, bw, sr)
        env = np.clip(tt / 0.04, 0, 1) * np.clip((m / sr - tt) / 0.08, 0, 1)
        out[i0:i1] += y * env

    # Fricative "s" (4-9 kHz noise) and a plosive "p" (low burst) between notes.
    def band_noise(m, lo, hi):
        spec = np.fft.rfft(rng.standard_normal(m))
        fr = np.fft.rfftfreq(m, 1 / sr)
        spec[(fr < lo) | (fr > hi)] = 0
        return np.fft.irfft(spec, m)

    for at, dur in [(1.12, 0.12), (3.31, 0.13)]:
        i0, m = int(at * sr), int(dur * sr)
        s = band_noise(m, 4000, 9000) * np.hanning(m)
        out[i0:i0 + m] += 0.25 * s / (np.std(s) + 1e-12) * np.std(out[out != 0])
    for at in [2.12, 4.47]:
        i0, m = int(at * sr), int(0.03 * sr)
        b = band_noise(m, 50, 400) * np.exp(-np.arange(m) / (0.008 * sr))
        out[i0:i0 + m] += 0.8 * b / (np.abs(b).max() + 1e-12) * np.abs(out).max()

    out *= 10 ** (rms_dbfs / 20) / np.sqrt(np.mean(out ** 2))
    return out.astype(np.float32)
