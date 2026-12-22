<#
.SYNOPSIS
    Unified Windows build & environment verification script for RE-VOLT PS2 ENGINE.
.EXAMPLE
    .\build.ps1 -CheckEnv
    .\build.ps1 -Target iso -DeployOPL
#>
[CmdletBinding()]
param(
    [switch]$CheckEnv,
    [ValidateSet('check', 'ps2', 'host-test', 'iso', 'phase2-iso', 'all', 'clean')]
    [string]$Target = 'check',
    [string]$WslDistro = 'Ubuntu-PS2',
    [string]$OplDvdDir = 'C:\PS2SMB\DVD',
    [switch]$DeployOPL,
    [switch]$RunPCSX2
)

$ErrorActionPreference = 'Stop'
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Find-PCSX2 {
    $candidates = @(
        (Get-Command pcsx2-qt -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
        (Get-Command pcsx2 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
        (Join-Path $env:LOCALAPPDATA 'Programs\PCSX2\pcsx2-qt.exe'),
        (Join-Path $env:LOCALAPPDATA 'PCSX2\pcsx2-qt.exe'),
        'C:\Program Files\PCSX2\pcsx2-qt.exe',
        'C:\Program Files (x86)\PCSX2\pcsx2-qt.exe'
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    # Search winget portable packages folder
    $wingetPkgs = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
    if (Test-Path $wingetPkgs) {
        $found = Get-ChildItem -Path $wingetPkgs -Filter 'pcsx2*.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.FullName }
    }
    return $null
}

function Invoke-WslMake([string]$MakeTarget) {
    $wslPath = (wsl -d $WslDistro -- wslpath -u ($ScriptDir -replace '\\', '/')).Trim()
    if (-not $wslPath) {
        throw "Could not resolve WSL path for '$ScriptDir' in distro '$WslDistro'."
    }
    $cmd = "source /etc/profile.d/ps2dev.sh && cd '$wslPath' && make $MakeTarget"
    wsl -d $WslDistro -- bash -lc $cmd
    if ($LASTEXITCODE -ne 0) {
        throw "make $MakeTarget failed with exit code $LASTEXITCODE"
    }
}

if ($CheckEnv -or $Target -eq 'check') {
    Write-Host '=== WINDOWS HOST CHECKS ===' -ForegroundColor Cyan

    # Python
    $py = Get-Command python -ErrorAction SilentlyContinue
    if ($py) {
        $pyVer = (& python --version 2>&1)
        Write-Host "[OK] Python   : $pyVer ($($py.Source))" -ForegroundColor Green
    } else {
        Write-Host '[FAIL] Python not found' -ForegroundColor Red
        exit 1
    }

    # WSL distro
    $distros = (wsl --list --quiet 2>&1) -replace "`0", '' | ForEach-Object { $_.Trim() } | Where-Object { $_ }
    if ($distros -contains $WslDistro) {
        Write-Host "[OK] WSL2     : Distro '$WslDistro' available" -ForegroundColor Green
    } else {
        Write-Host "[FAIL] WSL2 distro '$WslDistro' not found. Installed: $($distros -join ', ')" -ForegroundColor Red
        exit 1
    }

    # OPL SMB DVD directory
    if (Test-Path $OplDvdDir) {
        Write-Host "[OK] OPL SMB  : $OplDvdDir ready" -ForegroundColor Green
    } else {
        Write-Host "[WARN] OPL SMB directory not found: $OplDvdDir" -ForegroundColor Yellow
    }

    # PCSX2
    $pcsx2 = Find-PCSX2
    if ($pcsx2) {
        Write-Host "[OK] PCSX2    : $pcsx2" -ForegroundColor Green
    } else {
        Write-Host '[WARN] PCSX2 executable not detected yet' -ForegroundColor Yellow
    }

    # Disk space
    $freeGB = [math]::Round((Get-PSDrive C).Free / 1GB, 2)
    Write-Host "[INFO] C: Free: $freeGB GB" -ForegroundColor Gray

    Write-Host ''
    Invoke-WslMake 'check-env'
    exit 0
}

Invoke-WslMake $Target

if ($DeployOPL) {
    $isoPath = Join-Path $ScriptDir 'dist\REVOLT_PS2.iso'
    if (Test-Path $isoPath) {
        Copy-Item -Force $isoPath (Join-Path $OplDvdDir 'REVOLT_PS2.iso')
        Write-Host "[OK] Deployed ISO to $OplDvdDir\REVOLT_PS2.iso" -ForegroundColor Green
    } else {
        Write-Host "[WARN] ISO not found at $isoPath" -ForegroundColor Yellow
    }
}

if ($RunPCSX2) {
    $pcsx2 = Find-PCSX2
    $isoPath = Join-Path $ScriptDir 'dist\REVOLT_PS2.iso'
    if ($pcsx2 -and (Test-Path $isoPath)) {
        Start-Process -FilePath $pcsx2 -ArgumentList "`"$isoPath`""
    } else {
        Write-Host '[WARN] Cannot launch PCSX2 (missing executable or ISO).' -ForegroundColor Yellow
    }
}
