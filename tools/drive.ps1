# Test driver for NCAA Football 14 Recompiled (adapted from college-basketball-10-recomp).
# Starts or attaches to ncaafootball14.exe, drives inputs through NCAA14_INPUT_FILE (never
# stealing desktop focus), and captures screenshots via PrintWindow.
#
# Usage:
#   .\tools\drive.ps1 -Exe out\build\win-amd64-release\ncaafootball14.exe `
#       -GameArgs '--game_data_root="assets\game" --fullscreen=false' `
#       -OutDir out\test -Keep -Steps "wait:22","shot:title","btn:START","wait:3","shot:menu"
#   .\tools\drive.ps1 -Attach -OutDir out\test -Steps "btn:A","wait:2","shot:playnow"
#
# Step verbs:
#   wait:<seconds>         sleep
#   shot:<name>            save <OutDir>/<name>.png via PrintWindow
#   key:<VKName>[:<ms>]    press a System.Windows.Forms.Keys name (e.g. Space, Escape, Up, W)
#   btn:<PadBtn>[:<ms>]    press a default MnK pad button:
#                          A(Space), B(ShiftKey), X(R), Y(E), LB(Q), RB(F),
#                          START(Escape), BACK(Tab), UP, DOWN, LEFT, RIGHT,
#                          LSUP(W), LSDOWN(S), LSLEFT(A), LSRIGHT(D)
#   repeat:<N>:<step>      repeat a btn/key step N times with short pauses
param(
    [string]$Exe = "",
    [string]$GameArgs = "",
    [string[]]$Steps = @(),
    [string]$OutDir = "out\drive",
    [switch]$Keep,
    [switch]$Attach,
    [switch]$Stop
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type @"
using System; using System.Runtime.InteropServices;
public struct RECT { public int L, T, R, B; }
public static class NcaaWin {
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
}
"@

$OutDir = (New-Item -ItemType Directory -Force $OutDir).FullName
$feed = Join-Path $OutDir "input.txt"

if ($Attach) {
    $p = Get-Process ncaafootball14 -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { Write-Output "no running ncaafootball14 to attach to"; return }
    if (-not (Test-Path -LiteralPath $feed)) { Write-Output "no input feed at $feed"; return }
    if (-not $Stop) { $Keep = $true }
} else {
    if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "no executable at $Exe" }
    $Exe = (Resolve-Path -LiteralPath $Exe).Path
    Set-Content -Path $feed -Value "" -NoNewline
    $env:NCAA14_INPUT_FILE = $feed
    $startArgs = @{ FilePath = $Exe; WorkingDirectory = (Split-Path $Exe); PassThru = $true }
    if ($GameArgs) { $startArgs.ArgumentList = $GameArgs }
    $p = Start-Process @startArgs
    Remove-Item Env:NCAA14_INPUT_FILE -ErrorAction SilentlyContinue
    Write-Output "started ncaafootball14 PID=$($p.Id)"
}

function Hwnd { $p.Refresh(); $p.MainWindowHandle }

function Shot($name) {
    $h = Hwnd
    if ($h -eq [IntPtr]::Zero) { Write-Output "shot $name : no hwnd"; return }
    $r = New-Object RECT
    [NcaaWin]::GetClientRect($h, [ref]$r) | Out-Null
    if ($r.R -le 0 -or $r.B -le 0) { Write-Output "shot $name : empty rect"; return }
    $b = New-Object System.Drawing.Bitmap $r.R, $r.B
    $g = [System.Drawing.Graphics]::FromImage($b)
    $dc = $g.GetHdc()
    [NcaaWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc)
    $g.Dispose()
    $path = Join-Path $OutDir "$name.png"
    $b.Save($path)
    $b.Dispose()
    Write-Output "shot $name ($($r.R)x$($r.B))"
}

function Append($text) {
    for ($i = 0; $i -lt 50; $i++) {
        try { [IO.File]::AppendAllText($feed, "$text`n"); return } catch { Start-Sleep -Milliseconds 15 }
    }
    Write-Output "could not write '$text' to $feed"
}

function Key($name, $holdMs = 140) {
    $vk = [uint32][System.Windows.Forms.Keys]::$name
    Append "down $vk"
    Start-Sleep -Milliseconds ([int]$holdMs)
    Append "up $vk"
    Write-Output "key $name ($vk)"
}

$BtnMap = @{
    A = "Space"; B = "ShiftKey"; X = "R"; Y = "E";
    LB = "Q"; RB = "F"; START = "Escape"; BACK = "Tab";
    UP = "Up"; DOWN = "Down"; LEFT = "Left"; RIGHT = "Right";
    LSUP = "W"; LSDOWN = "S"; LSLEFT = "A"; LSRIGHT = "D"
}

function RunStep($s) {
    $parts = $s.Split(":", 2)
    $k = $parts[0]
    $v = if ($parts.Length -gt 1) { $parts[1] } else { "" }
    switch ($k) {
        "wait" { Start-Sleep -Milliseconds ([int]([double]$v * 1000)) }
        "shot" { Shot $v }
        "key"  {
            $p2 = $v.Split(":", 2)
            Key $p2[0] $(if ($p2.Length -gt 1) { [int]$p2[1] } else { 140 })
        }
        "btn"  {
            $p2 = $v.Split(":", 2)
            $keyName = $BtnMap[$p2[0].ToUpper()]
            if (-not $keyName) { throw "unknown btn $($p2[0])" }
            Key $keyName $(if ($p2.Length -gt 1) { [int]$p2[1] } else { 140 })
        }
        "repeat" {
            $p2 = $v.Split(":", 2)
            $n = [int]$p2[0]
            for ($i = 0; $i -lt $n; $i++) {
                if ($p.HasExited) { return }
                RunStep $p2[1]
                Start-Sleep -Milliseconds 180
            }
        }
        default { throw "unknown step: $s" }
    }
}

$allSteps = @()
foreach ($raw in $Steps) { $allSteps += ($raw -split ",") }
foreach ($s in $allSteps) {
    if (-not $s) { continue }
    if ($p.HasExited) { Write-Output "game exited with code $($p.ExitCode)"; break }
    RunStep $s
}

if (($Stop -or -not $Keep) -and -not $p.HasExited) {
    Stop-Process -Id $p.Id -Force
    Write-Output "stopped"
}
