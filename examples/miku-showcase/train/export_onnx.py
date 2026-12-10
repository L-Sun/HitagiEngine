#!/usr/bin/env python3
"""Step 3 — Export Pure Opset-17 ONNX Models & Verify ONNX Runtime DirectML / CPU Parity.

Exports the trained Miku V4X RVC v2 48 kHz generator (`miku_v4x_orig_48k.onnx`) and optionally the
shared feature/pitch backbones (`contentvec_768.onnx`, `rmvpe.onnx`), verifies numerical parity in
ONNX Runtime (DirectML + CPU), and optionally deploys the ONNX + MKCB codebook directly to the
runtime model directory consumed by `examples/miku-showcase/tts/neural_vc.cpp`.
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import shutil
import time

import numpy as np
import onnxruntime as ort
import torch
from huggingface_hub import hf_hub_download, snapshot_download

from rvc_common import (
    DEFAULT_DEPLOY_DIR,
    DEFAULT_WORK_DIR,
    ContentVec768,
    RmvpeMelToHiddenWrapper,
    RvcGeneratorOnnxWrapper,
    build_net_g,
    configure_hf_cache,
    load_rvc_modules,
)


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def verify_ort_parity(label: str, onnx_path: pathlib.Path, feeds: dict[str, np.ndarray], pt_out: np.ndarray) -> None:
    providers = (
        ["DmlExecutionProvider", "CPUExecutionProvider"]
        if "DmlExecutionProvider" in ort.get_available_providers()
        else ["CPUExecutionProvider"]
    )
    sess = ort.InferenceSession(str(onnx_path), providers=providers)
    _ = sess.run(None, feeds)  # warmup
    t0 = time.perf_counter()
    out = sess.run(None, feeds)[0]
    ms = (time.perf_counter() - t0) * 1000.0
    max_diff = float(np.max(np.abs(out - pt_out)))
    mean_diff = float(np.mean(np.abs(out - pt_out)))
    print(
        f"  {label:20s} | provider={sess.get_providers()[0]:22s} | {ms:6.2f}ms | "
        f"max_diff={max_diff:.5f} mean_diff={mean_diff:.6f}"
    )


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Export trained RVC v2 generator (and optional CV/RMVPE) to opset-17 ONNX")
    ap.add_argument("--work-dir", type=pathlib.Path, default=DEFAULT_WORK_DIR)
    ap.add_argument("--ckpt", type=pathlib.Path, default=None, help="Default: latest *.pth in <work-dir>/ckpt_v3b")
    ap.add_argument("--codebook", type=pathlib.Path, default=None, help="Default: <work-dir>/ckpt_v3b/miku_cv_codebook.bin")
    ap.add_argument("--out-dir", type=pathlib.Path, default=None, help="Default: <work-dir>/ckpt_v3b/onnx")
    ap.add_argument("--export-all", action="store_true", help="Also export contentvec_768.onnx and rmvpe.onnx")
    ap.add_argument("--deploy", action="store_true", help="Copy exported ONNX + codebook into --deploy-dir")
    ap.add_argument("--deploy-dir", type=pathlib.Path, default=DEFAULT_DEPLOY_DIR)
    ap.add_argument("--skip-verify", action="store_true")
    return ap.parse_args()


def main() -> None:
    args = parse_args()
    configure_hf_cache(args.work_dir)
    _, _, _, SynthG, _, RMVPE_cls = load_rvc_modules(args.work_dir)

    ckpt_dir = args.work_dir / "ckpt_v3b"
    ckpt_path = args.ckpt
    if ckpt_path is None:
        cands = sorted(ckpt_dir.glob("*.pth"))
        if not cands:
            raise FileNotFoundError(f"No .pth checkpoints found in {ckpt_dir}")
        ckpt_path = cands[-1]

    out_dir = args.out_dir or (ckpt_dir / "onnx")
    out_dir.mkdir(parents=True, exist_ok=True)
    exported: list[pathlib.Path] = []
    parity_jobs: list[tuple[str, pathlib.Path, dict[str, np.ndarray], np.ndarray]] = []

    print(f"=== Exporting Generator ONNX from {ckpt_path} ===")
    net_g_cpu = build_net_g(SynthG, ckpt_path, torch.device("cpu"))
    gen_wrap = RvcGeneratorOnnxWrapper(net_g_cpu.float().eval())
    gen_onnx = out_dir / "miku_v4x_orig_48k.onnx"
    T_d = 100
    d_phone = torch.randn(1, T_d, 768, dtype=torch.float32)
    d_plen = torch.tensor([T_d], dtype=torch.int64)
    d_pitch = torch.full((1, T_d), 140, dtype=torch.int64)
    d_pitchf = torch.full((1, T_d), 355.0, dtype=torch.float32)
    d_sid = torch.zeros(1, dtype=torch.int64)
    d_rnd = torch.randn(1, 192, T_d, dtype=torch.float32)
    torch.onnx.export(
        gen_wrap,
        (d_phone, d_plen, d_pitch, d_pitchf, d_sid, d_rnd),
        str(gen_onnx),
        input_names=["phone", "phone_lengths", "pitch", "pitchf", "sid", "rnd"],
        output_names=["audio"],
        dynamic_axes={
            "phone": {1: "frames"},
            "pitch": {1: "frames"},
            "pitchf": {1: "frames"},
            "rnd": {2: "frames"},
            "audio": {2: "samples"},
        },
        opset_version=17,
        do_constant_folding=True,
        dynamo=False,
    )
    print(f"  [OK] {gen_onnx} ({gen_onnx.stat().st_size / 1e6:.1f} MB, SHA256={sha256_file(gen_onnx)[:16]}...)")
    exported.append(gen_onnx)
    with torch.no_grad():
        gen_pt = gen_wrap(d_phone, d_plen, d_pitch, d_pitchf, d_sid, d_rnd).numpy()
    parity_jobs.append((
        "miku_v4x_orig_48k",
        gen_onnx,
        {
            "phone": d_phone.numpy(),
            "phone_lengths": d_plen.numpy(),
            "pitch": d_pitch.numpy(),
            "pitchf": d_pitchf.numpy(),
            "sid": d_sid.numpy(),
            "rnd": d_rnd.numpy(),
        },
        gen_pt,
    ))

    if args.export_all:
        print("=== Exporting ContentVec-768 + RMVPE Backbones ===")
        cv_dir = snapshot_download("lengyue233/content-vec-best")
        cv_cpu = ContentVec768(cv_dir).cpu().eval()
        cv_onnx = out_dir / "contentvec_768.onnx"
        dummy_wav = torch.randn(1, 32000, dtype=torch.float32)
        torch.onnx.export(
            cv_cpu,
            (dummy_wav,),
            str(cv_onnx),
            input_names=["audio_16k"],
            output_names=["feats_50hz"],
            dynamic_axes={"audio_16k": {1: "samples"}, "feats_50hz": {1: "frames"}},
            opset_version=17,
            do_constant_folding=True,
            dynamo=False,
        )
        print(f"  [OK] {cv_onnx} ({cv_onnx.stat().st_size / 1e6:.1f} MB)")
        exported.append(cv_onnx)
        with torch.no_grad():
            parity_jobs.append(("contentvec_768", cv_onnx, {"audio_16k": dummy_wav.numpy()}, cv_cpu(dummy_wav).numpy()))

        rmvpe_pt = hf_hub_download("lj1995/VoiceConversionWebUI", "rmvpe.pt")
        rmvpe = RMVPE_cls(rmvpe_pt, is_half=False, device="cpu")
        rmvpe_cpu = RmvpeMelToHiddenWrapper(rmvpe.model.cpu().float().eval())
        rmvpe_onnx = out_dir / "rmvpe.onnx"
        dummy_mel = torch.randn(1, 128, 128, dtype=torch.float32)
        torch.onnx.export(
            rmvpe_cpu,
            (dummy_mel,),
            str(rmvpe_onnx),
            input_names=["mel"],
            output_names=["hidden"],
            dynamic_axes={"mel": {2: "frames"}, "hidden": {1: "frames"}},
            opset_version=17,
            do_constant_folding=True,
            dynamo=False,
        )
        print(f"  [OK] {rmvpe_onnx} ({rmvpe_onnx.stat().st_size / 1e6:.1f} MB)")
        exported.append(rmvpe_onnx)
        with torch.no_grad():
            parity_jobs.append(("rmvpe", rmvpe_onnx, {"mel": dummy_mel.numpy()}, rmvpe_cpu(dummy_mel).numpy()))

    if not args.skip_verify:
        print("\n=== Verifying ONNX Runtime Parity ===")
        print("  Available ORT providers:", ort.get_available_providers())
        for label, path, feeds, pt_out in parity_jobs:
            verify_ort_parity(label, path, feeds, pt_out)

    if args.deploy:
        args.deploy_dir.mkdir(parents=True, exist_ok=True)
        for src in exported:
            dst = args.deploy_dir / src.name
            shutil.copy2(src, dst)
            print(f"[Deployed] {dst} (SHA256={sha256_file(dst)[:16]}...)")
        cb_src = args.codebook or (ckpt_dir / "miku_cv_codebook.bin")
        if cb_src.is_file():
            cb_dst = args.deploy_dir / "miku_cv_codebook.bin"
            shutil.copy2(cb_src, cb_dst)
            print(f"[Deployed] {cb_dst} (SHA256={sha256_file(cb_dst)[:16]}...)")

    print("=== EXPORT COMPLETE ===")


if __name__ == "__main__":
    main()
