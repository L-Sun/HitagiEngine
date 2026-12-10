#!/usr/bin/env python3
"""Shared utilities for HitagiEngine miku-showcase RVC v2 48 kHz training, export, and audit.

Matches the exact runtime contract of `examples/miku-showcase/tts/neural_vc.cpp`:
  - Sample rate: 48 kHz (10 ms hop = 480 samples, 100 Hz F0/feature grid)
  - Features: ContentVec-768 (50 Hz -> 2x nearest upsample) + 2048-centroid float16 MKCB codebook
  - Pitch: RMVPE 100 Hz F0 shifted to Miku bright conversational median (355 Hz)
  - Post-process: 2.6 kHz +3.5 dB Q=1.0 peaking biquad + Active RMS 0.172 + tanh soft limiter
"""

from __future__ import annotations

import math
import os
import pathlib
import struct
import sys
import time
from typing import Any

import numpy as np
import soundfile as sf
import torch
import torch.nn as nn
from torch.utils.data import Dataset

# Standard RVC v2 48 kHz hyperparameters (exact match to lj1995/VoiceConversionWebUI f0G48k / f0D48k)
SR = 48000
FILTER_LEN = 2048
HOP_LEN = 480        # 10 ms @ 48 kHz (100 Hz)
WIN_LEN = 2048
N_MEL = 128
MEL_FMIN = 0.0
MEL_FMAX = None
SEGMENT_SIZE = 17280  # 36 frames * 480 = 360 ms
SPEC_CHANNELS = FILTER_LEN // 2 + 1  # 1025

F0_MIN = 50.0
F0_MAX = 1100.0
F0_MEL_MIN = 1127.0 * math.log(1.0 + F0_MIN / 700.0)
F0_MEL_MAX = 1127.0 * math.log(1.0 + F0_MAX / 700.0)

DEFAULT_WORK_DIR = pathlib.Path(os.environ.get("MIKU_TRAIN_ROOT", r"F:\workspace\miku-vc-train"))
DEFAULT_DEPLOY_DIR = pathlib.Path(os.environ.get("MIKU_MODEL_DIR", r"F:\workspace\miku-v4x-tts\models\miku_rvc_v4x"))


def configure_hf_cache(work_dir: pathlib.Path) -> pathlib.Path:
    hf_cache = work_dir / "hf_cache"
    hf_cache.mkdir(parents=True, exist_ok=True)
    os.environ.setdefault("HF_HOME", str(hf_cache))
    os.environ.setdefault("HF_HUB_CACHE", str(hf_cache))
    return hf_cache


def f0_to_coarse(f0: np.ndarray) -> np.ndarray:
    f0_mel = 1127.0 * np.log(1.0 + f0 / 700.0)
    f0_mel[f0_mel > 0] = (f0_mel[f0_mel > 0] - F0_MEL_MIN) * 254.0 / (F0_MEL_MAX - F0_MEL_MIN) + 1.0
    f0_mel[f0_mel <= 1.0] = 1.0
    f0_mel[f0_mel > 255.0] = 255.0
    return np.rint(f0_mel).astype(np.int64)


class ContentVec768(nn.Module):
    """HuggingFace lengyue233/content-vec-best wrapper matching RVC v2 768-d features."""

    def __init__(self, model_dir: str):
        super().__init__()
        from transformers import HubertModel

        self.hubert = HubertModel.from_pretrained(model_dir)
        self.hubert.eval()

    @torch.no_grad()
    def forward(self, wav_16k: torch.Tensor) -> torch.Tensor:
        # wav_16k: [B, T] -> [B, T_50hz, 768]
        out = self.hubert(wav_16k, output_hidden_states=False)
        return out.last_hidden_state


def load_rvc_modules(work_dir: pathlib.Path):
    """Patch relative imports in fetched RVC v2 files if needed and import cleanly."""
    rvc_dir = work_dir / "rvc_src"
    if not rvc_dir.is_dir():
        raise FileNotFoundError(
            f"RVC architecture directory not found at {rvc_dir}. Run setup_env.ps1 -WorkDir \"{work_dir}\" first."
        )
    if str(rvc_dir) not in sys.path:
        sys.path.insert(0, str(rvc_dir))

    for fn in ["models.py", "modules.py", "attentions.py", "commons.py", "losses.py", "mel_processing.py", "rmvpe.py"]:
        p = rvc_dir / fn
        if not p.is_file():
            continue
        txt = p.read_text(encoding="utf-8", errors="replace")
        patched = txt.replace("from infer.lib.infer_pack import ", "import ")
        patched = patched.replace("from infer.lib.infer_pack.", "from ")
        patched = patched.replace("from infer.module import ", "import ")
        patched = patched.replace("from infer.module.", "from ")
        patched = patched.replace("from infer.modules.train import ", "import ")
        patched = patched.replace("from infer.lib.rmvpe import ", "from rmvpe import ")
        if patched != txt:
            p.write_text(patched, encoding="utf-8")

    import commons
    import losses
    import mel_processing
    from models import MultiPeriodDiscriminatorV2, SynthesizerTrnMs768NSFsid
    from rmvpe import RMVPE

    return commons, losses, mel_processing, SynthesizerTrnMs768NSFsid, MultiPeriodDiscriminatorV2, RMVPE


class MikuRvcDataset(Dataset):
    def __init__(self, feat_files: list[pathlib.Path], mel_processing: Any):
        t0 = time.perf_counter()
        self.items = []
        for p in feat_files:
            d = np.load(p)
            wav = torch.from_numpy(d["wav48"]).float()
            spec = mel_processing.spectrogram_torch(
                wav.unsqueeze(0), FILTER_LEN, SR, HOP_LEN, WIN_LEN, center=False
            ).squeeze(0)  # [1025, T_spec]
            f0 = torch.from_numpy(d["f0"]).float()
            f0c = torch.from_numpy(d["f0_coarse"]).long()
            feat = torch.from_numpy(d["feat"].astype(np.float32))  # [T, 768]
            t_min = min(spec.shape[1], len(f0), len(feat))
            if t_min < 40:
                continue
            self.items.append((
                spec[:, :t_min].contiguous(),
                wav[: t_min * HOP_LEN].contiguous(),
                feat[:t_min].contiguous(),
                f0c[:t_min].contiguous(),
                f0[:t_min].contiguous(),
            ))
        print(f"[Dataset] Cached {len(self.items)} items in RAM in {time.perf_counter() - t0:.1f}s")

    def __len__(self) -> int:
        return len(self.items)

    def __getitem__(self, idx: int):
        return self.items[idx]


def collate_fn(batch):
    B = len(batch)
    max_spec = max(x[0].shape[1] for x in batch)
    max_wav = max(x[1].shape[0] for x in batch)
    max_feat = max(x[2].shape[0] for x in batch)

    spec_p = torch.zeros(B, SPEC_CHANNELS, max_spec)
    wav_p = torch.zeros(B, 1, max_wav)
    feat_p = torch.zeros(B, max_feat, 768)
    f0c_p = torch.zeros(B, max_feat, dtype=torch.long)
    f0_p = torch.zeros(B, max_feat)
    spec_lens = torch.zeros(B, dtype=torch.long)
    feat_lens = torch.zeros(B, dtype=torch.long)
    sid = torch.zeros(B, dtype=torch.long)

    for i, (spec, wav, feat, f0c, f0) in enumerate(batch):
        ts = spec.shape[1]
        tw = wav.shape[0]
        tf = feat.shape[0]
        spec_p[i, :, :ts] = spec
        wav_p[i, 0, :tw] = wav
        feat_p[i, :tf] = feat
        f0c_p[i, :tf] = f0c
        f0_p[i, :tf] = f0
        spec_lens[i] = ts
        feat_lens[i] = tf
    return feat_p, feat_lens, f0c_p, f0_p, spec_p, spec_lens, wav_p, sid


def save_infer_checkpoint(net_g: nn.Module, path: pathlib.Path, epoch: int, tag: str = "miku_v4x_v3b_48k") -> None:
    state = {k: v.detach().cpu().half() for k, v in net_g.state_dict().items() if not k.startswith("enc_q.")}
    meta = {
        "weight": state,
        "config": [
            SPEC_CHANNELS, 32, 192, 192, 768, 2, 6, 3, 0, "1",
            [3, 7, 11], [[1, 3, 5], [1, 3, 5], [1, 3, 5]],
            [12, 10, 2, 2], 512, [24, 20, 4, 4], 109, 256, SR,
        ],
        "info": f"{tag}_e{epoch}",
        "sr": "48k",
        "f0": 1,
        "version": "v2",
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    torch.save(meta, str(path))
    print(f"[Saved] {path} ({path.stat().st_size / 1e6:.1f} MB)", flush=True)


def build_net_g(SynthG: Any, ckpt_path: pathlib.Path, device: torch.device) -> nn.Module:
    meta = torch.load(str(ckpt_path), map_location="cpu", weights_only=False)
    cfg = meta["config"]
    net_g = SynthG(*cfg, is_half=False).to(device)
    net_g.eval()
    state = {k: v.float() for k, v in meta["weight"].items()}
    missing, unexpected = net_g.load_state_dict(state, strict=False)
    print(f"[Load {ckpt_path.name}] missing={len(missing)} (expected enc_q), unexpected={len(unexpected)}")
    net_g.remove_weight_norm()
    return net_g


class RvcGeneratorOnnxWrapper(nn.Module):
    """ONNX-exportable wrapper around SynthesizerTrnMs768NSFsid.infer() with explicit deterministic noise input."""

    def __init__(self, net_g: nn.Module):
        super().__init__()
        self.net_g = net_g

    def forward(
        self,
        phone: torch.Tensor,          # [1, T, 768] float32
        phone_lengths: torch.Tensor,  # [1] int64
        pitch: torch.Tensor,          # [1, T] int64 (1..255)
        pitchf: torch.Tensor,         # [1, T] float32 (Hz)
        sid: torch.Tensor,            # [1] int64
        rnd: torch.Tensor,            # [1, 192, T] float32
    ) -> torch.Tensor:
        g = self.net_g.emb_g(sid).unsqueeze(-1)
        m_p, logs_p, x_mask = self.net_g.enc_p(phone, pitch, phone_lengths)
        z_p = (m_p + torch.exp(logs_p) * rnd * 0.66666) * x_mask
        z = self.net_g.flow(z_p, x_mask, g=g, reverse=True)
        return self.net_g.dec(z * x_mask, pitchf, g=g)


class RmvpeMelToHiddenWrapper(nn.Module):
    """Exports the pure neural E2E backbone of RMVPE (mel [1, 128, T_pad32] -> hidden [1, T_pad32, 360])."""

    def __init__(self, e2e_model: nn.Module):
        super().__init__()
        self.model = e2e_model

    def forward(self, mel: torch.Tensor) -> torch.Tensor:
        return self.model(mel)


def write_codebook(path: pathlib.Path, centroids: np.ndarray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    n_cb, dim = centroids.shape
    with path.open("wb") as f:
        f.write(b"MKCB")
        f.write(struct.pack("<II", n_cb, dim))
        f.write(centroids.astype(np.float16).tobytes())


def load_codebook(path: pathlib.Path) -> np.ndarray:
    raw = path.read_bytes()
    if raw[:4] != b"MKCB":
        raise ValueError(f"Invalid MKCB codebook magic in {path}")
    n_cb, dim = struct.unpack_from("<II", raw, 4)
    return np.frombuffer(raw, dtype=np.float16, offset=12).reshape(n_cb, dim).astype(np.float32)


def apply_codebook(
    feat: np.ndarray,
    f0: np.ndarray,
    cb: np.ndarray | None,
    rate: float = 0.45,
    protect: float = 0.33,
    k: int = 8,
) -> np.ndarray:
    """Exact replica of C++ NeuralVcEngine 2048-centroid k-NN retrieval (inverse-squared L2 weighted)."""
    if rate <= 0.01 or cb is None:
        return feat
    x2 = np.sum(feat * feat, axis=1, keepdims=True)
    c2 = np.sum(cb * cb, axis=1, keepdims=True).T
    d2 = np.maximum(x2 + c2 - 2.0 * (feat @ cb.T), 1e-6)
    top_idx = np.argpartition(d2, k, axis=1)[:, :k]
    rows = np.arange(len(feat))[:, None]
    top_d2 = d2[rows, top_idx]
    w = 1.0 / np.maximum(top_d2, 1e-6)
    w /= np.sum(w, axis=1, keepdims=True)
    retr = np.einsum("tk,tkd->td", w, cb[top_idx])
    mixed = retr * rate + feat * (1.0 - rate)
    p_mask = (f0 < 1.0).astype(np.float32)[:, None]
    return feat * (p_mask * (1.0 - protect)) + mixed * (1.0 - p_mask * (1.0 - protect))


def shift_f0_miku_bright(
    f0: np.ndarray,
    target_median_hz: float = 355.0,
    min_shift_st: float = -1.0,
    max_shift_st: float = 6.5,
) -> tuple[np.ndarray, float]:
    voiced = f0[f0 > 60.0]
    if len(voiced) == 0:
        return f0.copy(), 0.0
    src_med = float(np.median(voiced))
    shift_st = 12.0 * math.log2(target_median_hz / max(80.0, src_med))
    shift_st = max(min_shift_st, min(max_shift_st, shift_st))
    ratio = 2.0 ** (shift_st / 12.0)
    out = f0.copy()
    out[out > 60.0] *= ratio
    return np.clip(out, 0.0, 1050.0), shift_st


def apply_cpp_postprocess(
    pcm: np.ndarray,
    sr: int = SR,
    fc: float = 2600.0,
    gain_db: float = 3.5,
    q: float = 1.0,
) -> np.ndarray:
    """Exact replica of C++ NeuralVcEngine post-processing (2.6 kHz peaking biquad + Active RMS 0.172 + tanh limiter)."""
    x = pcm.astype(np.float64).copy()
    a_amp = 10.0 ** (gain_db / 40.0)
    w0 = 2.0 * math.pi * fc / sr
    cos_w = math.cos(w0)
    alpha = math.sin(w0) / (2.0 * max(0.1, q))
    a0 = 1.0 + alpha / a_amp
    b0 = (1.0 + alpha * a_amp) / a0
    b1 = (-2.0 * cos_w) / a0
    b2 = (1.0 - alpha * a_amp) / a0
    a1 = (-2.0 * cos_w) / a0
    a2 = (1.0 - alpha / a_amp) / a0

    y = np.empty_like(x)
    z1 = 0.0
    z2 = 0.0
    for i in range(len(x)):
        xi = x[i]
        yi = b0 * xi + z1
        z1 = b1 * xi - a1 * yi + z2
        z2 = b2 * xi - a2 * yi
        y[i] = yi

    peak = float(np.max(np.abs(y)))
    if peak > 1e-4:
        act = np.abs(y) > (peak * 0.04)
        rms = float(np.sqrt(np.mean(y[act] ** 2))) if np.any(act) else peak
        gain = float(np.clip(0.172 / max(rms, 1e-5), 0.25, 3.5))
        y *= gain
        over = np.abs(y) > 0.82
        y[over] = np.sign(y[over]) * (0.82 + 0.14 * np.tanh((np.abs(y[over]) - 0.82) / 0.14))
    return y.astype(np.float32)


def audio_profile(wav: np.ndarray, sr: int):
    import librosa

    if sr != 24000:
        wav = librosa.resample(wav.astype(np.float32), orig_sr=sr, target_sr=24000)
    rms = librosa.feature.rms(y=wav, frame_length=1024, hop_length=240)[0]
    thr = np.percentile(rms, 85) * 0.25
    S = np.abs(librosa.stft(wav, n_fft=2048, hop_length=240))
    n = min(len(rms), S.shape[1])
    act = S[:, :n][:, rms[:n] > thr]
    if act.shape[1] < 5:
        act = S
    freqs = librosa.fft_frequencies(sr=24000, n_fft=2048)
    psd = np.mean(act ** 2, axis=1) + 1e-12
    tot = np.sum(psd)
    b0 = float(np.sum(psd[(freqs >= 80) & (freqs < 500)]) / tot * 100.0)
    b1 = float(np.sum(psd[(freqs >= 500) & (freqs < 1000)]) / tot * 100.0)
    b2 = float(np.sum(psd[(freqs >= 1000) & (freqs < 2000)]) / tot * 100.0)
    b3 = float(np.sum(psd[(freqs >= 2000) & (freqs < 3500)]) / tot * 100.0)
    b4 = float(np.sum(psd[(freqs >= 3500) & (freqs < 5000)]) / tot * 100.0)
    cent = float(np.sum(freqs * psd) / tot)
    mel = librosa.feature.melspectrogram(S=act ** 2, sr=24000, n_mels=80, fmin=80, fmax=10000)
    log_mel = np.mean(librosa.power_to_db(mel + 1e-10), axis=1)
    log_mel -= np.mean(log_mel)
    return (b0, b1, b2, b3, b4, cent), log_mel


def local_crest(pcm: np.ndarray, sr: int = SR) -> float:
    win = int(0.010 * sr)
    mx = 0.0
    for i in range(0, len(pcm) - win + 1, win):
        seg = pcm[i : i + win]
        r = float(np.sqrt(np.mean(seg * seg)))
        if r > 0.015:
            mx = max(mx, float(np.max(np.abs(seg))) / r)
    return mx
