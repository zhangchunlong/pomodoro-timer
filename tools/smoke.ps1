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

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, EntryPoint = "SendMessageW")]
    public static extern IntPtr SendMessageString(IntPtr hWnd, uint Msg, IntPtr wParam, string lParam);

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
$WM_SETTEXT = 0x000C
$WM_KEYDOWN = 0x0100
$WM_APP_SHOW_PANEL = 0x8002
$VK_ESCAPE = 0x1B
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

function Get-IniSetting {
    param(
        [string]$Text,
        [string]$Key
    )
    $m = [regex]::Match($Text, "(?m)^" + [regex]::Escape($Key) + "=(.*?)\r?$")
    if ($m.Success) { return $m.Groups[1].Value }
    return ""
}

$origAppData = $env:APPDATA
$tmp = Join-Path $env:TEMP ("pomodoro-smoke-" + [Guid]::NewGuid().ToString("N"))
$iniPath = Join-Path $tmp "PomodoroTimer\settings.ini"
$procName = [System.IO.Path]::GetFileNameWithoutExtension($ExePath)
$proc = $null
$proc2 = $null
$warm = $null
$warmPanel = [IntPtr]::Zero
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
    $staleProcs = @(Get-Process -Name $procName -ErrorAction SilentlyContinue)
    $stalePanel = [SmokeWin32]::FindWindowW("PomodoroPanelWnd", [IntPtr]::Zero)
    if ($staleProcs.Count -gt 0 -or $stalePanel.ToInt64() -ne 0) {
        throw ("pre-flight: {0} is already running (processes={1}, panel=0x{2:X}); exit it before running smoke" -f $procName, $staleProcs.Count, $stalePanel.ToInt64())
    }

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
        $iniPath,
        $ini + "`r`n",
        (New-Object System.Text.ASCIIEncoding)
    )
    $iniOriginal = [System.IO.File]::ReadAllText($iniPath)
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
    $warmPanel = [IntPtr]::Zero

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

    # Esc must collapse the panel when the WM_KEYDOWN is dispatched to a child
    # control (as happens after any panel button click moves focus to it).
    [void][SmokeWin32]::PostMessageW($panel, $WM_APP_SHOW_PANEL, [IntPtr]::Zero, [IntPtr]::Zero)
    $swEsc = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swEsc.ElapsedMilliseconds -lt 2000 -and -not ([SmokeWin32]::IsWindowVisible($panel))) {
        Start-Sleep -Milliseconds 20
    }
    Check ([SmokeWin32]::IsWindowVisible($panel)) "panel visible after WM_APP_SHOW_PANEL"
    $primaryBtn = [SmokeWin32]::GetDlgItem($panel, 1104)
    [void][SmokeWin32]::PostMessageW($primaryBtn, $WM_KEYDOWN, [IntPtr]$VK_ESCAPE, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 300
    Check (-not ([SmokeWin32]::IsWindowVisible($panel))) "Esc on focused child button hides panel"
    [void][SmokeWin32]::PostMessageW($panel, $WM_APP_SHOW_PANEL, [IntPtr]::Zero, [IntPtr]::Zero)
    $swEsc2 = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swEsc2.ElapsedMilliseconds -lt 2000 -and -not ([SmokeWin32]::IsWindowVisible($panel))) {
        Start-Sleep -Milliseconds 20
    }
    Check ([SmokeWin32]::IsWindowVisible($panel)) "panel visible again after re-show"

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

        # Settings opened while the alert is on screen must be topmost above it.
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
        Check ($settings.ToInt64() -ne 0) "settings window visible over alert after command 1004"
        if ($settings.ToInt64() -ne 0) {
            $setExStyle = [SmokeWin32]::GetWindowLongPtrW($settings, $GWL_EXSTYLE).ToInt64()
            Check ((($setExStyle -band $WS_EX_TOPMOST) -ne 0)) "settings window WS_EX_TOPMOST over alert" ("exstyle=0x{0:X}" -f $setExStyle)
            [void][SmokeWin32]::PostMessageW($settings, $WM_COMMAND, [IntPtr]1309, [IntPtr]::Zero)
            Start-Sleep -Milliseconds 400
            Check (-not ([SmokeWin32]::IsWindowVisible($settings))) "settings hidden after cancel over alert"
        }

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

    # Settings save round-trip via UI (last, so the 1-minute timing above is intact).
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
    Check ($settings.ToInt64() -ne 0) "settings window visible for save round-trip"
    if ($settings.ToInt64() -ne 0) {
        $workEdit = [SmokeWin32]::GetDlgItem($settings, 1301)
        [void][SmokeWin32]::SendMessageString($workEdit, $WM_SETTEXT, [IntPtr]::Zero, "999")
        [void][SmokeWin32]::PostMessageW($settings, $WM_COMMAND, [IntPtr]1308, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 500
        Check (-not ([SmokeWin32]::IsWindowVisible($settings))) "settings hidden after save command 1308"
        $savedIni = [System.IO.File]::ReadAllText($iniPath)
        $savedWork = Get-IniSetting $savedIni "work_minutes"
        Check ($savedWork -eq "180") "settings save clamps work_minutes to 180" ("work_minutes=$savedWork")
        foreach ($key in @("short_break_minutes", "long_break_minutes", "long_break_every", "alert_mode", "sound")) {
            $expected = Get-IniSetting $iniOriginal $key
            $actual = Get-IniSetting $savedIni $key
            Check ($actual -eq $expected) ("settings save keeps " + $key) ("$key=$actual expected=$expected")
        }
    }
} catch {
    Write-Host ("ERROR: " + $_.Exception.Message)
    $script:failed = $true
} finally {
    Stop-App $warm $warmPanel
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
