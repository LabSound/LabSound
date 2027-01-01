#!/usr/bin/env python3
"""Generate independent reference exports for LabSound cross-implementation tests.

References are computed with NumPy/math from W3C Web Audio / analytic formulas
and written as small checked-in CSV fixtures under tests/reference_data. The
test suite only reads the generated files (no Python/NumPy runtime dependency).

Regenerate with:
    python3 tests/tools/generate_reference_exports.py
"""
from pathlib import Path
import math
import numpy as np

OUT_DIR = Path(__file__).resolve().parent.parent / "reference_data"
SOURCE = "numpy-independent-analytic-w3c-reference"


def write_export(name, data, sample_rate, note=""):
    data = np.asarray(data, dtype=np.float64)
    if data.ndim == 1:
        data = data[:, None]
    frames, channels = data.shape
    lines = [
        "# LabSound reference export v1",
        f"# name: {name}",
        f"# source: {SOURCE}",
        "# generator: tests/tools/generate_reference_exports.py",
        f"# sample_rate: {sample_rate}",
        f"# channels: {channels}",
    ]
    if note:
        lines.append(f"# note: {note}")
    lines.append("frame," + ",".join(f"ch{c}" for c in range(channels)))
    for n in range(frames):
        values = ",".join(f"{data[n, c]:.12g}" for c in range(channels))
        lines.append(f"{n},{values}")
    path = OUT_DIR / f"{name}.csv"
    path.write_text("\n".join(lines) + "\n")
    print(f"wrote {path} ({frames} frames, {channels} channels)")


def ideal_oscillator(wave, freq_hz, amp, sample_rate, frames):
    """Ideal (non-band-limited) analytic waveform law used by LabSound."""
    phase = 0.0
    inc = 2.0 * math.pi * freq_hz / sample_rate
    out = np.zeros(frames, dtype=np.float64)
    for n in range(frames):
        if wave == "sine":
            y = math.sin(phase)
        elif wave == "square":
            y = 1.0 if phase < math.pi else -1.0
        elif wave == "sawtooth":
            y = 1.0 - phase / math.pi
        elif wave == "triangle":
            y = (-1.0 + 2.0 * phase / math.pi) if phase < math.pi else (3.0 - 2.0 * phase / math.pi)
        else:
            raise ValueError(wave)
        out[n] = amp * y
        phase += inc
        if phase > 2.0 * math.pi:
            phase -= 2.0 * math.pi
    return out


def biquad_coeffs(kind, freq, q, gain_db, sample_rate):
    # W3C Web Audio / WebKit biquad formulas (same family as the spec table).
    norm = freq / (sample_rate * 0.5)
    A = 10.0 ** (gain_db / 40.0)
    if kind == "lowpass":
        cutoff = max(0.0, min(norm, 1.0))
        resonance = max(0.0, q)
        g = 10.0 ** (0.05 * resonance)
        d = math.sqrt((4.0 - math.sqrt(16.0 - 16.0 / (g * g))) / 2.0)
        theta = math.pi * cutoff
        sn = 0.5 * d * math.sin(theta)
        beta = 0.5 * (1.0 - sn) / (1.0 + sn)
        gamma = (0.5 + beta) * math.cos(theta)
        alpha = 0.25 * (0.5 + beta - gamma)
        b0, b1, b2 = 2.0 * alpha, 4.0 * alpha, 2.0 * alpha
        a1, a2 = -2.0 * gamma, 2.0 * beta
        return b0, b1, b2, a1, a2
    if kind == "peaking":
        clamped = max(0.0, min(norm, 1.0))
        w0 = math.pi * clamped
        alpha = math.sin(w0) / (2.0 * max(q, 0.0))
        k = math.cos(w0)
        b0 = 1.0 + alpha * A
        b1 = -2.0 * k
        b2 = 1.0 - alpha * A
        a0 = 1.0 + alpha / A
        a1 = -2.0 * k / a0
        a2 = (1.0 - alpha / A) / a0
        return b0 / a0, b1 / a0, b2 / a0, a1, a2
    raise ValueError(kind)


def biquad_impulse(kind, freq, q, gain_db, sample_rate, frames):
    b0, b1, b2, a1, a2 = biquad_coeffs(kind, freq, q, gain_db, sample_rate)
    x1 = x2 = y1 = y2 = 0.0
    out = np.zeros(frames, dtype=np.float64)
    for n in range(frames):
        x = 1.0 if n == 0 else 0.0
        y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1 = x1, x
        y2, y1 = y1, y
        out[n] = y
    return out


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    frames = 256
    sr = 48000
    for wave in ("sine", "square", "sawtooth", "triangle"):
        write_export(
            f"osc_{wave}_440_48000",
            ideal_oscillator(wave, 440.0, 0.5, sr, frames),
            sr,
            "ideal analytic oscillator waveform law (non-band-limited)",
        )

    write_export(
        "gain_sine_1000_gain025_48000",
        0.5 * 0.25 * np.sin(2.0 * math.pi * 1000.0 * np.arange(frames) / sr),
        sr,
        "y = (0.5*sin(2*pi*1000*n/sr)) * 0.25",
    )

    write_export(
        "biquad_lowpass_3000_q2_48000",
        biquad_impulse("lowpass", 3000.0, 2.0, 0.0, sr, frames),
        sr,
        "W3C lowpass impulse response (3000 Hz, Q=2)",
    )
    write_export(
        "biquad_peaking_2000_q1p5_gain6_48000",
        biquad_impulse("peaking", 2000.0, 1.5, 6.0, sr, frames),
        sr,
        "W3C peaking impulse response (2000 Hz, Q=1.5, +6 dB)",
    )

    pan_frames = 64
    pan = -0.5
    level = 0.6
    rad = (pan * 0.5 + 0.5) * (math.pi * 0.5)
    mono_pan = np.column_stack([
        np.full(pan_frames, level * math.cos(rad)),
        np.full(pan_frames, level * math.sin(rad)),
    ])
    write_export("stereopanner_mono_pan_m0p5_48000", mono_pan, sr,
                 "W3C mono equal-power pan: 0.6 at pan=-0.5")

    left_in, right_in = 0.8, 0.2
    pan = 0.5
    gain_l = math.cos(pan * math.pi * 0.5)
    gain_r = math.sin(pan * math.pi * 0.5)
    stereo_pan = np.column_stack([
        np.full(pan_frames, left_in * gain_l),
        np.full(pan_frames, right_in + left_in * gain_r),
    ])
    write_export("stereopanner_stereo_pan_p0p5_48000", stereo_pan, sr,
                 "W3C stereo equal-power pan: L=0.8,R=0.2 at pan=+0.5")

    delay_frames = 256
    delay_out = np.zeros(delay_frames, dtype=np.float64)
    delay_out[100] = 0.5
    delay_out[101] = 0.5
    write_export("delay_impulse_100p5_48000", delay_out, sr,
                 "impulse at frame 0 through 100.5-frame linear-interpolated delay")

    dist = math.sqrt(2.0)
    inverse_gain = 1.0 / (1.0 + 1.0 * (dist - 1.0))
    panner_out = np.column_stack([
        np.zeros(pan_frames, dtype=np.float64),
        np.full(pan_frames, inverse_gain, dtype=np.float64),
    ])
    write_export("panner_inverse_x1_y1_48000", panner_out, sr,
                 "W3C/OpenAL inverse distance at (1,1,0): hard right * 1/sqrt(2)")

    inp_len = 64
    inp = np.array(
        [0.25 * math.sin(0.17 * n) + 0.1 * math.cos(0.03 * n) for n in range(inp_len)],
        dtype=np.float64,
    ).astype(np.float32).astype(np.float64)
    impulse = np.zeros(16, dtype=np.float64)
    impulse[:4] = [0.5, -0.25, 0.125, 0.0625]
    conv = np.convolve(inp, impulse)
    write_export("convolver_direct_48000", conv, sr,
                 "NumPy direct convolution of deterministic 64-frame input and 16-tap impulse")


if __name__ == "__main__":
    main()
