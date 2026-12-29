param(
    [string]$OutDir = "third_party\mortal_runtime"
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# 1. Mortal-S42 ONNX weights (Apache-2.0 weights; AGPL-3.0 graph traced from Equim-chan/Mortal)
$onnxPath = Join-Path $OutDir "mortal.onnx"
$expectedHash = "30381BF21389E2D25D3EDF48FED11BF772336EF3DAEEE67D1BDAE7FB9DD30CB4"
if (-not (Test-Path $onnxPath)) {
    Write-Host "Downloading Mortal-S42 ONNX weights..."
    curl.exe -fsSL -o $onnxPath "https://huggingface.co/xzhe121/Mortal-S42-onnx/resolve/main/model.onnx"
}
$actualHash = (Get-FileHash -Path $onnxPath -Algorithm SHA256).Hash
if ($actualHash -ne $expectedHash) {
    throw "mortal.onnx SHA-256 mismatch! got $actualHash expected $expectedHash"
}
Write-Host "Verified mortal.onnx ($actualHash)"

# 2. Microsoft ONNX Runtime v1.20.1 (win-x64, MIT)
$ortDll = Join-Path $OutDir "onnxruntime.dll"
if (-not (Test-Path $ortDll)) {
    Write-Host "Downloading ONNX Runtime v1.20.1..."
    $ortZip = Join-Path $OutDir "_ort.zip"
    $ortExtract = Join-Path $OutDir "_ort_extract"
    curl.exe -fsSL -o $ortZip "https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-win-x64-1.20.1.zip"
    if (Test-Path $ortExtract) { Remove-Item -Recurse -Force $ortExtract }
    Expand-Archive -Path $ortZip -DestinationPath $ortExtract -Force
    $ortRoot = Get-ChildItem -Path $ortExtract -Directory | Select-Object -First 1
    Copy-Item "$($ortRoot.FullName)\lib\onnxruntime.dll" $ortDll -Force
    if (Test-Path "$($ortRoot.FullName)\lib\onnxruntime_providers_shared.dll") {
        Copy-Item "$($ortRoot.FullName)\lib\onnxruntime_providers_shared.dll" (Join-Path $OutDir "onnxruntime_providers_shared.dll") -Force
    }
    Remove-Item -Recurse -Force $ortExtract
    Remove-Item -Force $ortZip
}
Write-Host "Ready in $OutDir"
