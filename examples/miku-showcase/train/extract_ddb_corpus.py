#!/usr/bin/env python3
"""Step 1 — Route B v3b Glottal-Tilt-Gated + Phoneme-Stratified + Conversational-F0 Corpus Extractor.

Reads a user's locally installed, legitimately licensed VOCALOID4 Hatsune Miku V4X `.ddb` voicebanks
(Original_EVEC + Solid_EVEC) without bundling any copyrighted audio, filters out dark/breathy chest
takes via glottal spectral tilt gating, stratifies across K=24 MFCC phoneme clusters so `/u/ /o/ /N/`
retain balanced representation, importance-samples F0 to Miku's bright conversational register, and
writes 48 kHz mono PCM16 training clips.
"""

from __future__ import annotations

import argparse
import hashlib
import math
import mmap
import pathlib
import random
import struct

import faiss
import librosa
import numpy as np
import soundfile as sf
from scipy import signal

from rvc_common import DEFAULT_WORK_DIR

_MEL_FB = librosa.filters.mel(sr=44100, n_fft=4096, n_mels=40, fmin=80.0, fmax=8000.0).astype(np.float64)
_K_IDX = np.arange(1, 13)[:, None]
_N_IDX = np.arange(40)[None, :]
_DCT_MAT = np.cos(np.pi / 40.0 * (_N_IDX + 0.5) * _K_IDX).astype(np.float64)
_FREQS = np.fft.rfftfreq(4096, 1.0 / 44100.0)
_M_ALL = (_FREQS >= 80.0) & (_FREQS <= 10000.0)
_M_LOW = (_FREQS >= 80.0) & (_FREQS < 500.0)
_M_HI = (_FREQS >= 1000.0) & (_FREQS <= 5000.0)
_M_PRES = (_FREQS >= 2000.0) & (_FREQS <= 5000.0)
_HANN_CACHE: dict[int, np.ndarray] = {}


def discover_ddb(voicelib_dir: pathlib.Path, keyword: str) -> pathlib.Path | None:
    if not voicelib_dir.is_dir():
        return None
    kw = keyword.lower()
    for p in voicelib_dir.rglob("*.ddb"):
        stem = p.stem.lower()
        if "miku" in stem and kw in stem and "english" not in stem:
            return p
    return None


def trim_silence(x: np.ndarray, sr: int = 44100, thresh: float = 0.006, pad_ms: float = 12.0) -> np.ndarray:
    hop = int(0.005 * sr)
    n_fr = len(x) // hop
    if n_fr <= 2:
        return x
    rms = np.array([np.sqrt(np.mean(x[i * hop : (i + 1) * hop] ** 2)) for i in range(n_fr)])
    active = np.where(rms > thresh)[0]
    if len(active) == 0:
        return np.array([], dtype=np.float32)
    pad = int(pad_ms * 0.001 * sr)
    s0 = max(0, int(active[0] * hop) - pad)
    s1 = min(len(x), int((active[-1] + 1) * hop) + pad)
    return x[s0:s1]


def analyze_unit(x: np.ndarray, sr: int = 44100) -> dict | None:
    n = len(x)
    win_n = min(n, 4096)
    s0 = max(0, (n - win_n) // 2)
    seg = x[s0 : s0 + win_n]
    seg = seg - np.mean(seg)
    if np.sqrt(np.mean(seg * seg)) < 0.015:
        return None

    nfft = 4096
    win = _HANN_CACHE.get(len(seg))
    if win is None:
        win = np.hanning(len(seg)).astype(np.float32)
        _HANN_CACHE[len(seg)] = win
    mag2 = np.abs(np.fft.rfft(seg * win, n=nfft)) ** 2
    tot = float(np.sum(mag2[_M_ALL]) + 1e-12)
    centroid = float(np.sum(_FREQS[_M_ALL] * mag2[_M_ALL]) / tot)
    e_low = float(np.sum(mag2[_M_LOW]))
    e_hi = float(np.sum(mag2[_M_HI]))
    e_pres = float(np.sum(mag2[_M_PRES]))
    f_low = e_low / tot
    r_glottal = e_hi / (e_low + 1e-12)
    f_pres = e_pres / tot

    mel_e = np.log(np.maximum(_MEL_FB @ mag2, 1e-10))
    mfcc = (_DCT_MAT @ mel_e).astype(np.float32)

    ac = np.fft.irfft(np.abs(np.fft.rfft(seg, n=2 * nfft)) ** 2)[:win_n]
    ac0 = float(ac[0] + 1e-12)
    lag_min = int(sr / 750.0)
    lag_max = min(win_n - 1, int(sr / 150.0))
    if lag_max <= lag_min + 2:
        f0 = 0.0
    else:
        sub = ac[lag_min:lag_max] / ac0
        pk_i = int(np.argmax(sub))
        f0 = 0.0 if sub[pk_i] < 0.35 else (sr / float(lag_min + pk_i))

    return {
        "x": x,
        "f0": f0,
        "cent": centroid,
        "f_low": f_low,
        "r_glottal": r_glottal,
        "f_pres": f_pres,
        "mfcc": mfcc,
    }


def scan_ddb_bright_gated(ddb_path: pathlib.Path, tag: str) -> tuple[list[dict], list[dict]]:
    """Scan all units; separate glottally-bright voiced units + crisp unvoiced consonants."""
    all_valid: list[dict] = []
    bright_units: list[dict] = []
    seen: set[str] = set()
    total_scanned = 0
    with ddb_path.open("rb") as f:
        mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        size = len(mm)
        pos = 0
        while True:
            idx = mm.find(b"SND ", pos)
            if idx < 0 or idx + 18 > size:
                break
            chunk_len, chunk_fs = struct.unpack_from("<II", mm, idx + 4)
            if chunk_fs == 44100 and 4400 <= chunk_len <= 400000 and idx + chunk_len <= size:
                total_scanned += 1
                pcm_bytes = mm[idx + 18 : idx + chunk_len]
                if len(pcm_bytes) & 1:
                    pcm_bytes = pcm_bytes[:-1]
                x = np.frombuffer(pcm_bytes, dtype="<i2").astype(np.float32) / 32768.0
                x = trim_silence(x, 44100, thresh=0.006, pad_ms=12.0)
                dur = len(x) / 44100.0
                if 0.12 <= dur <= 2.2:
                    rms = float(np.sqrt(np.mean(x * x) + 1e-12))
                    peak = float(np.max(np.abs(x)))
                    if 0.02 <= rms <= 0.45 and peak < 0.995:
                        h = hashlib.md5(x[::16].tobytes()).hexdigest()
                        if h not in seen:
                            seen.add(h)
                            info = analyze_unit(x, 44100)
                            if info is None:
                                pos = idx + chunk_len
                                continue
                            info["tag"] = tag
                            all_valid.append(info)
                            is_bright_voiced = (
                                info["f0"] >= 285.0
                                and info["f_low"] <= 0.42
                                and info["cent"] >= 720.0
                            )
                            is_crisp_cons = (info["f0"] == 0.0 and info["cent"] >= 2000.0 and dur <= 0.38)
                            if is_bright_voiced or is_crisp_cons:
                                bright_units.append(info)
                pos = idx + chunk_len
            else:
                pos = idx + 4
        mm.close()
    print(f"[{tag:5s}] scanned={total_scanned:5d} -> valid={len(all_valid):5d} -> glottal-bright={len(bright_units):4d}")
    return all_valid, bright_units


def compute_v3b_weights(units: list[dict], orig_share: float = 0.65) -> np.ndarray:
    """Stratified + Target-F0 + Glottal-Brilliance importance sampling over clean bright units."""
    n = len(units)
    f0s = np.array([u["f0"] for u in units], dtype=np.float64)
    cents = np.array([u["cent"] for u in units], dtype=np.float64)
    f_lows = np.array([u["f_low"] for u in units], dtype=np.float64)
    r_glots = np.array([u["r_glottal"] for u in units], dtype=np.float64)
    f_pres = np.array([u["f_pres"] for u in units], dtype=np.float64)
    tags = np.array([1 if u["tag"] == "orig" else 0 for u in units], dtype=np.int32)
    mfccs = np.stack([u["mfcc"] for u in units], axis=0).astype(np.float32)

    mu = mfccs.mean(axis=0, keepdims=True)
    sd = mfccs.std(axis=0, keepdims=True) + 1e-6
    mfccs_z = np.ascontiguousarray((mfccs - mu) / sd, dtype=np.float32)

    k_clusters = 24
    km = faiss.Kmeans(mfccs_z.shape[1], k_clusters, niter=25, verbose=False, seed=42)
    km.train(mfccs_z)
    _, assign = km.index.search(mfccs_z, 1)
    cids = assign[:, 0]

    cluster_sizes = np.bincount(cids, minlength=k_clusters).astype(np.float64)
    mean_sz = float(np.mean(cluster_sizes[cluster_sizes > 0]))

    w_balance = np.ones(n, dtype=np.float64)
    w_within = np.ones(n, dtype=np.float64)
    for k in range(k_clusters):
        idx = np.where(cids == k)[0]
        if len(idx) == 0:
            continue
        w_balance[idx] = float(np.clip((mean_sz / len(idx)) ** 0.25, 0.80, 1.35))
        s_k = np.log(np.maximum(cents[idx], 200.0)) + 0.45 * np.log(np.maximum(f_pres[idx], 1e-3))
        med_s = float(np.median(s_k))
        std_s = max(0.15, float(np.std(s_k)))
        z_s = (s_k - med_s) / std_s
        w_within[idx] = 0.35 + 0.65 / (1.0 + np.exp(-1.2 * z_s))

    w_pres = np.clip((f_pres / 0.10) ** 0.40, 0.55, 1.85)
    w_body = np.exp(-0.5 * ((f_lows - 0.17) / 0.16) ** 2)
    w_tilt = w_pres * w_body

    voiced = f0s > 60.0
    st = np.zeros(n, dtype=np.float64)
    st[voiced] = 12.0 * np.log2(f0s[voiced] / 380.0)

    def gauss(x, m, s):
        return np.exp(-0.5 * ((x - m) / s) ** 2) / (s * math.sqrt(2.0 * math.pi))

    st_low = 12.0 * math.log2(308.0 / 380.0)
    st_hi = 12.0 * math.log2(475.0 / 380.0)
    p_target = np.zeros(n, dtype=np.float64)
    p_target[voiced] = (
        0.76 * gauss(st[voiced], 0.0, 1.9)
        + 0.11 * gauss(st[voiced], st_low, 1.1)
        + 0.13 * gauss(st[voiced], st_hi, 1.5)
    )

    grid = np.linspace(-8.0, 12.0, 201)
    st_v = st[voiced]
    bw = 0.85
    kde_grid = np.mean(np.exp(-0.5 * ((grid[:, None] - st_v[None, :]) / bw) ** 2), axis=1) / (bw * math.sqrt(2.0 * math.pi))
    p_emp = np.interp(st, grid, kde_grid)

    w_f0 = np.ones(n, dtype=np.float64)
    w_f0[voiced] = np.clip(p_target[voiced] / (p_emp[voiced] + 1e-4), 0.06, 4.0)
    w_f0[~voiced] = 2.0

    w = w_f0 * w_balance * w_within * w_tilt
    m_orig = tags == 1
    m_solid = tags == 0
    if np.any(m_orig) and np.any(m_solid):
        w[m_orig] = w[m_orig] / (np.sum(w[m_orig]) + 1e-12) * orig_share
        w[m_solid] = w[m_solid] / (np.sum(w[m_solid]) + 1e-12) * (1.0 - orig_share)
    w /= np.sum(w)

    v2_mask = (f0s >= 315.0) & (cents >= 920.0)
    low_c_mask = cents < 920.0
    print("\n=== V3B GLOTTAL-TILT-GATED STRATIFIED AUDIT ===")
    print(f"  Bright-gated units: {n} | Units with Cent<920Hz (/u/o/N/) recovered: {low_c_mask.sum()} (mass={w[low_c_mask].sum()*100:.1f}%)")
    for lo, hi in [(275, 315), (315, 360), (360, 420), (420, 480), (480, 750)]:
        m = (f0s >= lo) & (f0s < hi)
        v2p = m[v2_mask].mean() * 100 if np.any(v2_mask) else 0.0
        print(f"  F0 [{lo:3d},{hi:3d}) Hz: hard-gate={v2p:5.1f}% | v3b-dist={w[m].sum()*100:5.1f}%")
    print(
        f"  Expected sampled: F0 mean={np.sum(w[voiced]*f0s[voiced])/np.sum(w[voiced]):.1f} Hz | "
        f"<0.5k frac={np.sum(w*f_lows)*100:.1f}% | R_glottal(1-5k/<0.5k)={np.sum(w*r_glots):.2f} | "
        f"Cent mean={np.sum(w*cents):.0f} Hz"
    )
    return w


def overlap_concat(segs: list[np.ndarray], ov_samples: int) -> np.ndarray:
    out = segs[0].copy()
    for s in segs[1:]:
        o = min(ov_samples, len(out) // 3, len(s) // 3)
        if o > 16:
            w = 0.5 * (1.0 - np.cos(np.pi * np.arange(o, dtype=np.float32) / o))
            out[-o:] = out[-o:] * (1.0 - w) + s[:o] * w
            out = np.concatenate([out, s[o:]])
        else:
            out = np.concatenate([out, s])
    return out


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Extract glottal-tilt-gated v3b 48 kHz corpus from licensed Miku V4X .ddb")
    ap.add_argument("--work-dir", type=pathlib.Path, default=DEFAULT_WORK_DIR)
    ap.add_argument("--voicelib-dir", type=pathlib.Path, default=pathlib.Path(r"C:\Program Files (x86)\Common Files\VOCALOID4\voicelib"))
    ap.add_argument("--orig-ddb", type=pathlib.Path, default=None, help="Explicit path to MIKU_V4X_Original_EVEC.ddb")
    ap.add_argument("--solid-ddb", type=pathlib.Path, default=None, help="Explicit path to MIKU_V4X_Solid_EVEC.ddb (optional)")
    ap.add_argument("--out-dir", type=pathlib.Path, default=None, help="Default: <work-dir>/dataset_v3b/wavs_48k")
    ap.add_argument("--orig-share", type=float, default=0.65, help="Original vs Solid probability mass (default 0.65)")
    ap.add_argument("--num-clips", type=int, default=260, help="Number of 4-5s 48 kHz training clips")
    ap.add_argument("--seed", type=int, default=202604)
    return ap.parse_args()


def main() -> None:
    args = parse_args()
    out_dir = args.out_dir or (args.work_dir / "dataset_v3b" / "wavs_48k")
    out_dir.mkdir(parents=True, exist_ok=True)

    orig_ddb = args.orig_ddb or discover_ddb(args.voicelib_dir, "original")
    solid_ddb = args.solid_ddb or discover_ddb(args.voicelib_dir, "solid")
    if orig_ddb is None or not orig_ddb.is_file():
        raise FileNotFoundError(f"MIKU_V4X_Original_EVEC.ddb not found under {args.voicelib_dir}. Pass --orig-ddb explicitly.")

    _, orig_b = scan_ddb_bright_gated(orig_ddb, "orig")
    pool = list(orig_b)
    if solid_ddb is not None and solid_ddb.is_file() and args.orig_share < 0.999:
        _, solid_b = scan_ddb_bright_gated(solid_ddb, "solid")
        pool.extend(solid_b)

    probs = compute_v3b_weights(pool, orig_share=args.orig_share)

    np_rng = np.random.default_rng(args.seed)
    py_rng = random.Random(args.seed)

    n_draws = max(args.num_clips * 18, 4800)
    counts = np.zeros(len(pool), dtype=np.int32)
    sampled_idx: list[int] = []
    cur_p = probs.copy()
    while len(sampled_idx) < n_draws:
        batch = np_rng.choice(len(pool), size=min(512, n_draws - len(sampled_idx)), replace=True, p=cur_p)
        for bi in batch:
            if counts[bi] < 6:
                counts[bi] += 1
                sampled_idx.append(int(bi))
                if counts[bi] >= 6:
                    cur_p[bi] = 0.0
        s = cur_p.sum()
        if s <= 0:
            break
        cur_p /= s

    for old in out_dir.glob("*.wav"):
        old.unlink()

    clips: list[float] = []
    idx_u = 0
    ov_tight = int(0.014 * 44100)

    for c_i in range(args.num_clips):
        is_fast = (c_i % 2 == 0)
        segs: list[np.ndarray] = []
        tot_len = 0
        target_len = int(py_rng.uniform(4.0, 5.0) * 44100)
        while tot_len < target_len:
            u = pool[sampled_idx[idx_u % len(sampled_idx)]]["x"]
            idx_u += 1
            if is_fast:
                max_s = int(py_rng.uniform(0.095, 0.195) * 44100)
                if len(u) > max_s:
                    s0 = 0 if py_rng.random() < 0.7 else py_rng.randint(0, len(u) - max_s)
                    seg = u[s0 : s0 + max_s].copy()
                else:
                    seg = u.copy()
                rms = float(np.sqrt(np.mean(seg * seg) + 1e-12))
                seg = seg * float(np.clip(0.14 / rms, 0.5, 2.0))
                segs.append(seg)
                tot_len += len(seg)
            else:
                seg = u[: min(len(u), int(0.55 * 44100))].copy()
                fade = min(len(seg) // 6, int(0.005 * 44100))
                if fade > 8:
                    w = 0.5 * (1.0 - np.cos(np.pi * np.arange(fade, dtype=np.float32) / fade))
                    seg[:fade] *= w
                    seg[-fade:] *= w[::-1]
                rms = float(np.sqrt(np.mean(seg * seg) + 1e-12))
                seg = seg * float(np.clip(0.14 / rms, 0.5, 2.0))
                segs.append(seg)
                if py_rng.random() < 0.25:
                    segs.append(np.zeros(int(py_rng.uniform(0.020, 0.045) * 44100), dtype=np.float32))
                tot_len += len(seg)

        c44 = overlap_concat(segs, ov_tight if is_fast else int(0.006 * 44100))
        c48 = signal.resample_poly(c44, 160, 147).astype(np.float32)
        pk = float(np.max(np.abs(c48)) + 1e-8)
        if pk > 0.89:
            c48 = c48 * (0.89 / pk)
        sf.write(str(out_dir / f"miku_v4x_v3b_{c_i:04d}.wav"), c48, 48000, subtype="PCM_16")
        clips.append(len(c48) / 48000.0)

    sample_n = min(40, len(clips))
    sample_w = np.concatenate([sf.read(str(out_dir / f"miku_v4x_v3b_{i:04d}.wav"), dtype="float32")[0] for i in range(sample_n)])
    w24 = librosa.resample(sample_w, orig_sr=48000, target_sr=24000)
    S = np.abs(librosa.stft(w24, n_fft=2048, hop_length=240)) ** 2
    fr = librosa.fft_frequencies(sr=24000, n_fft=2048)
    psd = np.mean(S, axis=1) + 1e-12
    tot = psd.sum()
    b0 = psd[(fr >= 80) & (fr < 500)].sum() / tot * 100
    b1 = psd[(fr >= 500) & (fr < 1000)].sum() / tot * 100
    b2 = psd[(fr >= 1000) & (fr < 2000)].sum() / tot * 100
    b3 = psd[(fr >= 2000) & (fr < 3500)].sum() / tot * 100
    b4 = psd[(fr >= 3500) & (fr < 5000)].sum() / tot * 100
    cent = (fr * psd).sum() / tot
    ratio = psd[(fr >= 1000) & (fr <= 5000)].sum() / (psd[(fr >= 80) & (fr < 500)].sum() + 1e-12)
    print(
        f"\n[ACTUAL CORPUS SPECTRUM] <0.5k:{b0:4.1f}% 0.5-1k:{b1:4.1f}% 1-2k:{b2:4.1f}% "
        f"2-3.5k:{b3:4.1f}% 3.5-5k:{b4:4.1f}% | Cent:{cent:4.0f}Hz | (1-5k/<0.5k)={ratio:.2f}"
    )
    print(f"[DONE] Wrote {len(clips)} clips ({sum(clips) / 60.0:.2f} min) to {out_dir}")


if __name__ == "__main__":
    main()
