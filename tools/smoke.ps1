param(
    [Parameter(Mandatory = $true)]
    [string]$ExePath
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class SmokeWin32 {
    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    public static extern IntPtr FindWindowW(string lpClassName, IntPtr lpWindowName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    public static extern bool PostMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, EntryPoint = "SendMessageW")]
    public static extern IntPtr SendMessageText(IntPtr hWnd, uint Msg, IntPtr wParam, StringBuilder lParam);

    [DllImport("user32.dll", ExactSpelling = true)]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    public static extern IntPtr GetWindowLongPtrW(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", ExactSpelling = true)]
    public static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll", ExactSpelling = true)]
    public static extern IntPtr GetDlgItem(IntPtr hDlg, int nIDDlgItem);
}
"@

$WM_COMMAND = 0x0111
$WM_GETTEXT = 0x000D
$GWL_EXSTYLE = -20
$WS_EX_TOPMOST = 0x00000008L

$script:failed = $false
function Check {
    param(
        [bool]$Condition,
        [string]$Name,
        [string]$Detail = ""
    )
    $suffix = ""
    if ($Detail -ne "") { $suffix = " (" + $Detail + ")" }
    if ($Condition) {
        Write-Host ("PASS: {0}{1}" -f $Name, $suffix)
    } else {
        Write-Host ("FAIL: {0}{1}" -f $Name, $suffix)
        $script:failed = $true
    }
}

$origAppData = $env:APPDATA
$tmp = Join-Path $env:TEMP ("pomodoro-smoke-" + [Guid]::NewGuid().ToString("N"))
$procName = [System.IO.Path]::GetFileNameWithoutExtension($ExePath)
$proc = $null
$proc2 = $null
$startupMs = $null
$workingSetKB = $null
$privateKB = $null
$exeBytes = $null
$localExe = $null
$panel = [IntPtr]::Zero

function Start-App {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $localExe
    $psi.UseShellExecute = $false
    $psi.WorkingDirectory = $tmp
    return [System.Diagnostics.Process]::Start($psi)
}

function Stop-App {
    param($Process, [IntPtr]$Panel)
    if ($null -eq $Process) { return }
    try {
        if ($Panel.ToInt64() -ne 0) {
            [void][SmokeWin32]::PostMessageW($Panel, $WM_COMMAND, [IntPtr]1005, [IntPtr]::Zero)
            [void]$Process.WaitForExit(2000)
        }
    } catch {}
    try {
        $Process.Refresh()
        if (-not $Process.HasExited) {
            Stop-Process -Id $Process.Id -Force -ErrorAction SilentlyContinue
            [void]$Process.WaitForExit(2000)
        }
    } catch {}
}

try {
    New-Item -ItemType Directory -Path (Join-Path $tmp "PomodoroTimer") -Force | Out-Null
    $ini = @(
        "[settings]",
        "work_minutes=1",
        "short_break_minutes=1",
        "long_break_minutes=1",
        "long_break_every=2",
        "alert_mode=window",
        "sound=0"
    ) -join "`r`n"
    [System.IO.File]::WriteAllText(
        (Join-Path $tmp "PomodoroTimer\settings.ini"),
        $ini + "`r`n",
        (New-Object System.Text.ASCIIEncoding)
    )
    $env:APPDATA = $tmp

    $exeBytes = (Get-Item -LiteralPath $ExePath).Length
    Check ($exeBytes -le 500 * 1024) "exe size <= 500 KB" ("$exeBytes bytes")

    # Run a local NTFS copy: starting the exe directly from the WSL share pays
    # network/AV overhead unrelated to the app. Warm up once unmeasured so the
    # first-execution antivirus scan of a freshly built binary does not skew
    # startup_ms.
    $localExe = Join-Path $tmp "PomodoroTimer.exe"
    Copy-Item -LiteralPath $ExePath -Destination $localExe -Force
    $warm = Start-App
    $warmPanel = [IntPtr]::Zero
    $warmSw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($warmSw.ElapsedMilliseconds -lt 10000) {
        $h = [SmokeWin32]::FindWindowW("PomodoroPanelWnd", [IntPtr]::Zero)
        if ($h.ToInt64() -ne 0) { $warmPanel = $h; break }
        Start-Sleep -Milliseconds 10
    }
    Stop-App $warm $warmPanel
    $warm = $null

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $proc = Start-App
    while ($sw.ElapsedMilliseconds -lt 10000) {
        $h = [SmokeWin32]::FindWindowW("PomodoroPanelWnd", [IntPtr]::Zero)
        if ($h.ToInt64() -ne 0) {
            $panel = $h
            break
        }
        Start-Sleep -Milliseconds 2
    }
    $startupMs = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
    Check ($panel.ToInt64() -ne 0) "panel window created" ("startup_ms=$startupMs")
    Check ($startupMs -le 200) "startup_ms <= 200" ("startup_ms=$startupMs")
    if ($panel.ToInt64() -eq 0) { throw "panel window not found" }

    Start-Sleep -Milliseconds 500
    $proc.Refresh()
    $workingSetKB = [math]::Round($proc.WorkingSet64 / 1024)
    $privateKB = [math]::Round($proc.PrivateMemorySize64 / 1024)
    Check ($proc.WorkingSet64 -le 8 * 1024 * 1024) "WorkingSet64 <= 8 MB" ("WorkingSetKB=$workingSetKB PrivateKB=$privateKB")

    $proc2 = Start-App
    Start-Sleep -Milliseconds 1000
    try { $proc2.Refresh() } catch {}
    $secondExited = $proc2.HasExited
    $running = @(Get-Process -Name $procName -ErrorAction SilentlyContinue)
    Check ($secondExited -and $running.Count -eq 1) "single instance (second exits)" ("secondExited=$secondExited count=$($running.Count)")

    [void][SmokeWin32]::PostMessageW($panel, $WM_COMMAND, [IntPtr]1104, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 1200
    $timeCtrl = [SmokeWin32]::GetDlgItem($panel, 1103)
    $sb = New-Object System.Text.StringBuilder 64
    [void][SmokeWin32]::SendMessageText($timeCtrl, $WM_GETTEXT, [IntPtr]64, $sb)
    $timeText = $sb.ToString()
    Check ($timeText -match '^00:5\d$') "countdown text matches ^00:5\d$" ("text=$timeText")

    $alert = [IntPtr]::Zero
    $swAlert = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swAlert.ElapsedMilliseconds -lt 70000) {
        $h = [SmokeWin32]::FindWindowW("PomodoroAlertWnd", [IntPtr]::Zero)
        if ($h.ToInt64() -ne 0 -and [SmokeWin32]::IsWindowVisible($h)) {
            $alert = $h
            break
        }
        Start-Sleep -Milliseconds 100
    }
    $alertFound = ($alert.ToInt64() -ne 0)
    Check $alertFound "alert window appeared" ("after $([math]::Round($swAlert.Elapsed.TotalMilliseconds)) ms")
    if ($alertFound) {
        $vis = [SmokeWin32]::IsWindowVisible($alert)
        $exStyle = [SmokeWin32]::GetWindowLongPtrW($alert, $GWL_EXSTYLE).ToInt64()
        $topmost = (($exStyle -band $WS_EX_TOPMOST) -ne 0)
        $fg = [SmokeWin32]::GetForegroundWindow()
        $isForeground = ($fg.ToInt64() -eq $alert.ToInt64())
        Check $vis "alert window visible"
        Check $topmost "alert window WS_EX_TOPMOST" ("exstyle=0x{0:X}" -f $exStyle)
        Check $isForeground "alert window foreground" ("fg=0x{0:X} alert=0x{1:X}" -f $fg.ToInt64(), $alert.ToInt64())

        [void][SmokeWin32]::PostMessageW($alert, $WM_COMMAND, [IntPtr]1204, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 500
        Check (-not ([SmokeWin32]::IsWindowVisible($alert))) "alert hidden after primary command"
    }

    [void][SmokeWin32]::PostMessageW($panel, $WM_COMMAND, [IntPtr]1004, [IntPtr]::Zero)
    $settings = [IntPtr]::Zero
    $swSet = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swSet.ElapsedMilliseconds -lt 3000) {
        $h = [SmokeWin32]::FindWindowW("PomodoroSettingsWnd", [IntPtr]::Zero)
        if ($h.ToInt64() -ne 0 -and [SmokeWin32]::IsWindowVisible($h)) {
            $settings = $h
            break
        }
        Start-Sleep -Milliseconds 50
    }
    Check ($settings.ToInt64() -ne 0) "settings window visible after command 1004"
    if ($settings.ToInt64() -ne 0) {
        [void][SmokeWin32]::PostMessageW($settings, $WM_COMMAND, [IntPtr]1309, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 400
        Check (-not ([SmokeWin32]::IsWindowVisible($settings))) "settings hidden after cancel command 1309"
    }
} catch {
    Write-Host ("ERROR: " + $_.Exception.Message)
    $script:failed = $true
} finally {
    Stop-App $proc $panel
    Stop-App $proc2 ([IntPtr]::Zero)
    $env:APPDATA = $origAppData
    if (Test-Path -LiteralPath $tmp) {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host ""
Write-Host "== Metrics =="
Write-Host ("startup_ms = {0}" -f $startupMs)
Write-Host ("WorkingSetKB = {0}" -f $workingSetKB)
Write-Host ("PrivateKB = {0}" -f $privateKB)
Write-Host ("exe_bytes = {0}" -f $exeBytes)
if ($script:failed) {
    Write-Host "RESULT: FAIL"
    exit 1
} else {
    Write-Host "RESULT: PASS"
    exit 0
}
