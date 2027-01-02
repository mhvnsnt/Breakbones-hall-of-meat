[CmdletBinding()]
param(
    [string[]]$AdditionalArguments = @()
)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$gameData = Join-Path $projectRoot 'runtime\game'
$baseExecutable = Join-Path $PSScriptRoot 'skate3.input-lab.base.exe'
$executable = Join-Path $PSScriptRoot 'skate3.exe'
$runtime = Join-Path $PSScriptRoot 'rexruntime.dll'
$pendingExecutable = Join-Path $PSScriptRoot 'skate3.input-lab.next.exe'
$pendingRuntime = Join-Path $PSScriptRoot 'rexruntime.next.dll'
$buildInfoPath = Join-Path $PSScriptRoot 'build-info.json'

function Get-Sha256([string]$Path) {
    $getFileHash = Get-Command Get-FileHash -ErrorAction SilentlyContinue
    if ($null -ne $getFileHash) {
        return (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
    }
    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $algorithm = [System.Security.Cryptography.SHA256]::Create()
        try {
            return ([BitConverter]::ToString(
                $algorithm.ComputeHash($stream)
            )).Replace('-', '')
        } finally {
            $algorithm.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

if (-not (Test-Path -LiteralPath $buildInfoPath -PathType Leaf)) {
    throw "Build manifest is missing: $buildInfoPath"
}
$buildInfo = Get-Content -LiteralPath $buildInfoPath -Raw | ConvertFrom-Json
$expectedExecutableHash = [string]$buildInfo.executable_sha256
$expectedRuntimeHash = [string]$buildInfo.runtime_sha256
if (-not $expectedExecutableHash -or -not $expectedRuntimeHash) {
    throw 'The build manifest does not contain both required SHA-256 hashes.'
}

if (Get-Process -Name 'skate3' -ErrorAction SilentlyContinue) {
    throw 'Skate 3 is already running. Close it before launching the Input Lab build.'
}

# Codex can stage a rebuilt executable and runtime while the old game is still
# running. Apply the pair atomically enough for this local launcher only after
# the process has closed, and verify both before replacing either live file.
$pendingExeExists = Test-Path -LiteralPath $pendingExecutable -PathType Leaf
$pendingRuntimeExists = Test-Path -LiteralPath $pendingRuntime -PathType Leaf
if ($pendingExeExists -or $pendingRuntimeExists) {
    if (-not ($pendingExeExists -and $pendingRuntimeExists)) {
        throw 'The pending Input Lab update is incomplete.'
    }
    if ((Get-Sha256 $pendingExecutable) -ne $expectedExecutableHash) {
        throw 'The pending Input Lab executable failed verification.'
    }
    if ((Get-Sha256 $pendingRuntime) -ne $expectedRuntimeHash) {
        throw 'The pending Input Lab runtime failed verification.'
    }
    Copy-Item -LiteralPath $pendingExecutable -Destination $baseExecutable -Force
    Copy-Item -LiteralPath $pendingRuntime -Destination $runtime -Force
    Remove-Item -LiteralPath $pendingExecutable
    Remove-Item -LiteralPath $pendingRuntime
    Write-Host 'Installed the pending Input Lab telemetry update.'
}

if (-not (Test-Path -LiteralPath $gameData -PathType Container)) {
    throw "Skate 3 game data was not found: $gameData"
}
if (-not (Test-Path -LiteralPath $baseExecutable -PathType Leaf)) {
    throw "Input Lab executable is missing: $baseExecutable"
}
if (-not (Test-Path -LiteralPath $runtime -PathType Leaf)) {
    throw "Input Lab runtime is missing: $runtime"
}
if ((Get-Sha256 $baseExecutable) -ne $expectedExecutableHash) {
    throw 'The Input Lab executable failed verification.'
}
if ((Get-Sha256 $runtime) -ne $expectedRuntimeHash) {
    throw 'The Input Lab runtime failed verification.'
}

# The recomp can patch its executable at runtime. Always launch a fresh copy so
# an earlier run cannot invalidate or partially modify the installed base.
Copy-Item -LiteralPath $baseExecutable -Destination $executable -Force
if ((Get-Sha256 $executable) -ne $expectedExecutableHash) {
    throw 'The refreshed Input Lab executable failed verification.'
}

$launchArguments = @("--game_data_root=`"$gameData`"") + $AdditionalArguments
Start-Process -FilePath $executable `
    -WorkingDirectory $PSScriptRoot `
    -ArgumentList $launchArguments

Write-Host 'Skate 3 Input Lab launched.'
Write-Host 'Direct boot uses native game-state transitions; no controller input or menu clicking is sent.'
