param(
    [string]$LogPath = ''
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$srcExe = Join-Path $root 'dist\CheCore.exe'
$runtimeDir = Join-Path $root 'runtime'
$dstExe = Join-Path $runtimeDir 'CheCore.exe'
$bakExe = Join-Path $root 'dist\CheCore.runtime.bak'

function Write-Log([string]$msg) {
    Write-Host $msg
    if (-not [string]::IsNullOrWhiteSpace($LogPath)) {
        Add-Content -Path $LogPath -Value $msg -Encoding UTF8
    }
}

if (-not (Test-Path $srcExe)) {
    throw "Source binary not found: $srcExe"
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if (-not [string]::IsNullOrWhiteSpace($LogPath)) {
        $argList += @('-LogPath', "`"$LogPath`"")
    }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -Wait -PassThru
    exit $p.ExitCode
}

try {
    if (-not [string]::IsNullOrWhiteSpace($LogPath) -and (Test-Path $LogPath)) {
        Remove-Item -Path $LogPath -Force -ErrorAction SilentlyContinue
    }

    Write-Log "DEPLOY_START: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"

    # 1. Identify exact running runtime\CheCore.exe PIDs (never kill by broad pattern)
    $runningPids = @(
        Get-CimInstance Win32_Process -Filter "Name='CheCore.exe'" |
        Where-Object { $_.ExecutablePath -and ($_.ExecutablePath -ieq $dstExe) } |
        Select-Object -ExpandProperty ProcessId
    )

    if ($runningPids.Count -gt 0) {
        Write-Log "OLD_PIDS=$($runningPids -join ',')"

        # Send graceful WM_APP_EXIT_DAEMON (WM_APP + 13 = 0x800D) to remove tray icon cleanly
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class Win32Graceful {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowW(string lpClassName, string lpWindowName);
    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
}
"@
        $hwnd = [Win32Graceful]::FindWindowW('CheCore_Daemon_Wnd', $null)
        if ($hwnd -ne [IntPtr]::Zero) {
            [void][Win32Graceful]::PostMessageW($hwnd, 0x800D, [IntPtr]::Zero, [IntPtr]::Zero)
        }

        $deadline = (Get-Date).AddSeconds(4)
        while ((Get-Date) -lt $deadline) {
            $still = @($runningPids | Where-Object { Get-Process -Id $_ -ErrorAction SilentlyContinue })
            if ($still.Count -eq 0) { break }
            Start-Sleep -Milliseconds 120
        }

        foreach ($pidToStop in $runningPids) {
            if (Get-Process -Id $pidToStop -ErrorAction SilentlyContinue) {
                Stop-Process -Id $pidToStop -Force -ErrorAction SilentlyContinue
            }
        }
        Start-Sleep -Milliseconds 250
    }

    # 2. Backup previous runtime binary and copy new dist binary
    if (Test-Path $dstExe) {
        Copy-Item -Path $dstExe -Destination $bakExe -Force
    }
    Copy-Item -Path $srcExe -Destination $dstExe -Force

    # 3. Verify SHA-256 parity
    $srcHash = (Get-FileHash -Path $srcExe -Algorithm SHA256).Hash
    $dstHash = (Get-FileHash -Path $dstExe -Algorithm SHA256).Hash
    if ($srcHash -ne $dstHash) {
        throw "Hash mismatch after copy: src=$srcHash dst=$dstHash"
    }
    Write-Log "SHA256_OK=$dstHash"

    # 4. Launch upgraded elevated daemon detached via scheduled task (avoids parent job-object lock)
    $taskOk = $false
    try {
        & schtasks.exe /Run /TN "CheCore_AutoStart" | Out-Null
        if ($LASTEXITCODE -eq 0) { $taskOk = $true }
    } catch {}
    if (-not $taskOk) {
        Start-Process -FilePath $dstExe -ArgumentList '--elevated' -WorkingDirectory $runtimeDir
    }
    Start-Sleep -Milliseconds 1800

    $newProcs = @(
        Get-CimInstance Win32_Process -Filter "Name='CheCore.exe'" |
        Where-Object { $_.ExecutablePath -and ($_.ExecutablePath -ieq $dstExe) }
    )
    if ($newProcs.Count -eq 0) {
        throw "New runtime\CheCore.exe process did not stay running after launch."
    }

    foreach ($np in $newProcs) {
        $gp = Get-Process -Id $np.ProcessId -ErrorAction SilentlyContinue
        if ($gp) {
            $wsKb = [math]::Round($gp.WorkingSet64 / 1KB, 1)
            $privKb = [math]::Round($gp.PrivateMemorySize64 / 1KB, 1)
            Write-Log "NEW_PID=$($gp.Id) WS_KB=$wsKb PRIVATE_KB=$privKb HANDLES=$($gp.HandleCount)"
        }
    }
    Write-Log "DEPLOY_OK"
    exit 0
} catch {
    Write-Log "DEPLOY_ERR: $($_.Exception.Message)"
    exit 1
}
