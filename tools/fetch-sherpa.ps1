# 拉取 sherpa-onnx 预编译识别库（AR-60），放到两条腿的打包目录。识别模型由 App 运行时在 ⋯ → 本地缓存 下载。
# 用法：powershell -ExecutionPolicy Bypass -File tools\fetch-sherpa.ps1
$ErrorActionPreference = 'Stop'
$ver = 'v2.0.3'   # 与 third_party/sherpa-onnx/include 里的 c-api.h 同一版本
$root = Split-Path -Parent $PSScriptRoot
$tmp = Join-Path $env:TEMP "bei-sherpa-$ver"
New-Item -ItemType Directory -Force $tmp | Out-Null
$base = "https://github.com/k2-fsa/sherpa-onnx/releases/download/$ver"

$android = Join-Path $tmp 'android.tar.bz2'
if (-not (Test-Path $android)) { Invoke-WebRequest "$base/sherpa-onnx-$ver-android.tar.bz2" -OutFile $android }
tar -xjf $android -C $tmp
foreach ($abi in 'arm64-v8a', 'x86_64') {
  $dst = Join-Path $root "android/app/src/main/jniLibs/$abi"
  New-Item -ItemType Directory -Force $dst | Out-Null
  Copy-Item (Join-Path $tmp "jniLibs/$abi/libsherpa-onnx-c-api.so"), (Join-Path $tmp "jniLibs/$abi/libonnxruntime.so") $dst -Force
}

$ohos = Join-Path $tmp 'ohos.tar.bz2'
if (-not (Test-Path $ohos)) { Invoke-WebRequest "$base/sherpa-onnx-$ver-ohos-arm64-v8a.tar.bz2" -OutFile $ohos }
tar -xjf $ohos -C $tmp
$dst = Join-Path $root 'harmony/entry/libs/arm64-v8a'
New-Item -ItemType Directory -Force $dst | Out-Null
Copy-Item (Join-Path $tmp "sherpa-onnx-$ver-ohos-arm64-v8a/lib/libsherpa-onnx-c-api.so"), (Join-Path $tmp "sherpa-onnx-$ver-ohos-arm64-v8a/lib/libonnxruntime.so") $dst -Force
Write-Host "sherpa-onnx $ver 识别库已就位"
