# One-command Windows setup, preflight check, ISO extractor, and builder
# for NCAA Football 14 Recompiled.
#
# Usage (recommended via tools\win_setup.bat to bypass PowerShell execution policy):
#   tools\win_setup.bat -CheckOnly
#   tools\win_setup.bat -Iso "C:\path\to\NCAA Football 14 (USA).iso"
#   tools\win_setup.bat -Iso "C:\path\to\NCAA Football 14 (USA).iso" -Package
#   tools\win_setup.bat -RebuildSdk -RebuildApp
param(
    [string]$Iso = "",
    [string]$SdkDir = "",
    [switch]$CheckOnly,
    [switch]$RebuildSdk,
    [switch]$RebuildApp,
    [switch]$Package,
    [string]$UploadTag = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $SdkDir) { $SdkDir = Join-Path (Split-Path -Parent $RepoRoot) "rexglue-sdk" }
$SdkInst = Join-Path $SdkDir "out\install\win-amd64"
$ExpectedXexSize = 31870976
$ExpectedXexSha1 = "f2d268ae652c92bb5650a7d9c2d227f325a409c7"

function Write-Ok($msg)   { Write-Host "  [OK]   $msg" -ForegroundColor Green }
function Write-Warn($msg) { Write-Host "  [WARN] $msg" -ForegroundColor Yellow }
function Write-Err($msg)  { Write-Host "  [MISS] $msg" -ForegroundColor Red }

Write-Host "`n=== NCAA Football 14 Recompiled - Windows Setup & Preflight ===`n" -ForegroundColor Cyan

$missing = @()

# 1. Visual Studio C++ Build Tools (x64)
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = $null
if (Test-Path $vswhere) {
    $vsPath = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1)
}
if ($vsPath -and (Test-Path (Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"))) {
    Write-Ok "Visual Studio C++ x64 Build Tools: $vsPath"
} else {
    Write-Err "Visual Studio 2022 C++ Build Tools (x64) not found"
    $missing += 'winget install Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"'
}

# 2. Required CLI tools
$tools = @(
    @{ Name = "git";     Hint = "winget install Git.Git" },
    @{ Name = "cmake";   Hint = "winget install Kitware.CMake" },
    @{ Name = "ninja";   Hint = "winget install Ninja-build.Ninja" },
    @{ Name = "clang++"; Hint = "winget install LLVM.LLVM" },
    @{ Name = "python";  Hint = "winget install Python.Python.3.12" }
)
foreach ($t in $tools) {
    $cmd = Get-Command $t.Name -ErrorAction SilentlyContinue
    if ($cmd) {
        Write-Ok "$($t.Name): $($cmd.Source)"
    } else {
        Write-Err "$($t.Name) not found on PATH"
        $missing += $t.Hint
    }
}

# 3. Optional / recommended tools
if ($env:VULKAN_SDK -and (Test-Path $env:VULKAN_SDK)) {
    Write-Ok "Vulkan SDK: $env:VULKAN_SDK"
} else {
    Write-Warn "VULKAN_SDK env var not set (optional if Vulkan headers are bundled; install LunarG Vulkan SDK if needed)"
}
if (Get-Command llvm-rc -ErrorAction SilentlyContinue) {
    Write-Ok "llvm-rc: $((Get-Command llvm-rc).Source)"
} else {
    Write-Warn "llvm-rc not on PATH (will use Windows SDK rc.exe)"
}

# 4. ReXGlue SDK checkout check
if (Test-Path (Join-Path $SdkDir "CMakeLists.txt")) {
    Write-Ok "ReXGlue SDK checkout: $SdkDir"
} else {
    Write-Warn "ReXGlue SDK not cloned yet at $SdkDir (will auto-clone awest813/rexglue-sdk -b ncaa14)"
}

# 5. Game default.xex check
$xexPath = Join-Path $RepoRoot "assets\game\default.xex"
if (Test-Path $xexPath) {
    $len = (Get-Item $xexPath).Length
    $sha1 = (Get-FileHash -Algorithm SHA1 $xexPath).Hash.ToLower()
    if ($len -eq $ExpectedXexSize -and $sha1 -eq $ExpectedXexSha1) {
        Write-Ok "assets\game\default.xex verified (base disc 0.0.0.2, SHA-1 $sha1)"
    } else {
        Write-Warn "assets\game\default.xex size=$len sha1=$sha1 (expected base disc 0.0.0.2: $ExpectedXexSize bytes, $ExpectedXexSha1)"
    }
} elseif ($Iso) {
    Write-Ok "Will extract default.xex from ISO: $Iso"
} else {
    Write-Warn "assets\game\default.xex not present yet (pass -Iso `"path\to\NCAA Football 14 (USA).iso`" to extract)"
}

if ($missing.Count -gt 0) {
    Write-Host "`nMissing required build tools. Install them and re-open your terminal:" -ForegroundColor Red
    foreach ($m in $missing) { Write-Host "  $m" }
    exit 1
}

if ($CheckOnly) {
    Write-Host "`nPreflight passed! Ready to build." -ForegroundColor Green
    exit 0
}

# Step A: Clone ReXGlue SDK if missing
if (-not (Test-Path (Join-Path $SdkDir "CMakeLists.txt"))) {
    Write-Host "`n[1/4] Cloning awest813/rexglue-sdk (branch ncaa14)..." -ForegroundColor Cyan
    & git clone -b ncaa14 https://github.com/awest813/rexglue-sdk.git $SdkDir
    if ($LASTEXITCODE -ne 0) { throw "git clone rexglue-sdk failed" }
}

# Step B: Extract ISO if provided
if ($Iso) {
    if (-not (Test-Path -LiteralPath $Iso -PathType Leaf)) {
        throw "ISO file not found: $Iso"
    }
    $gameDir = Join-Path $RepoRoot "assets\game"
    Write-Host "`n[2/4] Extracting ISO into $gameDir..." -ForegroundColor Cyan
    & python (Join-Path $RepoRoot "tools\extract_iso.py") $Iso $gameDir
    if ($LASTEXITCODE -ne 0) { throw "extract_iso.py failed" }
    if (-not (Test-Path $xexPath)) { throw "default.xex not found after ISO extraction" }
    $sha1 = (Get-FileHash -Algorithm SHA1 $xexPath).Hash.ToLower()
    if ($sha1 -ne $ExpectedXexSha1) {
        throw "Extracted default.xex SHA-1 ($sha1) does not match base disc 0.0.0.2 ($ExpectedXexSha1). Do not use a title update."
    }
    Write-Ok "Verified base disc 0.0.0.2 default.xex"
}

if (-not (Test-Path $xexPath) -and -not (Test-Path (Join-Path $RepoRoot "generated\default\sources.cmake"))) {
    throw "Missing assets\game\default.xex. Re-run with: tools\win_setup.bat -Iso `"C:\path\to\NCAA Football 14 (USA).iso`""
}

# Step C: Build ReXGlue SDK if not installed or -RebuildSdk requested
$env:REXGLUE_SDK = $SdkDir
if ($RebuildSdk -or -not (Test-Path (Join-Path $SdkInst "bin\rexglue.exe"))) {
    Write-Host "`n[3/4] Building and installing ReXGlue SDK..." -ForegroundColor Cyan
    & cmd /c "`"$(Join-Path $RepoRoot 'tools\win_build_sdk.bat')`""
    if ($LASTEXITCODE -ne 0) { throw "SDK build failed" }
} else {
    Write-Host "`n[3/4] ReXGlue SDK already installed at $SdkInst (pass -RebuildSdk to rebuild)." -ForegroundColor Green
}

# Step D: Build NCAA Football 14 app (codegen runs automatically if needed)
$appNinja = Join-Path $RepoRoot "out\build\win-amd64-release\build.ninja"
if ($RebuildApp -or -not (Test-Path $appNinja)) {
    Write-Host "`n[4/4] Configuring and building NCAA Football 14..." -ForegroundColor Cyan
    & cmd /c "`"$(Join-Path $RepoRoot 'tools\win_build_app.bat')`""
    if ($LASTEXITCODE -ne 0) { throw "App build failed" }
} else {
    Write-Host "`n[4/4] Running incremental build..." -ForegroundColor Cyan
    & cmd /c "`"$(Join-Path $RepoRoot 'tools\win_build_incremental.bat')`""
    if ($LASTEXITCODE -ne 0) { throw "Incremental build failed" }
}

if ($Package -or $UploadTag) {
    Write-Host "`nPackaging Windows release zip..." -ForegroundColor Cyan
    $pkgArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $RepoRoot "tools\release_windows.ps1"))
    if ($UploadTag) { $pkgArgs += @("-UploadTag", $UploadTag) }
    & powershell @pkgArgs
    if ($LASTEXITCODE -ne 0) { throw "Windows packaging failed" }
}

Write-Host "`nDone! Run: out\build\win-amd64-release\ncaafootball14.exe" -ForegroundColor Green
