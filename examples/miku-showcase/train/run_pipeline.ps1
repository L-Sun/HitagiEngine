param(
    [string]$WorkDir = $(if ($env:MIKU_TRAIN_ROOT) { $env:MIKU_TRAIN_ROOT } else { "F:\workspace\miku-vc-train" }),
    [string]$DeployDir = $(if ($env:MIKU_MODEL_DIR) { $env:MIKU_MODEL_DIR } else { "F:\workspace\miku-v4x-tts\models\miku_rvc_v4x" }),
    [string]$VoicelibDir = "C:\Program Files (x86)\Common Files\VOCALOID4\voicelib",
    [int]$Epochs = 260,
    [switch]$SkipExtract,
    [switch]$ExportAll,
    [switch]$Deploy
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = Join-Path $WorkDir ".venv\Scripts\python.exe"
if (-not (Test-Path $py)) {
    throw "Python venv not found at $py. Run `"$scriptDir\setup_env.ps1`" -WorkDir `"$WorkDir`" first."
}

$env:HF_HOME = "$WorkDir\hf_cache"
$env:HF_HUB_CACHE = "$WorkDir\hf_cache"
$env:PYTHONUNBUFFERED = "1"

if (-not $SkipExtract) {
    Write-Host "=== 1. Extracting v3b Glottal-Tilt-Gated Stratified Corpus ==="
    & $py (Join-Path $scriptDir "extract_ddb_corpus.py") --work-dir $WorkDir --voicelib-dir $VoicelibDir
    if ($LASTEXITCODE -ne 0) { throw "Corpus extraction failed ($LASTEXITCODE)" }
}

Write-Host "=== 2. Training RVC v2 48 kHz Generator + Bright-Core MKCB Codebook ($Epochs epochs) ==="
& $py (Join-Path $scriptDir "train_rvc.py") --work-dir $WorkDir --epochs $Epochs
if ($LASTEXITCODE -ne 0) { throw "RVC training failed ($LASTEXITCODE)" }

Write-Host "=== 3. Exporting Pure Opset-17 ONNX & Verifying DirectML Parity ==="
$exportArgs = @("--work-dir", $WorkDir, "--deploy-dir", $DeployDir)
if ($ExportAll) { $exportArgs += "--export-all" }
if ($Deploy)    { $exportArgs += "--deploy" }
& $py (Join-Path $scriptDir "export_onnx.py") @exportArgs
if ($LASTEXITCODE -ne 0) { throw "ONNX export failed ($LASTEXITCODE)" }

Write-Host "=== MIKU SHOWCASE TRAINING PIPELINE COMPLETE ==="
