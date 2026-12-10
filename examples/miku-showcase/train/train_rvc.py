#!/usr/bin/env python3
"""Step 2 — Route B v3b RVC v2 48 kHz Fine-Tuner + 2048-Centroid Bright-Core Codebook Builder.

Preprocesses extracted 48 kHz clips with RMVPE (100 Hz F0) and ContentVec-768 (50 Hz -> 100 Hz),
clusters bright-core voiced frames (F0 >= 330 Hz) into a 2048-centroid float16 MKCB codebook for
C++ SIMD k-NN retrieval, and fine-tunes RVC v2 `f0G48k` / `f0D48k` for 260 epochs in bfloat16.
"""

from __future__ import annotations

import argparse
import pathlib
import random
import time

import faiss
import numpy as np
import soundfile as sf
import torch
import torch.nn as nn
import torch.nn.functional as F
from huggingface_hub import hf_hub_download, snapshot_download
from scipy import signal
from torch.utils.data import DataLoader

from rvc_common import (
    DEFAULT_WORK_DIR,
    FILTER_LEN,
    HOP_LEN,
    MEL_FMAX,
    MEL_FMIN,
    N_MEL,
    SEGMENT_SIZE,
    SPEC_CHANNELS,
    SR,
    ContentVec768,
    MikuRvcDataset,
    collate_fn,
    configure_hf_cache,
    f0_to_coarse,
    load_rvc_modules,
    save_infer_checkpoint,
    write_codebook,
)


def preprocess_corpus(
    wav_dir: pathlib.Path,
    feat_dir: pathlib.Path,
    ckpt_dir: pathlib.Path,
    RMVPE_cls,
    device: torch.device,
    codebook_f0_min: float = 330.0,
    codebook_centroids: int = 2048,
    force: bool = False,
) -> list[pathlib.Path]:
    wav_files = sorted(wav_dir.glob("*.wav"))
    if len(wav_files) < 10:
        raise RuntimeError(f"Expected extracted 48 kHz wavs in {wav_dir}, found {len(wav_files)}")

    codebook_path = ckpt_dir / "miku_cv_codebook.bin"
    done_flag = feat_dir / "_done_v3b.txt"
    if not force and done_flag.is_file() and codebook_path.is_file():
        print(f"[Preprocess] Cached features for {len(wav_files)} clips + codebook ready, skipping.")
        return wav_files

    print(f"[Preprocess] Extracting RMVPE F0 + ContentVec-768 for {len(wav_files)} clips on {device}...")
    t0 = time.perf_counter()
    rmvpe_pt = hf_hub_download("lj1995/VoiceConversionWebUI", "rmvpe.pt")
    rmvpe = RMVPE_cls(rmvpe_pt, is_half=False, device=str(device))
    cv_dir = snapshot_download("lengyue233/content-vec-best")
    cv = ContentVec768(cv_dir).to(device)

    bright_core_feats: list[np.ndarray] = []
    for i, wp in enumerate(wav_files):
        out_npz = feat_dir / f"{wp.stem}.npz"
        wav48, sr = sf.read(str(wp), dtype="float32")
        if wav48.ndim > 1:
            wav48 = wav48.mean(axis=1)
        if sr != SR:
            raise ValueError(f"Expected {SR} Hz wav, got {sr} Hz in {wp}")
        wav16 = signal.resample_poly(wav48, 1, 3).astype(np.float32)
        f0 = rmvpe.infer_from_audio(wav16, thred=0.03).astype(np.float32)

        with torch.no_grad():
            feat50 = cv(torch.from_numpy(wav16).unsqueeze(0).to(device))
            feat100 = F.interpolate(feat50.transpose(1, 2), scale_factor=2.0, mode="nearest").transpose(1, 2)
            feat100_np = feat100.squeeze(0).cpu().numpy().astype(np.float32)

        n_min = min(len(wav48) // HOP_LEN, len(f0), len(feat100_np))
        if n_min < 40:
            continue
        f0 = f0[:n_min]
        f0c = f0_to_coarse(f0)
        feat100_np = feat100_np[:n_min]
        wav48_trim = wav48[: n_min * HOP_LEN]

        np.savez(out_npz, wav48=wav48_trim, f0=f0, f0_coarse=f0c, feat=feat100_np.astype(np.float16))
        vmask = f0 >= codebook_f0_min
        if np.any(vmask):
            bright_core_feats.append(feat100_np[vmask])
        if (i + 1) % 50 == 0 or i + 1 == len(wav_files):
            print(f"  preprocessed {i + 1}/{len(wav_files)} ({time.perf_counter() - t0:.1f}s)", flush=True)

    vbig = np.concatenate(bright_core_feats, axis=0).astype(np.float32)
    km = faiss.Kmeans(768, codebook_centroids, niter=20, verbose=False, seed=42)
    km.train(vbig)
    write_codebook(codebook_path, km.centroids.astype(np.float32))
    print(f"[Codebook] Wrote {codebook_path} ({codebook_path.stat().st_size / 1e6:.2f} MB, {codebook_centroids} centroids from {len(vbig):,d} frames)")

    done_flag.write_text(f"clips={len(wav_files)},vvecs={len(vbig)}\n", encoding="utf-8")
    del rmvpe, cv
    if device.type == "cuda":
        torch.cuda.empty_cache()
    return wav_files


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Train Miku V4X RVC v2 48 kHz generator + MKCB bright-core codebook")
    ap.add_argument("--work-dir", type=pathlib.Path, default=DEFAULT_WORK_DIR)
    ap.add_argument("--wav-dir", type=pathlib.Path, default=None, help="Default: <work-dir>/dataset_v3b/wavs_48k")
    ap.add_argument("--feat-dir", type=pathlib.Path, default=None, help="Default: <work-dir>/dataset_v3b/features")
    ap.add_argument("--ckpt-dir", type=pathlib.Path, default=None, help="Default: <work-dir>/ckpt_v3b")
    ap.add_argument("--epochs", type=int, default=260)
    ap.add_argument("--batch-size", type=int, default=8)
    ap.add_argument("--lr", type=float, default=2.0e-4)
    ap.add_argument("--emb-lr", type=float, default=1.0e-3)
    ap.add_argument("--device", type=str, default="cuda")
    ap.add_argument("--force-preprocess", action="store_true")
    ap.add_argument("--seed", type=int, default=42)
    return ap.parse_args()


def main() -> None:
    args = parse_args()
    configure_hf_cache(args.work_dir)

    wav_dir = args.wav_dir or (args.work_dir / "dataset_v3b" / "wavs_48k")
    feat_dir = args.feat_dir or (args.work_dir / "dataset_v3b" / "features")
    ckpt_dir = args.ckpt_dir or (args.work_dir / "ckpt_v3b")
    feat_dir.mkdir(parents=True, exist_ok=True)
    ckpt_dir.mkdir(parents=True, exist_ok=True)

    torch.manual_seed(args.seed)
    np.random.seed(args.seed)
    random.seed(args.seed)
    if args.device == "cuda":
        torch.backends.cudnn.benchmark = True

    device = torch.device(args.device)
    dev_name = torch.cuda.get_device_name(0) if device.type == "cuda" else str(device)
    print(f"=== Route B v3b: Glottal-Tilt-Gated Stratified RVC v2 48 kHz on {dev_name} ===")

    commons, losses, mel_processing, SynthG, DiscD, RMVPE_cls = load_rvc_modules(args.work_dir)
    preprocess_corpus(wav_dir, feat_dir, ckpt_dir, RMVPE_cls, device, force=args.force_preprocess)

    feat_files = sorted(feat_dir.glob("*.npz"))
    ds = MikuRvcDataset(feat_files, mel_processing)
    loader = DataLoader(
        ds,
        batch_size=args.batch_size,
        shuffle=True,
        drop_last=True,
        collate_fn=collate_fn,
        num_workers=0,
        pin_memory=(device.type == "cuda"),
    )

    net_g = SynthG(
        SPEC_CHANNELS,
        SEGMENT_SIZE // HOP_LEN,
        inter_channels=192,
        hidden_channels=192,
        filter_channels=768,
        n_heads=2,
        n_layers=6,
        kernel_size=3,
        p_dropout=0,
        resblock="1",
        resblock_kernel_sizes=[3, 7, 11],
        resblock_dilation_sizes=[[1, 3, 5], [1, 3, 5], [1, 3, 5]],
        upsample_rates=[12, 10, 2, 2],
        upsample_initial_channel=512,
        upsample_kernel_sizes=[24, 20, 4, 4],
        spk_embed_dim=109,
        gin_channels=256,
        sr=SR,
        is_half=False,
    ).to(device)
    net_d = DiscD(use_spectral_norm=False).to(device)

    g_path = hf_hub_download("lj1995/VoiceConversionWebUI", "pretrained_v2/f0G48k.pth")
    d_path = hf_hub_download("lj1995/VoiceConversionWebUI", "pretrained_v2/f0D48k.pth")
    net_g.load_state_dict(torch.load(g_path, map_location="cpu", weights_only=False)["model"], strict=True)
    net_d.load_state_dict(torch.load(d_path, map_location="cpu", weights_only=False)["model"], strict=True)

    emb_params = list(net_g.emb_g.parameters())
    emb_ids = {id(p) for p in emb_params}
    other_params = [p for p in net_g.parameters() if id(p) not in emb_ids]

    optim_g = torch.optim.AdamW(
        [{"params": other_params, "lr": args.lr}, {"params": emb_params, "lr": args.emb_lr}],
        betas=(0.8, 0.99),
        eps=1e-9,
    )
    optim_d = torch.optim.AdamW(net_d.parameters(), lr=args.lr, betas=(0.8, 0.99), eps=1e-9)
    sched_g = torch.optim.lr_scheduler.ExponentialLR(optim_g, gamma=0.9975)
    sched_d = torch.optim.lr_scheduler.ExponentialLR(optim_d, gamma=0.9975)

    save_epochs = {140, 200, args.epochs}
    t_start = time.perf_counter()
    print(f"[Train] Starting {args.epochs} epochs, batch_size={args.batch_size}, steps/epoch={len(loader)}", flush=True)

    for epoch in range(1, args.epochs + 1):
        ep_t0 = time.perf_counter()
        net_g.train()
        net_d.train()
        m_mel = m_kl = m_gen = m_disc = 0.0
        n_steps = 0

        for phone, phone_lengths, pitch, pitchf, spec, spec_lengths, wave, sid in loader:
            phone = phone.to(device, non_blocking=True)
            phone_lengths = phone_lengths.to(device, non_blocking=True)
            pitch = pitch.to(device, non_blocking=True)
            pitchf = pitchf.to(device, non_blocking=True)
            spec = spec.to(device, non_blocking=True)
            spec_lengths = spec_lengths.to(device, non_blocking=True)
            wave = wave.to(device, non_blocking=True)
            sid = sid.to(device, non_blocking=True)

            with torch.amp.autocast(device.type, dtype=torch.bfloat16, enabled=(device.type == "cuda")):
                y_hat, ids_slice, x_mask, z_mask, (z, z_p, m_p, logs_p, m_q, logs_q) = net_g(
                    phone, phone_lengths, pitch, pitchf, spec, spec_lengths, sid
                )
                mel = mel_processing.spec_to_mel_torch(spec.float(), FILTER_LEN, N_MEL, SR, MEL_FMIN, MEL_FMAX)
                y_mel = commons.slice_segments(mel, ids_slice, SEGMENT_SIZE // HOP_LEN)
                y_hat_mel = mel_processing.mel_spectrogram_torch(
                    y_hat.float().squeeze(1), FILTER_LEN, N_MEL, SR, HOP_LEN, WIN_LEN, MEL_FMIN, MEL_FMAX
                )
                y = commons.slice_segments(wave, ids_slice * HOP_LEN, SEGMENT_SIZE)

                y_d_hat_r, y_d_hat_g, _, _ = net_d(y, y_hat.detach())
                loss_disc, _, _ = losses.discriminator_loss(y_d_hat_r, y_d_hat_g)

            optim_d.zero_grad(set_to_none=True)
            loss_disc.backward()
            nn.utils.clip_grad_norm_(net_d.parameters(), 100.0)
            optim_d.step()

            with torch.amp.autocast(device.type, dtype=torch.bfloat16, enabled=(device.type == "cuda")):
                y_d_hat_r, y_d_hat_g, fmap_r, fmap_g = net_d(y, y_hat)
                loss_mel = F.l1_loss(y_mel.float(), y_hat_mel.float()) * 45.0
                loss_kl = losses.kl_loss(z_p.float(), logs_q.float(), m_p.float(), logs_p.float(), z_mask.float()) * 1.0
                loss_fm = losses.feature_loss(fmap_r, fmap_g)
                loss_gen, _ = losses.generator_loss(y_d_hat_g)
                loss_gen_all = loss_gen + loss_fm + loss_mel + loss_kl

            optim_g.zero_grad(set_to_none=True)
            loss_gen_all.backward()
            nn.utils.clip_grad_norm_(net_g.parameters(), 100.0)
            optim_g.step()

            m_mel += float(loss_mel.item())
            m_kl += float(loss_kl.item())
            m_gen += float(loss_gen.item())
            m_disc += float(loss_disc.item())
            n_steps += 1

        sched_g.step()
        sched_d.step()

        if epoch == 1 or epoch % 20 == 0 or epoch in save_epochs:
            dt = time.perf_counter() - ep_t0
            tot = time.perf_counter() - t_start
            print(
                f"Epoch {epoch:3d}/{args.epochs} ({dt:.2f}s, total {tot:.1f}s) | "
                f"mel={m_mel/n_steps:.2f} kl={m_kl/n_steps:.3f} gen={m_gen/n_steps:.3f} disc={m_disc/n_steps:.3f}",
                flush=True,
            )
        if epoch in save_epochs:
            save_infer_checkpoint(net_g, ckpt_dir / f"miku_v4x_v3b_e{epoch}.pth", epoch)

    print(f"[DONE] Total training time: {time.perf_counter() - t_start:.1f}s", flush=True)


if __name__ == "__main__":
    main()
