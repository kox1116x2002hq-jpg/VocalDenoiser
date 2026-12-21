"""Objective evaluation of the vocal denoiser on the 19 noise materials.

usage: python3 -I run_eval.py VD_PROCESS NOISE_DIR OUT_DIR [REAL_WAV ...]

For each noise in scope, three runs of the same preset are made with vd_process:
  noise alone  -> how much of the noise is removed (dB, lower is better)
  voice alone  -> how much the voice is changed (largest 1/3-octave band change, dB)
  voice+noise  -> spectral SNR against the clean voice, before and after (dB, higher is better)
The voice is the synthetic stand-in from synth_voice.py (see its docstring).
"""
import json
import os
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from synth_voice import synth_voice  # noqa: E402
from wavio import read_wav, write_wav  # noqa: E402

BASE = ["lowCutOn=0", "plosiveAmountDb=0"]   # start from "everything off"
PRESETS = {
    "02": ("ポップ", ["lowCutOn=1", "lowCutHz=80", "plosiveAmountDb=9"]),
    "03": ("クリック", ["declickOn=1", "clickMode=click"]),
    "04": ("レコードのプチプチ", ["declickOn=1", "clickMode=crackle", "denoiseOn=1"]),
    "05": ("ヒス", ["denoiseOn=1"]),
    "06": ("ハム50Hz", ["humOn=1", "humBase=auto"]),
    "07": ("ハム60Hz", ["humOn=1", "humBase=auto"]),
    "08": ("ジー音", ["humOn=1", "humBase=manual", "humManualHz=100", "humHarmonics=40", "humTaper=0.3"]),
    "09": ("ガリ(参考)", ["denoiseOn=1", "declickOn=1", "clickMode=mouth"]),
    "10": ("リップ", ["declickOn=1", "clickMode=mouth"]),
    "11": ("風", ["lowCutOn=1", "lowCutHz=80", "plosiveAmountDb=12"]),
    "12": ("ハウリング", ["feedbackOn=1"]),
    "13": ("ラジオ", ["feedbackOn=1", "feedbackTracking=1", "denoiseOn=1"]),
    "17": ("ホワイト", ["denoiseOn=1"]),
    "18": ("ピンク", ["denoiseOn=1"]),
    "19": ("ブラウン", ["denoiseOn=1"]),
}
OUT_OF_SCOPE = {"14": "音切れ", "15": "グリッチ", "16": "ビットクラッシュ"}

THIRD_OCT = [100 * 2 ** (k / 3) for k in range(0, 21)]   # 100 Hz .. 10 kHz


def run(vd, x, sr, args, tmp):
    write_wav(tmp + "_in.wav", x, sr)
    res = subprocess.run([vd, tmp + "_in.wav", tmp + "_out.wav", *BASE, *args],
                         capture_output=True, text=True, check=True)
    y, _ = read_wav(tmp + "_out.wav")
    info = dict(kv.split("=") for kv in res.stdout.split())
    return y, info


def power(x):
    return float(np.mean(np.asarray(x, np.float64) ** 2)) + 1e-20


def _stft_mag(x, n=1024, hop=256):
    w = np.hanning(n)
    frames = [np.abs(np.fft.rfft(w * x[i:i + n])) for i in range(0, len(x) - n, hop)]
    return np.array(frames)


def spectral_snr(ref, est):
    """Phase-insensitive SNR of STFT magnitudes (dB). Unlike SI-SDR it does not punish the
    phase shift of minimum-phase filters (low cut, notches), only audible magnitude errors."""
    R, E = _stft_mag(ref), _stft_mag(est)
    return 10 * np.log10(np.sum(R ** 2) / (np.sum((E - R) ** 2) + 1e-20))


def band_levels(x, sr):
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    f = np.fft.rfftfreq(len(x), 1 / sr)
    return np.array([spec[(f >= c / 2 ** (1 / 6)) & (f < c * 2 ** (1 / 6))].sum() + 1e-20 for c in THIRD_OCT])


def voice_change(v_in, v_out, sr):
    a, b = band_levels(v_in, sr), band_levels(v_out, sr)
    keep = a > a.max() * 1e-4                      # bands within 40 dB of the strongest
    d = 10 * np.log10(b[keep] / a[keep])
    return float(np.max(np.abs(d))), float(np.median(d))


def clip_distortion(x, sr):
    """Energy at 600-1100 Hz (clipping products) relative to the chord band 200-350 Hz."""
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    f = np.fft.rfftfreq(len(x), 1 / sr)
    return 10 * np.log10(spec[(f > 600) & (f < 1100)].sum() / spec[(f > 200) & (f < 350)].sum())


def main():
    vd, noise_dir, out_dir = sys.argv[1:4]
    reals = sys.argv[4:]
    os.makedirs(out_dir, exist_ok=True)
    tmp = os.path.join(out_dir, "_tmp")
    files = {f[:2]: os.path.join(noise_dir, f) for f in sorted(os.listdir(noise_dir)) if f.endswith(".wav")}
    rows = []

    # 01 clip: a damaged signal, evaluated on its own.
    if "01" in files:
        x, sr = read_wav(files["01"])
        y, info = run(vd, x[0], sr, ["declipOn=1", "declipHeadroomDb=-6"], tmp)
        write_wav(os.path.join(out_dir, "01_declip.wav"), y, sr)
        n = len(x[0]) // 6
        segs = [(clip_distortion(x[0][k * n:(k + 1) * n], sr), clip_distortion(y[0][k * n:(k + 1) * n], sr)) for k in range(6)]
        rows.append({"id": "01", "name": "クリップ", "type": "declip", "info": info,
                     "distortion_by_second": [[round(a, 1), round(b, 1)] for a, b in segs]})

    voice = synth_voice()
    sr = 48000
    write_wav(os.path.join(out_dir, "voice_clean.wav"), voice, sr)

    for nid, (name, args) in PRESETS.items():
        if nid not in files:
            continue
        nz, nsr = read_wav(files[nid])
        nz = nz[0][:len(voice)]
        mix = voice[:len(nz)] + nz
        n_out, info = run(vd, nz, nsr, args, tmp)
        v_out, _ = run(vd, voice[:len(nz)], nsr, args, tmp)
        m_out, _ = run(vd, mix, nsr, args, tmp)
        write_wav(os.path.join(out_dir, f"{nid}_mix.wav"), mix, nsr)
        write_wav(os.path.join(out_dir, f"{nid}_processed.wav"), m_out, nsr)
        vmax, vmed = voice_change(voice[:len(nz)], v_out[0], nsr)
        rows.append({
            "id": nid, "name": name, "preset": " ".join(args), "info": info,
            "noise_reduction_db": round(10 * np.log10(power(n_out[0]) / power(nz)), 1),
            "snr_in": round(spectral_snr(voice[:len(nz)], mix), 1),
            "snr_out": round(spectral_snr(voice[:len(nz)], m_out[0]), 1),
            "voice_band_change_max_db": round(vmax, 1),
            "voice_band_change_median_db": round(vmed, 2),
        })

    real_rows = []
    for path in reals:
        x, rsr = read_wav(path)
        base = os.path.splitext(os.path.basename(path))[0]
        for label, args in [("denoise", ["denoiseOn=1"]),
                            ("feedback_tracking", ["feedbackOn=1", "feedbackTracking=1"]),
                            ("declick_mouth", ["declickOn=1", "clickMode=mouth"]),
                            ("vocal_default", ["lowCutOn=1", "plosiveAmountDb=9", "declickOn=1", "denoiseOn=1"])]:
            y, info = run(vd, x[:2], rsr, args, tmp)
            write_wav(os.path.join(out_dir, f"{base}_{label}.wav"), y, rsr)
            bands = {}
            for lo, hi in [(20, 250), (250, 2000), (2000, 8000), (8000, 20000)]:
                fx = np.fft.rfftfreq(x.shape[1], 1 / rsr)
                sx = np.abs(np.fft.rfft(x[0])) ** 2
                sy = np.abs(np.fft.rfft(y[0])) ** 2
                sel = (fx >= lo) & (fx < hi)
                bands[f"{lo}-{hi}Hz"] = round(10 * np.log10((sy[sel].sum() + 1e-20) / (sx[sel].sum() + 1e-20)), 1)
            real_rows.append({"file": base, "preset": label, "info": info,
                              "total_change_db": round(10 * np.log10(power(y[0]) / power(x[0])), 1), "band_change_db": bands})

    for f in ("_tmp_in.wav", "_tmp_out.wav"):
        p = os.path.join(out_dir, f)
        if os.path.exists(p):
            os.remove(p)
    json.dump({"materials": rows, "real": real_rows, "out_of_scope": OUT_OF_SCOPE},
              open(os.path.join(out_dir, "results.json"), "w"), ensure_ascii=False, indent=1)
    print(json.dumps({"materials": rows, "real": real_rows}, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
