# Packages the Windows build as the versioned zip for the release page: the
# executable, its DLLs, the CRT DLLs they import, the licence and readme.
param(
    [string]$BuildDir = "",
    [string]$OutDir = "",
    [string]$RedistDir = "",
    [string]$UploadTag = "",
    [string]$Repo = ""
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $BuildDir) { $BuildDir = Join-Path $Here "out\build\win-amd64-release" }
if (-not $OutDir) { $OutDir = Join-Path $Here "dist" }

$cmake = Get-Content (Join-Path $Here "CMakeLists.txt") -Raw
if ($cmake -notmatch 'project\(ncaafootball14\s+VERSION\s+([0-9.]+)') { throw "no project VERSION in CMakeLists.txt" }
$Version = $Matches[1]

$Modules = @("ncaafootball14.exe", "rexruntime.dll", "rexgpu-xenos.dll")
foreach ($m in $Modules) {
    if (-not (Test-Path (Join-Path $BuildDir $m))) { throw "missing $m in $BuildDir" }
}

# The CRT imports are read from the binaries: a wrong list is a missing-DLL
# dialog on someone else's machine and nothing on the build machine.
function Find-Dumpbin {
    $cmd = Get-Command dumpbin -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPaths = & $vswhere -all -products * -property installationPath 2>$null
        foreach ($p in $vsPaths) {
            if (-not $p -or -not (Test-Path $p)) { continue }
            $found = Get-ChildItem -Path (Join-Path $p "VC\Tools\MSVC") -Recurse -Filter "dumpbin.exe" -ErrorAction SilentlyContinue |
                Where-Object { $_.FullName -match '\\Hostx64\\x64\\dumpbin\.exe$' } |
                Sort-Object FullName | Select-Object -Last 1
            if ($found) { return $found.FullName }
        }
    }
    return $null
}
$script:DumpbinPath = Find-Dumpbin
function Get-Imports([string]$path) {
    if (Get-Command llvm-readobj -ErrorAction SilentlyContinue) {
        return (& llvm-readobj --coff-imports $path | Select-String '^\s*Name:\s*(\S+)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    }
    if ($script:DumpbinPath) {
        return (& $script:DumpbinPath /nologo /dependents $path | Select-String '^\s+(\S+\.dll)\s*$' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    }
    throw "neither llvm-readobj nor dumpbin found (install Visual Studio C++ Build Tools or LLVM)"
}
$imports = @()
foreach ($m in $Modules) { $imports += Get-Imports (Join-Path $BuildDir $m) }
$imports = $imports | ForEach-Object { $_.ToLower() } | Sort-Object -Unique
$crt = $imports | Where-Object { $_ -match '^(msvcp|vcruntime|concrt)' }
$ours = $Modules | ForEach-Object { $_.ToLower() }
$unexpected = $imports | Where-Object {
    $_ -notin $ours -and $_ -notmatch '^(msvcp|vcruntime|concrt)' -and
    $_ -notmatch '^(api-ms-win-|ext-ms-|kernel32|user32|gdi32|advapi32|shell32|ole32|oleaut32|shlwapi|ws2_32|winmm|imm32|setupapi|version|dbghelp|d3d12|dxgi|d3dcompiler|dxcompiler|vulkan-1|ucrtbase|ntdll|bcrypt|crypt32|cfgmgr32|comdlg32|uxtheme|dwmapi|hid|xinput|powrprof|iphlpapi|synchronization|winusb|shcore|comctl32|msvcrt|opengl32|rpcrt4|secur32|userenv|wintrust|dinput8|dsound|mfplat|mf|mfreadwrite|mfuuid|propsys|avrt|d3d11|d3d9)' }
if ($unexpected) { throw "unrecognised imports, decide whether to ship them: $($unexpected -join ', ')" }

if (-not $RedistDir) {
    $roots = @("C:\Program Files\Microsoft Visual Studio", "C:\Program Files (x86)\Microsoft Visual Studio") | Where-Object { Test-Path $_ }
    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPaths = & $vswhere -all -products * -property installationPath 2>$null
        foreach ($p in $vsPaths) {
            if ($p -and (Test-Path $p) -and ($roots -notcontains $p)) { $roots += $p }
        }
    }
    $RedistDir = @(foreach ($r in $roots) {
        Get-ChildItem -Path $r -Recurse -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\Redist\\MSVC\\[0-9.]+\\x64\\' } | Select-Object -ExpandProperty FullName
    }) | Sort-Object | Select-Object -Last 1
    if (-not $RedistDir) { throw "no x64 VC redist folder found; pass -RedistDir" }
}

$Stage = Join-Path $OutDir "NCAAFootball14"
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Path $Stage | Out-Null
foreach ($m in $Modules) { Copy-Item (Join-Path $BuildDir $m) $Stage }
foreach ($d in $crt) {
    $src = Join-Path $RedistDir $d
    if (-not (Test-Path $src)) { throw "$d is imported but not in $RedistDir" }
    Copy-Item $src $Stage
}
Copy-Item (Join-Path $Here "packaging\windows\README.txt") $Stage
$licence = Join-Path $Here "LICENSE"
if (-not (Test-Path $licence)) { $licence = Join-Path $Here "..\rexglue-sdk\LICENSE" }
if (-not (Test-Path $licence)) { throw "no LICENSE to ship" }
Copy-Item $licence (Join-Path $Stage "LICENSE.txt")

$Zip = Join-Path $OutDir "NCAAFootball14-v$Version-Windows-x64.zip"
if (Test-Path $Zip) { Remove-Item -Force $Zip }
# bsdtar writes standard entry names; Compress-Archive in PowerShell 5 writes
# backslashes, which other systems' unzip take literally.
$tar = Get-Command tar.exe -ErrorAction SilentlyContinue
if ($tar) {
    & $tar.Source -a -c -f $Zip -C $OutDir (Split-Path -Leaf $Stage)
    if ($LASTEXITCODE -ne 0) { throw "tar failed with $LASTEXITCODE" }
} else {
    Compress-Archive -Path $Stage -DestinationPath $Zip -CompressionLevel Optimal
}
$hash = (Get-FileHash -Algorithm SHA256 $Zip).Hash.ToLower()
$shaPath = Join-Path $OutDir "NCAAFootball14-v$Version-Windows-x64.zip.sha256"
[System.IO.File]::WriteAllText($shaPath, "$hash  $(Split-Path -Leaf $Zip)`n", [System.Text.UTF8Encoding]::new($false))

Write-Output "runtime imports shipped: $($crt -join ', ')"
Write-Output "from: $RedistDir"
Write-Output "staged: $((Get-ChildItem $Stage | Select-Object -ExpandProperty Name) -join ', ')"
Write-Output "$Zip  $((Get-Item $Zip).Length) bytes"
Write-Output "sha256 $hash"

if ($UploadTag) {
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
        throw "gh CLI not found on PATH; cannot upload to release $UploadTag"
    }
    if (-not $Repo) {
        $originUrl = (& git -C $Here remote get-url origin 2>$null)
        if ($originUrl -match 'github\.com[:/]([^/]+/[^/.]+?)(\.git)?$') {
            $Repo = $Matches[1]
        }
    }
    $ghArgs = @("release", "upload")
    if ($Repo) { $ghArgs += @("-R", $Repo) }
    $ghArgs += @($UploadTag, $Zip, $shaPath, "--clobber")
    Write-Output "Uploading to GitHub release $UploadTag$(if ($Repo) { " ($Repo)" })..."
    & gh @ghArgs
    if ($LASTEXITCODE -ne 0) { throw "gh release upload failed with $LASTEXITCODE" }
}
