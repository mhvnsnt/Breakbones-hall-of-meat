[CmdletBinding()]
param(
    [ValidateSet('smoke', 'baseline')]
    [string]$Suite = 'smoke',
    [switch]$Build
)

$ErrorActionPreference = 'Stop'
$harnessRoot = Split-Path -Parent $PSScriptRoot
$projectRoot = Split-Path -Parent $harnessRoot
$experimentRunner = Join-Path $PSScriptRoot 'Invoke-Experiment.ps1'
$runsRoot = Join-Path $harnessRoot 'runs'
$indexPath = Join-Path $runsRoot 'index.jsonl'

if ($Build) {
    & (Join-Path $projectRoot 'Build-Recomp.ps1')
}

$manifestNames = switch ($Suite) {
    'smoke' { @('idle', 'ollie', 'kickflip', 'landing') }
    'baseline' {
        @('idle', 'ollie', 'kickflip', 'heelflip', 'near-miss-release',
          'landing')
    }
}

$suiteId = '{0}-{1}' -f
    ([DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')),
    $Suite
$suiteDirectory = Join-Path $runsRoot "suites\$suiteId"
New-Item -ItemType Directory -Path $suiteDirectory -Force | Out-Null
$startedUtc = [DateTime]::UtcNow
$runs = @()

foreach ($name in $manifestNames) {
    $manifest = Join-Path $harnessRoot "experiments\baseline\$name.json"
    & powershell.exe -NoProfile -ExecutionPolicy Bypass `
        -File $experimentRunner -Manifest $manifest
    $exitCode = $LASTEXITCODE
    $indexEntry = $null
    if (Test-Path -LiteralPath $indexPath -PathType Leaf) {
        $lastLine = Get-Content -LiteralPath $indexPath -Tail 1
        if ($lastLine) {
            $indexEntry = $lastLine | ConvertFrom-Json
        }
    }
    $runs += [ordered]@{
        experiment = $name
        exit_code = $exitCode
        outcome = if ($null -ne $indexEntry) {
            [string]$indexEntry.outcome
        } else {
            'missing-result'
        }
        run_id = if ($null -ne $indexEntry) {
            [string]$indexEntry.run_id
        } else {
            $null
        }
        result_path = if ($null -ne $indexEntry) {
            [string]$indexEntry.result_path
        } else {
            $null
        }
    }
}

$failed = @($runs | Where-Object { $_.outcome -ne 'pass' })
$result = [ordered]@{
    schema_version = 1
    suite_id = $suiteId
    suite = $Suite
    started_utc = $startedUtc.ToString('o')
    ended_utc = [DateTime]::UtcNow.ToString('o')
    outcome = if ($failed.Count -eq 0) { 'pass' } else { 'fail' }
    run_count = $runs.Count
    failed_count = $failed.Count
    runs = $runs
}
$resultPath = Join-Path $suiteDirectory 'result.json'
$result | ConvertTo-Json -Depth 8 |
    Set-Content -LiteralPath $resultPath -Encoding UTF8

[ordered]@{
    suite_id = $suiteId
    outcome = $result.outcome
    run_count = $result.run_count
    failed_count = $result.failed_count
    result_path = $resultPath
} | ConvertTo-Json

if ($failed.Count -ne 0) {
    exit 1
}
