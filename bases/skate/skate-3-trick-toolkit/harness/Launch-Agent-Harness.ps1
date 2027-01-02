[CmdletBinding()]
param(
    [ValidateRange(30, 600)]
    [int]$TimeoutSeconds = 180,
    [string[]]$AdditionalArguments = @(),
    [switch]$NoWait
)

$ErrorActionPreference = 'Stop'

$launcher = Join-Path $PSScriptRoot 'Launch-Input-Lab.ps1'
$inputClient = Join-Path $PSScriptRoot 'Skate3-Input.ps1'
$logDirectory = Join-Path $PSScriptRoot 'logs'
$bootId = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')
$bootLog = Join-Path $logDirectory "agent-boot-$bootId.jsonl"

New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null

$launchArguments = @(
    '--skate3_direct_boot',
    '--skate3_demo_path_probe',
    '--skate3_intro_movie_skip'
) + $AdditionalArguments

& $launcher -AdditionalArguments $launchArguments

if ($NoWait) {
    Write-Output "AGENT_LAUNCHED boot_id=$bootId log=$bootLog"
    return
}

function Convert-Status([string]$RawStatus) {
    $fields = [ordered]@{
        timestamp_utc = [DateTime]::UtcNow.ToString('o')
        boot_id = $bootId
        raw = $RawStatus
    }
    foreach ($match in [regex]::Matches($RawStatus, '(?:^OK\s+|\s+)([a-z_]+)=([^ ]*)')) {
        $name = $match.Groups[1].Value
        $value = $match.Groups[2].Value
        if ($value -match '^\d+$') {
            $fields[$name] = [long]$value
        } else {
            $fields[$name] = $value
        }
    }
    return [pscustomobject]$fields
}

$deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
$lastStatus = ''
$readySamples = 0

while ([DateTime]::UtcNow -lt $deadline) {
    try {
        $rawStatus = [string](& $inputClient status)
        $status = Convert-Status $rawStatus
        $status | ConvertTo-Json -Compress |
            Add-Content -LiteralPath $bootLog -Encoding UTF8

        if ($rawStatus -ne $lastStatus) {
            Write-Host $rawStatus
            $lastStatus = $rawStatus
        }

        if ($status.ready -eq 1) {
            $readySamples++
            if ($readySamples -ge 3) {
                & $inputClient disable | Out-Null
                Write-Output "AGENT_READY boot_id=$bootId log=$bootLog status='$rawStatus'"
                return
            }
        } else {
            $readySamples = 0
        }
    } catch {
        $readySamples = 0
    }
    Start-Sleep -Milliseconds 250
}

throw "Agent harness did not reach ready=1 within $TimeoutSeconds seconds. Boot log: $bootLog"
