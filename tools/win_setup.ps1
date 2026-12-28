# One-command Windows setup, preflight check, ISO auto-finder/picker, and builder
# for NCAA Football 14 Recompiled. You only need your own NCAA Football 14 (.iso).
#
# Usage (recommended via tools\win_setup.bat — or drag-and-drop your .iso onto it):
#   tools\win_setup.bat                                           # auto-finds or prompts for .iso, installs missing tools, builds everything
#   tools\win_setup.bat "C:\path\to\NCAA Football 14 (USA).iso"   # positional ISO path (also works via drag-and-drop)
#   tools\win_setup.bat -CheckOnly                                # verify toolchain without building
#   tools\win_setup.bat -Package                                  # also create portable dist\NCAAFootball14-v*-Windows-x64.zip
param(
    [Parameter(Position = 0)]
    [string]$Iso = "",
    [string]$SdkDir = "",
    [switch]$CheckOnly,
    [switch]$InstallPrereqs,
    [switch]$NoPrompt,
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

function Refresh-ProcessPath {
    $machine = [Environment]::GetEnvironmentVariable("Path", "Machine")
    $user    = [Environment]::GetEnvironmentVariable("Path", "User")
    $extras  = @(
        "C:\Program Files\LLVM\bin",
        "C:\Program Files\CMake\bin",
        "C:\Program Files\Git\cmd"
    ) | Where-Object { Test-Path $_ }
    $parts = @($machine, $user) + $extras | Where-Object { $_ }
    $env:Path = ($parts -join ";")
}

function Find-DefaultIso {
    $searchDirs = @(
        $RepoRoot,
        (Join-Path $env:USERPROFILE "Downloads"),
        (Join-Path $env:USERPROFILE "Desktop")
    ) | Where-Object { $_ -and (Test-Path $_) }
    foreach ($d in $searchDirs) {
        $match = Get-ChildItem -Path $d -Depth 2 -Filter "*.iso" -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match 'NCAA.*14|Football.*14' } |
            Sort-Object Length -Descending |
            Select-Object -First 1
        if ($match) { return $match.FullName }
    }
    return ""
}

function Pick-IsoDialog {
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $dlg = New-Object System.Windows.Forms.OpenFileDialog
        $dlg.Title = "Select your NCAA Football 14 (USA) disc image (.iso)"
        $dlg.Filter = "Xbox 360 Disc Images (*.iso)|*.iso|All Files (*.*)|*.*"
        $dlDir = Join-Path $env:USERPROFILE "Downloads"
        if (Test-Path $dlDir) { $dlg.InitialDirectory = $dlDir }
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            return $dlg.FileName
        }
    } catch { }
    return ""
}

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
    $missing += @{ Name = "VS 2022 C++ Build Tools"; Id = "Microsoft.VisualStudio.2022.BuildTools"; Override = "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended" }
}

# 2. Required CLI tools
$tools = @(
    @{ Name = "git";     Id = "Git.Git" },
    @{ Name = "cmake";   Id = "Kitware.CMake" },
    @{ Name = "ninja";   Id = "Ninja-build.Ninja" },
    @{ Name = "clang++"; Id = "LLVM.LLVM" },
    @{ Name = "python";  Id = "Python.Python.3.12" }
)
foreach ($t in $tools) {
    $cmd = Get-Command $t.Name -ErrorAction SilentlyContinue
    if ($cmd) {
        Write-Ok "$($t.Name): $($cmd.Source)"
    } else {
        Write-Err "$($t.Name) not found on PATH"
        $missing += @{ Name = $t.Name; Id = $t.Id; Override = "" }
    }
}

# 3. Optional / recommended tools
if ($env:VULKAN_SDK -and (Test-Path $env:VULKAN_SDK)) {
    Write-Ok "Vulkan SDK: $env:VULKAN_SDK"
} else {
    Write-Warn "VULKAN_SDK env var not set (optional; bundled headers are used if present)"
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

# 5. Game default.xex / ISO check
$xexPath = Join-Path $RepoRoot "assets\game\default.xex"
if (Test-Path $xexPath) {
    $len = (Get-Item $xexPath).Length
    $sha1 = (Get-FileHash -Algorithm SHA1 $xexPath).Hash.ToLower()
    if ($len -eq $ExpectedXexSize -and $sha1 -eq $ExpectedXexSha1) {
        Write-Ok "assets\game\default.xex verified (base disc 0.0.0.2, SHA-1 $sha1)"
    } else {
        Write-Warn "assets\game\default.xex size=$len sha1=$sha1 (expected base disc 0.0.0.2: $ExpectedXexSize bytes, $ExpectedXexSha1)"
    }
} else {
    if (-not $Iso) {
        $autoIso = Find-DefaultIso
        if ($autoIso) {
            $Iso = $autoIso
            Write-Ok "Auto-detected disc image: $Iso"
        }
    }
    if ($Iso) {
        Write-Ok "Will extract default.xex from ISO: $Iso"
    } else {
        Write-Warn "assets\game\default.xex not present yet (will prompt you to select your .iso)"
    }
}

# Offer to auto-install any missing prerequisites via winget
if ($missing.Count -gt 0) {
    $hasWinget = [bool](Get-Command winget -ErrorAction SilentlyContinue)
    if ($CheckOnly -or -not $hasWinget) {
        Write-Host "`nMissing required build tools. Install them and re-open your terminal:" -ForegroundColor Red
        foreach ($m in $missing) {
            if ($m.Override) {
                Write-Host "  winget install $($m.Id) --override `"$($m.Override)`""
            } else {
                Write-Host "  winget install $($m.Id)"
            }
        }
        exit 1
    }

    $doInstall = $InstallPrereqs.IsPresent
    if (-not $doInstall -and -not $NoPrompt) {
        Write-Host ""
        $ans = Read-Host "Install $($missing.Count) missing build tool(s) automatically with winget? [Y/n]"
        $doInstall = ([string]::IsNullOrWhiteSpace($ans) -or $ans -match '^[Yy]')
    }
    if (-not $doInstall) {
        Write-Host "Aborted. Re-run with -InstallPrereqs or install the missing tools above." -ForegroundColor Yellow
        exit 1
    }
    foreach ($m in $missing) {
        Write-Host "`nInstalling $($m.Name) via winget..." -ForegroundColor Cyan
        $wgArgs = @("install", "--id", $m.Id, "-e", "--accept-package-agreements", "--accept-source-agreements")
        if ($m.Override) { $wgArgs += @("--override", $m.Override) }
        & winget @wgArgs
        if ($LASTEXITCODE -ne 0) { throw "winget install failed for $($m.Name)" }
    }
    Refresh-ProcessPath
    Write-Ok "Prerequisites installed and PATH refreshed."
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

# Step B: Locate and extract ISO if default.xex is missing
if (-not (Test-Path $xexPath) -and -not (Test-Path (Join-Path $RepoRoot "generated\default\sources.cmake"))) {
    if (-not $Iso -and -not $NoPrompt) {
        Write-Host "`nSelect your NCAA Football 14 (USA) .iso file..." -ForegroundColor Cyan
        $Iso = Pick-IsoDialog
    }
    if (-not $Iso) {
        throw "No ISO selected. Drag your NCAA Football 14 .iso onto tools\win_setup.bat or pass it as an argument."
    }
}

if ($Iso -and -not (Test-Path $xexPath)) {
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
