# Miku Showcase — Neural Timbre Transfer Training Pipeline (Route B `v3b`)

Self-contained training and ONNX export pipeline for the pure C++23 DirectML runtime in [`../tts/neural_vc.cpp`](../tts/neural_vc.cpp).

This directory contains **zero copyrighted audio, voicebanks, or pretrained weights**. Heavy intermediate datasets, HuggingFace caches, and checkpoints live outside the repository under `--work-dir` (default: `$env:MIKU_TRAIN_ROOT` or `F:\workspace\miku-vc-train`).

## Pipeline Overview

```
Licensed V4X .ddb (Original 65% + Solid 35%)
  └─ extract_ddb_corpus.py   Glottal-tilt gate (f_low <= 0.42, F0 >= 285 Hz, Cent >= 720 Hz)
                             + K=24 MFCC phoneme stratification + bright conversational F0 sampling
                             -> 260 x 4-5s 48 kHz WAV clips
  └─ train_rvc.py            RMVPE (100 Hz F0) + ContentVec-768 preprocessing
                             + 2048-centroid bright-core (F0 >= 330 Hz) float16 MKCB codebook
                             + 260-epoch bfloat16 RVC v2 48 kHz fine-tuning (f0G48k / f0D48k)
  └─ export_onnx.py          Pure opset-17 ONNX export + ONNX Runtime DirectML parity check
                             -> miku_v4x_orig_48k.onnx, miku_cv_codebook.bin
                                (and optional contentvec_768.onnx, rmvpe.onnx with --export-all)
```

## Runtime Artifact Contract (`tts/neural_vc.cpp`)

`MikuTtsConfig::neural_model_dir` (default `F:\workspace\miku-v4x-tts\models\miku_rvc_v4x`) expects:

| File | Produced By | Role at Runtime |
|---|---|---|
| `contentvec_768.onnx` | `export_onnx.py --export-all` | 16 kHz guide -> 50 Hz 768-d semantic features |
| `rmvpe.onnx` | `export_onnx.py --export-all` | 128-mel -> 100 Hz high-precision F0 |
| `miku_v4x_orig_48k.onnx` | `export_onnx.py` | RVC v2 NSF-HiFiGAN 48 kHz generator |
| `miku_cv_codebook.bin` | `train_rvc.py` (`MKCB` v1) | 2048 x 768 float16 bright-core centroids for C++ SIMD k-NN |

## Quick Start (Windows + NVIDIA CUDA)

```powershell
# 1. One-time environment setup (Python 3.12 venv, CUDA 12.8 PyTorch, RVC v2 arch, pretrained HF weights)
.\examples\miku-showcase\train\setup_env.ps1 -WorkDir F:\workspace\miku-vc-train

# 2. Full end-to-end extract -> train (260 epochs) -> export & verify -> deploy to runtime model dir
.\examples\miku-showcase\train\run_pipeline.ps1 `
    -WorkDir F:\workspace\miku-vc-train `
    -DeployDir F:\workspace\miku-v4x-tts\models\miku_rvc_v4x `
    -ExportAll -Deploy
```

### Running Individual Steps

```powershell
$py = "F:\workspace\miku-vc-train\.venv\Scripts\python.exe"

# Step 1: Extract bright-gated stratified corpus from local licensed V4X .ddb voicebanks
& $py examples\miku-showcase\train\extract_ddb_corpus.py --work-dir F:\workspace\miku-vc-train

# Step 2: Preprocess features, build MKCB codebook, and fine-tune RVC v2 48 kHz (260 epochs)
& $py examples\miku-showcase\train\train_rvc.py --work-dir F:\workspace\miku-vc-train --epochs 260

# Step 3: Export opset-17 ONNX, verify DirectML parity, and optionally deploy
& $py examples\miku-showcase\train\export_onnx.py --work-dir F:\workspace\miku-vc-train --export-all --deploy
```
