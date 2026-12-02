param(
    [string]$WorkDir = $(if ($env:MIKU_TRAIN_ROOT) { $env:MIKU_TRAIN_ROOT } else { "F:\workspace\miku-vc-train" }),
    [string]$CudaIndex = "https://download.pytorch.org/whl/cu128",
    [string]$Proxy = ""
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path "$WorkDir\rvc_src", "$WorkDir\pretrained", "$WorkDir\dataset_v3b", "$WorkDir\ckpt_v3b" | Out-Null

$env:UV_CACHE_DIR = "$WorkDir\.uv-cache"
$env:UV_PYTHON_INSTALL_DIR = "$WorkDir\.uv-python"
$env:HF_HOME = "$WorkDir\hf_cache"
$env:HF_HUB_CACHE = "$WorkDir\hf_cache"

$uv = if (Test-Path "$WorkDir\bin\uv.exe") { "$WorkDir\bin\uv.exe" } else { "uv" }

Write-Host "=== 1. Creating Python 3.12 venv at $WorkDir\.venv ==="
& $uv venv --python 3.12 --clear "$WorkDir\.venv"
$py = "$WorkDir\.venv\Scripts\python.exe"

Write-Host "=== 2. Installing PyTorch ($CudaIndex) ==="
& $uv pip install --python $py torch torchaudio --index-url $CudaIndex

Write-Host "=== 3. Installing audio/HF/ONNX/FAISS deps ==="
& $uv pip install --python $py numpy scipy librosa soundfile transformers huggingface_hub faiss-cpu onnx onnxscript onnxruntime-directml

Write-Host "=== 4. Verifying CUDA ==="
& $py -c "import torch; print('torch:', torch.__version__, 'cuda:', torch.cuda.is_available(), torch.cuda.get_device_name(0) if torch.cuda.is_available() else 'none')"

Write-Host "=== 5. Fetching minimal RVC v2 architecture files into $WorkDir\rvc_src ==="
$base = "https://raw.githubusercontent.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/main/infer/lib"
$files = @{
    "models.py"         = "$base/infer_pack/models.py"
    "modules.py"        = "$base/infer_pack/modules.py"
    "commons.py"        = "$base/infer_pack/commons.py"
    "attentions.py"     = "$base/infer_pack/attentions.py"
    "transforms.py"     = "$base/infer_pack/transforms.py"
    "rmvpe.py"          = "$base/rmvpe.py"
    "losses.py"         = "https://raw.githubusercontent.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/main/infer/modules/train/losses.py"
    "mel_processing.py" = "https://raw.githubusercontent.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/main/infer/modules/train/mel_processing.py"
}
foreach ($kv in $files.GetEnumerator()) {
    $dst = Join-Path "$WorkDir\rvc_src" $kv.Key
    $curlArgs = @("-sSL", "--retry", "3")
    if ($Proxy) { $curlArgs += @("-x", $Proxy) }
    $curlArgs += @($kv.Value, "-o", $dst)
    & curl.exe @curlArgs
    if (-not (Test-Path $dst) -or (Get-Item $dst).Length -lt 200) {
        throw "Failed to fetch $($kv.Key) from $($kv.Value)"
    }
    Write-Host "  fetched $($kv.Key): $((Get-Item $dst).Length) B"
}

Write-Host "=== 6. Downloading pretrained RVC v2 48 kHz G/D + RMVPE + ContentVec-768 ==="
& $py -c @"
from huggingface_hub import hf_hub_download, snapshot_download
for fn in ['pretrained_v2/f0G48k.pth', 'pretrained_v2/f0D48k.pth', 'rmvpe.pt']:
    p = hf_hub_download('lj1995/VoiceConversionWebUI', fn)
    print('Downloaded:', fn, '->', p)
cv = snapshot_download('lengyue233/content-vec-best')
print('Downloaded ContentVec-768 ->', cv)
"@

Write-Host "=== SETUP COMPLETE ==="
