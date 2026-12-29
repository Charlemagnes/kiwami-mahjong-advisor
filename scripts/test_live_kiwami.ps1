param(
    [string]$GameDir = 'C:\Program Files (x86)\Steam\steamapps\common\Yakuza Kiwami\media',
    [string]$OutScreenshot = '.\build\live_kiwami_boot.png',
    [int]$TimeoutSeconds = 60
)

$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

if (-not ('KiwamiWin32ScreenHelper' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public static class KiwamiWin32ScreenHelper {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
}
"@
}

function Read-SharedText {
    param(
        [string]$Path,
        [long]$StartOffset = 0
    )
    if (-not (Test-Path -LiteralPath $Path)) {
        return ''
    }
    $fs = [System.IO.File]::Open(
        $Path,
        [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read,
        [System.IO.FileShare]::ReadWrite
    )
    try {
        $effectiveOffset = if ($StartOffset -ge 0 -and $StartOffset -le $fs.Length) { $StartOffset } else { 0 }
        $null = $fs.Seek($effectiveOffset, [System.IO.SeekOrigin]::Begin)
        $remaining = $fs.Length - $effectiveOffset
        if ($remaining -le 0) {
            return ''
        }
        $bytes = New-Object byte[] $remaining
        $totalRead = 0
        while ($totalRead -lt $remaining) {
            $n = $fs.Read($bytes, $totalRead, [int]($remaining - $totalRead))
            if ($n -le 0) { break }
            $totalRead += $n
        }
        return [System.Text.Encoding]::UTF8.GetString($bytes, 0, $totalRead)
    }
    finally {
        $fs.Dispose()
    }
}

function Set-IniDebugViewEnabled {
    param([string]$IniText)
    $newline = if ($IniText.Contains("`r`n")) { "`r`n" } else { "`n" }
    $lines = $IniText -split '\r?\n', -1
    $inGeneral = $false
    $foundGeneral = $false
    $generalIdx = -1
    $replaced = $false

    for ($i = 0; $i -lt $lines.Count; $i++) {
        $trimmed = $lines[$i].Trim().TrimStart([char]0xFEFF)
        if ($trimmed -match '^\[(.+)\]$') {
            $secName = $Matches[1].Trim()
            if ($inGeneral -and -not $replaced) {
                # Leaving [General] without finding DebugView.
                $before = if ($generalIdx + 1 -le $lines.Count - 1) { $lines[0..$generalIdx] } else { $lines }
                $after = if ($generalIdx + 1 -le $lines.Count - 1) { $lines[($generalIdx + 1)..($lines.Count - 1)] } else { @() }
                $lines = @($before) + @('DebugView=1') + @($after)
                $replaced = $true
                break
            }
            $inGeneral = ($secName -ieq 'General')
            if ($inGeneral) {
                $foundGeneral = $true
                $generalIdx = $i
            }
        }
        elseif ($inGeneral -and $trimmed -match '^DebugView\s*=') {
            $lines[$i] = 'DebugView=1'
            $replaced = $true
            break
        }
    }

    if (-not $foundGeneral) {
        return "[General]$newline" + "DebugView=1$newline" + $IniText
    }
    if (-not $replaced) {
        $before = $lines[0..$generalIdx]
        $after = if ($generalIdx + 1 -le $lines.Count - 1) { $lines[($generalIdx + 1)..($lines.Count - 1)] } else { @() }
        $lines = @($before) + @('DebugView=1') + @($after)
    }

    return ($lines -join $newline)
}

$advLogPath = Join-Path $GameDir 'KiwamiMahjongAdvisor.log'
$poolLogPath = Join-Path $GameDir 'KiwamiPoolTrajectory.log'
$iniPath = Join-Path $GameDir 'KiwamiMahjongAdvisor.ini'

$existingProc = Get-Process -Name 'YakuzaKiwami' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($existingProc) {
    Write-Host "[INFO] YakuzaKiwami is already running (PID $($existingProc.Id)). Will not kill it or modify INI."
    Write-Host ""
    Write-Host "=== Existing KiwamiMahjongAdvisor.log ==="
    if (Test-Path -LiteralPath $advLogPath) {
        Write-Host (Read-SharedText -Path $advLogPath)
    } else {
        Write-Host "(missing)"
    }
    Write-Host "=== Tail of KiwamiPoolTrajectory.log ==="
    if (Test-Path -LiteralPath $poolLogPath) {
        $len = (Get-Item -LiteralPath $poolLogPath).Length
        $start = [Math]::Max(0L, $len - 2048L)
        Write-Host (Read-SharedText -Path $poolLogPath -StartOffset $start)
    } else {
        Write-Host "(missing)"
    }
    exit 0
}

$poolLogBefore = if (Test-Path -LiteralPath $poolLogPath) { (Get-Item -LiteralPath $poolLogPath).Length } else { 0L }

if (Test-Path -LiteralPath $advLogPath) {
    Remove-Item -LiteralPath $advLogPath -Force
}

$iniExisted = Test-Path -LiteralPath $iniPath
$origIniBytes = $null
if ($iniExisted) {
    $origIniBytes = [System.IO.File]::ReadAllBytes($iniPath)
    $origIniText = [System.Text.Encoding]::UTF8.GetString($origIniBytes)
    $updatedIniText = Set-IniDebugViewEnabled -IniText $origIniText
    [System.IO.File]::WriteAllBytes($iniPath, [System.Text.Encoding]::UTF8.GetBytes($updatedIniText))
} else {
    [System.IO.File]::WriteAllText($iniPath, "[General]`r`nDebugView=1`r`n", [System.Text.Encoding]::UTF8)
}

$requiredMarkers = @(
    'KiwamiMahjongAdvisor starting',
    'DX11 hooks enabled',
    'ImGui DX11 overlay initialized',
    'First overlay frame rendered'
)

$checks = [ordered]@{
    ProcessRunning        = $false
    AllAdvisorMarkers     = $false
    StableAfter3Seconds   = $false
    PoolTrajectoryCoexist = $false
    ScreenshotSaved       = $false
}

$launchedProc = $null
$advLogText = ''
$poolNewText = ''
$resolvedScreenshot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutScreenshot)

try {
    Write-Host "[INFO] Launching Yakuza Kiwami via steam://rungameid/834530 ..."
    Start-Process 'steam://rungameid/834530' | Out-Null

    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (-not $launchedProc) {
            $launchedProc = Get-Process -Name 'YakuzaKiwami' -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($launchedProc) {
                $checks.ProcessRunning = $true
                Write-Host "[INFO] Detected YakuzaKiwami process (PID $($launchedProc.Id))."
            }
        }

        if (Test-Path -LiteralPath $advLogPath) {
            $advLogText = Read-SharedText -Path $advLogPath
            $missing = @($requiredMarkers | Where-Object { -not $advLogText.Contains($_) })
            if ($missing.Count -eq 0) {
                $checks.AllAdvisorMarkers = $true
                break
            }
        }

        Start-Sleep -Milliseconds 500
    }

    if ($checks.AllAdvisorMarkers -and $launchedProc) {
        Write-Host "[INFO] All 4 advisor log markers found. Waiting 3s to confirm stability..."
        Start-Sleep -Seconds 3
        $refreshed = Get-Process -Id $launchedProc.Id -ErrorAction SilentlyContinue
        if ($refreshed -and -not $refreshed.HasExited -and $refreshed.Responding) {
            $checks.StableAfter3Seconds = $true
        }
        $launchedProc = $refreshed
    }

    if (Test-Path -LiteralPath $advLogPath) {
        $advLogText = Read-SharedText -Path $advLogPath
    }

    if (Test-Path -LiteralPath $poolLogPath) {
        $poolNewText = Read-SharedText -Path $poolLogPath -StartOffset $poolLogBefore
        if ($poolNewText.Contains('KiwamiPoolTrajectory initialized successfully') -and
            $poolNewText.Contains('DX11 ImGui initialized')) {
            $checks.PoolTrajectoryCoexist = $true
        }
    }

    if ($launchedProc -and -not $launchedProc.HasExited) {
        try {
            $shotDir = Split-Path -Path $resolvedScreenshot -Parent
            if ($shotDir -and -not (Test-Path -LiteralPath $shotDir)) {
                New-Item -ItemType Directory -Path $shotDir -Force | Out-Null
            }

            $hwnd = $launchedProc.MainWindowHandle
            $useFallback = $true
            $left = 0; $top = 0; $width = 0; $height = 0
            if ($hwnd -ne [IntPtr]::Zero) {
                $rect = New-Object KiwamiWin32ScreenHelper+RECT
                if ([KiwamiWin32ScreenHelper]::GetWindowRect($hwnd, [ref]$rect)) {
                    $w = $rect.Right - $rect.Left
                    $h = $rect.Bottom - $rect.Top
                    if ($w -ge 64 -and $h -ge 64) {
                        $left = $rect.Left
                        $top = $rect.Top
                        $width = $w
                        $height = $h
                        $useFallback = $false
                    }
                }
            }

            if ($useFallback) {
                $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
                $left = $bounds.X
                $top = $bounds.Y
                $width = $bounds.Width
                $height = $bounds.Height
            }

            $bmp = New-Object System.Drawing.Bitmap($width, $height)
            $gfx = [System.Drawing.Graphics]::FromImage($bmp)
            try {
                $gfx.CopyFromScreen($left, $top, 0, 0, $bmp.Size)
                $bmp.Save($resolvedScreenshot, [System.Drawing.Imaging.ImageFormat]::Png)
                $checks.ScreenshotSaved = (Test-Path -LiteralPath $resolvedScreenshot)
            }
            finally {
                $gfx.Dispose()
                $bmp.Dispose()
            }
        }
        catch {
            Write-Host "[WARN] Screenshot capture failed: $($_.Exception.Message)"
        }
    }
}
finally {
    if ($launchedProc) {
        try {
            $p = Get-Process -Id $launchedProc.Id -ErrorAction SilentlyContinue
            if ($p -and -not $p.HasExited) {
                Write-Host "[INFO] Closing YakuzaKiwami (PID $($p.Id))..."
                $null = $p.CloseMainWindow()
                if (-not $p.WaitForExit(5000)) {
                    Write-Host "[INFO] Force-stopping YakuzaKiwami (PID $($p.Id))..."
                    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
                }
            }
        }
        catch {
            Write-Host "[WARN] Error closing YakuzaKiwami: $($_.Exception.Message)"
        }
    }

    try {
        if ($iniExisted -and $null -ne $origIniBytes) {
            [System.IO.File]::WriteAllBytes($iniPath, $origIniBytes)
            Write-Host "[INFO] Restored original KiwamiMahjongAdvisor.ini bytes."
        }
        elseif (-not $iniExisted -and (Test-Path -LiteralPath $iniPath)) {
            Remove-Item -LiteralPath $iniPath -Force
            Write-Host "[INFO] Removed temporary KiwamiMahjongAdvisor.ini."
        }
    }
    catch {
        Write-Host "[WARN] Failed to restore KiwamiMahjongAdvisor.ini: $($_.Exception.Message)"
    }
}

Write-Host ""
Write-Host "=== Live Kiwami Verification Checklist ==="
$allPass = $true
foreach ($key in $checks.Keys) {
    $ok = [bool]$checks[$key]
    if (-not $ok) { $allPass = $false }
    $tag = if ($ok) { '[PASS]' } else { '[FAIL]' }
    Write-Host "$tag $key"
}

Write-Host ""
foreach ($marker in $requiredMarkers) {
    $ok = $advLogText.Contains($marker)
    $tag = if ($ok) { '[PASS]' } else { '[FAIL]' }
    Write-Host "$tag Advisor marker: $marker"
}

if ($checks.ScreenshotSaved) {
    Write-Host "[INFO] Screenshot saved to: $resolvedScreenshot"
}

Write-Host ""
Write-Host "=== Newly Appended KiwamiPoolTrajectory.log ==="
if ([string]::IsNullOrEmpty($poolNewText)) {
    Write-Host "(no new bytes appended)"
} else {
    Write-Host $poolNewText
}

Write-Host ""
Write-Host "=== Full KiwamiMahjongAdvisor.log ==="
if ([string]::IsNullOrEmpty($advLogText)) {
    Write-Host "(empty or missing)"
} else {
    Write-Host $advLogText
}

if ($allPass) {
    exit 0
}
exit 1
