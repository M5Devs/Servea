<#
.SYNOPSIS
    Zero-config Windows host bootstrap for Servea.

.DESCRIPTION
    Prepares a Windows 10/11 machine to host a Servea node under WSL2:

      * checks administrator rights and WSL2 support,
      * writes a capped %UserProfile%\.wslconfig so WSL2 cannot starve
        the Windows host of memory or CPUs,
      * keeps the machine awake on AC power,
      * optionally applies safe, CTT-style server debloat after creating a
        System Restore Point.

    Easy mode uses safe defaults. Advanced mode prints the full plan and can
    prompt for custom values before applying anything. -DryRun never changes
    the machine; on non-Windows hosts it exercises the configuration logic
    only, which is how the test suite runs it.

.PARAMETER Mode
    Easy (default) or Advanced.

.PARAMETER MemoryGB
    WSL2 memory cap in GB. 0 selects a host-aware default (half of RAM,
    clamped to 2-16 GB).

.PARAMETER Processors
    Number of logical processors assigned to WSL2. 0 selects half of the
    host processors, clamped to 1-8.

.PARAMETER SwapGB
    WSL2 swap size in GB. 0 (default) disables swap.

.PARAMETER Distro
    WSL2 distribution: auto (default), Debian, Alpine, or Ubuntu. auto picks
    Alpine on hosts with <= 8 GB RAM or <= 4 logical cores, otherwise Debian.

.PARAMETER HostRamGB
    Override host RAM in GB. 0 (default) detects it via CIM. Useful for
    deterministic -DryRun tests.

.PARAMETER HostCores
    Override host logical cores. 0 (default) detects them via CIM. Useful for
    deterministic -DryRun tests.

.PARAMETER Debloat
    Create a System Restore Point, then apply safe server-mode debloat tweaks
    through Chris Titus Tech WinUtil or the built-in fallback. Personal files
    are never touched.

.PARAMETER UseCTT
    Use Chris Titus Tech WinUtil for -Debloat. Defaults to true when -Debloat
    is passed; use -UseCTT:$false to force the built-in fallback.

.PARAMETER DryRun
    Print every planned action without changing the host.

.PARAMETER WslConfigPath
    Override the .wslconfig path (used by tests).

.PARAMETER Yes
    Do not prompt in Advanced mode.

.EXAMPLE
    .\servea-win-prep.ps1 -Mode Easy -MemoryGB 4 -Processors 2

.EXAMPLE
    .\servea-win-prep.ps1 -Mode Advanced -Debloat -DryRun

.NOTES
    SPDX-License-Identifier: GPL-3.0-or-later
#>
[CmdletBinding()]
param(
    [ValidateSet('Easy', 'Advanced')]
    [string]$Mode = 'Easy',

    [ValidateRange(0, 1024)]
    [int]$MemoryGB = 0,

    [ValidateRange(0, 256)]
    [int]$Processors = 0,

    [ValidateRange(0, 64)]
    [int]$SwapGB = 0,

    [ValidateSet('auto', 'Debian', 'Alpine', 'Ubuntu')]
    [string]$Distro = 'auto',

    [ValidateRange(0, 4096)]
    [int]$HostRamGB = 0,

    [ValidateRange(0, 1024)]
    [int]$HostCores = 0,

    [switch]$Debloat,

    [switch]$UseCTT,

    [switch]$DryRun,

    [string]$WslConfigPath = '',

    [switch]$Yes
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$script:OnWindows = ([Environment]::GetEnvironmentVariable('OS') -eq 'Windows_NT')
if ([string]::IsNullOrWhiteSpace($PSScriptRoot)) {
    $script:CTTPresetPath = Join-Path (Split-Path -Parent $PSCommandPath) 'ctt-server-preset.json'
} else {
    $script:CTTPresetPath = Join-Path $PSScriptRoot 'ctt-server-preset.json'
}
if ($Debloat -and -not $PSBoundParameters.ContainsKey('UseCTT')) {
    $UseCTT = $true
}
if ($UseCTT -and -not $Debloat) {
    Write-Warning '-UseCTT has no effect without -Debloat'
}

function Write-Step {
    param([string]$Message)
    Write-Output "[servea] $Message"
}

function Write-Plan {
    param([string]$Message)
    Write-Output "[dry-run] $Message"
}

function Invoke-Planned {
    param(
        [string]$Description,
        [scriptblock]$Action
    )
    if ($DryRun) {
        Write-Plan $Description
    } else {
        Write-Step $Description
        & $Action
    }
}

function Test-IsAdmin {
    if (-not $script:OnWindows) {
        return $false
    }
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-HostRamGB {
    if ($HostRamGB -gt 0) {
        return $HostRamGB
    }
    try {
        $computer = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction Stop
        $gb = [int][math]::Floor($computer.TotalPhysicalMemory / 1GB)
        if ($gb -gt 0) {
            return $gb
        }
    } catch {
        Write-Warning "could not detect host RAM via CIM: $($_.Exception.Message)"
    }
    return 8
}

function Get-HostCores {
    if ($HostCores -gt 0) {
        return $HostCores
    }
    try {
        $processors = Get-CimInstance -ClassName Win32_Processor -ErrorAction Stop
        $total = 0
        foreach ($processor in @($processors)) {
            $count = [int]$processor.NumberOfLogicalProcessors
            if ($count -gt 0) {
                $total += $count
            }
        }
        if ($total -gt 0) {
            return $total
        }
    } catch {
        Write-Warning "could not detect host cores via CIM: $($_.Exception.Message)"
    }
    return [Environment]::ProcessorCount
}

function Resolve-Distro {
    param(
        [string]$Requested,
        [int]$RamGB,
        [int]$Cores
    )
    if ($Requested -ne 'auto') {
        return $Requested
    }
    if ($RamGB -le 8 -or $Cores -le 4) {
        return 'Alpine'
    }
    return 'Debian'
}

function Get-RecommendedMemoryGB {
    param([int]$HostRam = 0)
    if ($HostRam -gt 0) {
        $gb = [int][math]::Floor($HostRam / 2)
    } else {
        try {
            $computer = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction Stop
            $gb = [int][math]::Floor($computer.TotalPhysicalMemory / 1GB / 2)
        } catch {
            return 4
        }
    }
    if ($gb -lt 2) { $gb = 2 }
    if ($gb -gt 16) { $gb = 16 }
    return $gb
}

function Get-RecommendedProcessors {
    param([int]$HostCores = 0)
    if ($HostCores -le 0) {
        $HostCores = [Environment]::ProcessorCount
    }
    $half = [int][math]::Floor($HostCores / 2)
    if ($half -lt 1) { $half = 1 }
    if ($half -gt 8) { $half = 8 }
    return $half
}

function Format-WslSwap {
    param([int]$Swap)
    if ($Swap -eq 0) {
        return '0'
    }
    return "$Swap" + 'GB'
}

function Merge-WslConfig {
    param(
        [string]$Existing,
        [int]$Memory,
        [int]$Cpus,
        [int]$Swap
    )

    $managedKeys = @('memory', 'processors', 'swap')
    $managedLines = @(
        "memory=${Memory}GB",
        "processors=$Cpus",
        ('swap=' + (Format-WslSwap -Swap $Swap))
    )

    $lines = @()
    if (-not [string]::IsNullOrWhiteSpace($Existing)) {
        $lines = $Existing -split "\r?\n"
    }

    $output = New-Object System.Collections.Generic.List[string]
    $inWsl2 = $false
    $foundWsl2 = $false
    $inserted = $false

    foreach ($line in $lines) {
        $trimmed = $line.Trim()
        if ($trimmed -match '^\[(.+)\]$') {
            $section = $Matches[1].Trim().ToLowerInvariant()
            if ($section -eq 'wsl2') {
                $inWsl2 = $true
                $foundWsl2 = $true
                $output.Add($line)
                if (-not $inserted) {
                    foreach ($managed in $managedLines) {
                        $output.Add($managed)
                    }
                    $inserted = $true
                }
                continue
            }
            $inWsl2 = $false
        }
        if ($inWsl2) {
            $key = ''
            if ($trimmed -match '^([^=]+)=') {
                $key = $Matches[1].Trim().ToLowerInvariant()
            }
            if ($managedKeys -contains $key) {
                continue
            }
        }
        $output.Add($line)
    }

    if (-not $foundWsl2) {
        if ($output.Count -gt 0) {
            $output.Add('')
        }
        $output.Add('[wsl2]')
        foreach ($managed in $managedLines) {
            $output.Add($managed)
        }
    }

    while ($output.Count -gt 0 -and [string]::IsNullOrWhiteSpace($output[$output.Count - 1])) {
        $output.RemoveAt($output.Count - 1)
    }

    return (($output -join [Environment]::NewLine) + [Environment]::NewLine)
}

function Set-WslConfigFile {
    param(
        [string]$Path,
        [string]$Content
    )
    $parent = Split-Path -Parent $Path
    if ($parent -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    if (Test-Path -LiteralPath $Path) {
        $backup = $Path + '.servea-backup-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
        Copy-Item -LiteralPath $Path -Destination $backup -Force
        Write-Step "backed up existing .wslconfig to $backup"
    }
    $Content | Set-Content -LiteralPath $Path -Encoding ASCII -NoNewline
    Write-Step "wrote $Path"
}

function Invoke-PowerCfg {
    param([string[]]$Arguments)
    if ($DryRun) {
        Write-Plan ('powercfg ' + ($Arguments -join ' '))
    } else {
        & powercfg @Arguments
    }
}

function Set-RegistryDword {
    param(
        [string]$Path,
        [string]$Name,
        [int]$Value
    )
    if ($DryRun) {
        Write-Plan "Set-ItemProperty $Path $Name=$Value"
        return
    }
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force | Out-Null
    }
    Set-ItemProperty -LiteralPath $Path -Name $Name -Value $Value -Type DWord
}

function Test-Online {
    try {
        try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12 } catch { }
        $request = [System.Net.WebRequest]::Create('https://christitus.com/win')
        $request.Method = 'HEAD'
        $request.Timeout = 5000
        $response = $request.GetResponse()
        $response.Close()
        return $true
    } catch {
        return $false
    }
}

function Get-CTTPreset {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "CTT preset not found: $Path"
    }
    return (Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json)
}

function Invoke-CTT {
    param($Preset)
    $tweaks = @($Preset.WPFTweaks)
    if ($tweaks.Count -eq 0) {
        throw 'CTT preset contains no WPFTweaks entries'
    }
    if ($DryRun) {
        Write-Plan "CTT preset: $script:CTTPresetPath"
        Write-Plan "Invoke-WebRequest -Uri 'https://christitus.com/win' -OutFile <temp> -UseBasicParsing"
        Write-Plan "& <powershell> -NoProfile -ExecutionPolicy Bypass -File <temp> -Config <temp>/ctt-server-preset.json"
        Write-Plan ('CTT WinUtil tweaks: ' + ($tweaks -join ', '))
        return
    }

    $work = Join-Path ([System.IO.Path]::GetTempPath()) ('servea-ctt-' + [guid]::NewGuid().ToString('N'))
    [System.IO.Directory]::CreateDirectory($work) | Out-Null
    $winutil = Join-Path $work 'winutil.ps1'
    $config = Join-Path $work 'ctt-server-preset.json'
    $json = '[' + (($tweaks | ForEach-Object { '"' + $_ + '"' }) -join ',') + ']'
    try {
        Set-Content -LiteralPath $config -Value $json -Encoding ASCII
        try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12 } catch { }
        Write-Step 'downloading Chris Titus Tech WinUtil'
        Invoke-WebRequest -Uri 'https://christitus.com/win' -OutFile $winutil -UseBasicParsing
        $shell = (Get-Process -Id $PID).Path
        Write-Step 'running WinUtil with the Servea server preset'
        & $shell -NoProfile -ExecutionPolicy Bypass -File $winutil -Config $config
        if ($LASTEXITCODE -ne 0) {
            throw "WinUtil exited with code $LASTEXITCODE"
        }
    } finally {
        try { [System.IO.File]::Delete($winutil) } catch { }
        try { [System.IO.File]::Delete($config) } catch { }
        try { [System.IO.Directory]::Delete($work, $false) } catch { }
    }
}

function Invoke-FallbackTweaks {
    param(
        $Preset,
        [string]$Label
    )
    if ($null -eq $Preset) {
        return
    }
    if ($null -ne $Preset.services) {
        foreach ($service in @($Preset.services)) {
            if ([string]::IsNullOrWhiteSpace([string]$service)) {
                continue
            }
            if ($DryRun) {
                Write-Plan "[$Label] Stop-Service $service; Set-Service $service -StartupType Disabled"
            } else {
                Write-Step "[$Label] disabling service $service"
                Stop-Service -Name $service -Force -ErrorAction SilentlyContinue
                Set-Service -Name $service -StartupType Disabled -ErrorAction SilentlyContinue
            }
        }
    }
    if ($null -ne $Preset.registry) {
        foreach ($entry in @($Preset.registry)) {
            if ($null -eq $entry) {
                continue
            }
            Set-RegistryDword -Path ([string]$entry.path) -Name ([string]$entry.name) -Value ([int]$entry.value)
        }
    }
    if ($null -ne $Preset.powercfg) {
        foreach ($action in @($Preset.powercfg)) {
            if ($null -eq $action) {
                continue
            }
            $arguments = @($action | ForEach-Object { [string]$_ })
            Invoke-PowerCfg -Arguments $arguments
        }
    }
}

function Invoke-Debloat {
    Write-Step 'creating a System Restore Point before debloating'
    if ($DryRun) {
        Write-Plan 'Checkpoint-Computer -Description "Servea pre-debloat" -RestorePointType MODIFY_SETTINGS'
    } else {
        try {
            Checkpoint-Computer -Description 'Servea pre-debloat' -RestorePointType 'MODIFY_SETTINGS' -ErrorAction Stop
            Write-Step 'System Restore Point created'
        } catch {
            Write-Warning "could not create a restore point: $($_.Exception.Message)"
        }
    }

    # The fallback data includes AllowTelemetry=0, NoAutoRebootWithLoggedOnUsers=1,
    # GameDVR/Xbox/OneDrive/Background Apps, Storage Sense/Search Indexing, and
    # powercfg /hibernate off. It never deletes personal files.
    $preset = Get-CTTPreset -Path $script:CTTPresetPath
    if ($UseCTT) {
        if ($DryRun) {
            Write-Plan 'would test connectivity to https://christitus.com/win'
            Invoke-CTT -Preset $preset
            Write-Plan 'if offline: apply the built-in server fallback'
            Invoke-FallbackTweaks -Preset $preset.fallback -Label 'fallback'
            Write-Plan 'after CTT: apply the Servea server extras'
            Invoke-FallbackTweaks -Preset $preset.extras -Label 'extras'
        } elseif (Test-Online) {
            try {
                Invoke-CTT -Preset $preset
                Write-Step 'CTT WinUtil preset applied'
                Invoke-FallbackTweaks -Preset $preset.extras -Label 'extras'
            } catch {
                Write-Warning "CTT failed: $($_.Exception.Message); applying the built-in fallback"
                Invoke-FallbackTweaks -Preset $preset.fallback -Label 'fallback'
            }
        } else {
            Write-Step 'offline: applying the built-in server fallback'
            Invoke-FallbackTweaks -Preset $preset.fallback -Label 'fallback'
        }
    } else {
        Write-Step 'CTT disabled; applying the built-in server fallback'
        Invoke-FallbackTweaks -Preset $preset.fallback -Label 'fallback'
    }
}

Write-Step "Servea Windows host bootstrap (mode: $Mode)"
if ($DryRun) {
    Write-Step 'dry-run: no changes will be made'
}

if ([string]::IsNullOrWhiteSpace($WslConfigPath)) {
    $profilePath = [Environment]::GetEnvironmentVariable('USERPROFILE')
    if ([string]::IsNullOrWhiteSpace($profilePath)) {
        $profilePath = [Environment]::GetEnvironmentVariable('HOME')
    }
    if ([string]::IsNullOrWhiteSpace($profilePath)) {
        $profilePath = (Get-Location).Path
    }
    $WslConfigPath = Join-Path $profilePath '.wslconfig'
}

$detectedRamGB = Get-HostRamGB
$detectedCores = Get-HostCores
$ramSource = if ($HostRamGB -gt 0) { 'override' } else { 'detected' }
$coreSource = if ($HostCores -gt 0) { 'override' } else { 'detected' }
Write-Step "host RAM: $detectedRamGB GB ($ramSource)"
Write-Step "host cores: $detectedCores ($coreSource)"
$requestedDistro = $Distro
$Distro = Resolve-Distro -Requested $Distro -RamGB $detectedRamGB -Cores $detectedCores
if ($requestedDistro -eq 'auto') {
    Write-Step "auto-selected WSL distro: $Distro (RAM $detectedRamGB GB, cores $detectedCores)"
} else {
    Write-Step "using explicit WSL distro: $Distro"
}

if ($MemoryGB -le 0) {
    $MemoryGB = Get-RecommendedMemoryGB -HostRam $detectedRamGB
}
if ($Processors -le 0) {
    $Processors = Get-RecommendedProcessors -HostCores $detectedCores
}

if ($Mode -eq 'Advanced') {
    Write-Step 'advanced mode plan:'
    Write-Step ('  distro: ' + $Distro)
    Write-Step ('  memory: ' + $MemoryGB + 'GB')
    Write-Step ('  processors: ' + $Processors)
    Write-Step ('  swap: ' + (Format-WslSwap -Swap $SwapGB))
    Write-Step ('  .wslconfig: ' + $WslConfigPath)
    Write-Step ('  debloat: ' + $Debloat.IsPresent)
    if (-not $DryRun -and -not $Yes -and [Environment]::UserInteractive) {
        $answer = Read-Host 'Apply these settings? [y/N]'
        if ($answer -notmatch '^(y|yes)$') {
            Write-Step 'aborted by user'
            exit 0
        }
        $answer = Read-Host ('MemoryGB [' + $MemoryGB + ']')
        if (-not [string]::IsNullOrWhiteSpace($answer)) { $MemoryGB = [int]$answer }
        $answer = Read-Host ('Processors [' + $Processors + ']')
        if (-not [string]::IsNullOrWhiteSpace($answer)) { $Processors = [int]$answer }
        $answer = Read-Host ('Distro [' + $Distro + ']')
        if (-not [string]::IsNullOrWhiteSpace($answer)) { $Distro = $answer }
        $answer = Read-Host ('SwapGB [' + $SwapGB + ']')
        if (-not [string]::IsNullOrWhiteSpace($answer)) { $SwapGB = [int]$answer }
        $answer = Read-Host ('.wslconfig path [' + $WslConfigPath + ']')
        if (-not [string]::IsNullOrWhiteSpace($answer)) { $WslConfigPath = $answer }
    }
}

if ($script:OnWindows) {
    if (Test-IsAdmin) {
        Write-Step 'administrator privileges confirmed'
    } elseif ($DryRun) {
        Write-Plan 'administrator privileges are required (run PowerShell as Administrator)'
    } else {
        throw 'Run this script from an elevated PowerShell (Administrator).'
    }

    Invoke-Planned -Description 'check WSL status (wsl --status)' -Action { & wsl --status }
    Invoke-Planned -Description 'verify the VirtualMachinePlatform feature' -Action {
        $feature = Get-WindowsOptionalFeature -Online -FeatureName VirtualMachinePlatform -ErrorAction Stop
        if ($feature.State -ne 'Enabled') {
            Write-Warning 'VirtualMachinePlatform is not enabled; enabling it now'
            Enable-WindowsOptionalFeature -Online -FeatureName VirtualMachinePlatform -NoRestart | Out-Null
        }
    }
} else {
    Write-Step 'non-Windows host: skipping administrator and WSL2 checks (dry-run/testing)'
    if ($DryRun) {
        Write-Plan 'wsl --status'
        Write-Plan 'Get-WindowsOptionalFeature -Online -FeatureName VirtualMachinePlatform'
    }
}

$existing = ''
if (Test-Path -LiteralPath $WslConfigPath) {
    $existing = Get-Content -LiteralPath $WslConfigPath -Raw
}
$configContent = Merge-WslConfig -Existing $existing -Memory $MemoryGB -Cpus $Processors -Swap $SwapGB

if ($DryRun) {
    Write-Step ('would write ' + $WslConfigPath + ':')
    Write-Output $configContent
} else {
    Set-WslConfigFile -Path $WslConfigPath -Content $configContent
}

Write-Step 'keeping the host awake on AC power'
Invoke-PowerCfg -Arguments @('/change', 'standby-timeout-ac', '0')
Invoke-PowerCfg -Arguments @('/change', 'hibernate-timeout-ac', '0')
Invoke-PowerCfg -Arguments @('/change', 'disk-timeout-ac', '0')

if ($script:OnWindows) {
    if ($DryRun) {
        Write-Plan 'wsl --update'
        Write-Plan ('wsl --install -d ' + $Distro + ' (if the distro is not installed)')
    } else {
        & wsl --update
        $installed = @(& wsl --list --quiet 2>$null)
        if ($installed -notcontains $Distro) {
            Write-Step ('installing WSL distro ' + $Distro)
            & wsl --install -d $Distro
        } else {
            Write-Step ('WSL distro ' + $Distro + ' is already installed')
        }
    }
} elseif ($DryRun) {
    Write-Plan 'wsl --update'
    Write-Plan ('wsl --install -d ' + $Distro + ' (if the distro is not installed)')
}

if ($Debloat) {
    Invoke-Debloat
} else {
    Write-Step 'debloat not requested; personal files and Windows features were left untouched'
}

Write-Step 'done'
if ($DryRun) {
    Write-Step 'dry-run complete: no changes were made'
}
