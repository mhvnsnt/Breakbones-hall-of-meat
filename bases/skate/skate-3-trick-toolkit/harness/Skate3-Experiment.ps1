[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('set-marker', 'reset', 'run')]
    [string]$Action = 'run',

    [string]$Replay,
    [ValidateRange(250, 10000)][int]$ResetWaitMs = 1800,
    [ValidateRange(100, 10000)][int]$ObservationWaitMs = 1200,
    [string]$ResultsPath = (Join-Path $PSScriptRoot 'results\experiments.jsonl')
)

$ErrorActionPreference = 'Stop'
$client = Join-Path $PSScriptRoot 'Skate3-Input.ps1'

function Invoke-InputLab([string]$InputAction, [string]$Path = $null, [string]$Raw = $null) {
    $arguments = @{ Action = $InputAction }
    if ($Path) { $arguments.Path = $Path }
    if ($Raw) { $arguments.RawCommand = $Raw }
    $response = & $client @arguments
    if ($LASTEXITCODE -and $LASTEXITCODE -ne 0) {
        throw "Input Lab command failed: $InputAction"
    }
    return [string]$response
}

function Invoke-SessionMarkerChord([int]$Mask) {
    # Eight input polls of LB+direction, followed by a neutral settling tail.
    $command = "QUEUE REPLACE $Mask,0,0,0,0,0,0,8;0,0,0,0,0,0,0,30"
    Invoke-InputLab -InputAction raw -Raw $command | Out-Null
}

function Convert-Observation([string]$Response) {
    $result = [ordered]@{}
    foreach ($match in [regex]::Matches($Response, '(?:^OK\s+|\s+)([a-z_]+)=([^ ]*)')) {
        $key = $match.Groups[1].Value
        $value = $match.Groups[2].Value
        if ($value -match '^[01]$') {
            $result[$key] = [bool]([int]$value)
        } elseif ($value -match '^\d+$') {
            $result[$key] = [long]$value
        } elseif ($key -in @('tricks', 'animations')) {
            $result[$key] = if ($value) { @($value -split ',') } else { @() }
        } elseif ($key -eq 'events') {
            $result[$key] = if ($value) { @($value -split '\|') } else { @() }
        } else {
            $result[$key] = $value
        }
    }
    return [pscustomobject]$result
}

switch ($Action) {
    'set-marker' {
        # Skate 3's native Set Session Marker control: LB + D-pad Down.
        Invoke-SessionMarkerChord -Mask 0x0102
        Start-Sleep -Milliseconds 800
        Invoke-InputLab -InputAction disable | Out-Null
        Write-Output 'OK session marker set as experiment baseline'
    }
    'reset' {
        # Skate 3's native Go To Session Marker control: LB + D-pad Up.
        Invoke-SessionMarkerChord -Mask 0x0101
        Start-Sleep -Milliseconds $ResetWaitMs
        Invoke-InputLab -InputAction disable | Out-Null
        Write-Output 'OK returned to experiment baseline'
    }
    'run' {
        if (-not $Replay) {
            throw 'run requires -Replay with a JSON input sequence.'
        }
        $resolvedReplay = (Resolve-Path -LiteralPath $Replay).Path

        # Reset using the game's own session-marker system, then arm observation
        # only after the respawn settles so reset animations are excluded.
        Invoke-SessionMarkerChord -Mask 0x0101
        Start-Sleep -Milliseconds $ResetWaitMs
        Invoke-InputLab -InputAction reset-observation | Out-Null
        Invoke-InputLab -InputAction replay -Path $resolvedReplay | Out-Null
        Start-Sleep -Milliseconds $ObservationWaitMs
        $rawObservation = Invoke-InputLab -InputAction observe
        $rawCoverage = Invoke-InputLab -InputAction coverage
        $rawInputReaders = Invoke-InputLab -InputAction input-readers
        Invoke-InputLab -InputAction disable | Out-Null

        $observation = Convert-Observation $rawObservation
        $coverageMatch = [regex]::Match(
            $rawCoverage,
            '^OK count=(\d+) addresses=(.*)$'
        )
        if (-not $coverageMatch.Success) {
            throw "Malformed coverage response: $rawCoverage"
        }
        $coverageAddresses = if ($coverageMatch.Groups[2].Value) {
            @($coverageMatch.Groups[2].Value -split ',')
        } else {
            @()
        }
        $inputReadersMatch = [regex]::Match(
            $rawInputReaders,
            '^OK count=(\d+) readers=(.*)$'
        )
        if (-not $inputReadersMatch.Success) {
            throw "Malformed input-readers response: $rawInputReaders"
        }
        $inputReaders = @()
        if ($inputReadersMatch.Groups[2].Value) {
            foreach ($encodedReader in
                     ($inputReadersMatch.Groups[2].Value -split ',')) {
                $fields = $encodedReader -split ':', 2
                $inputReaders += [ordered]@{
                    function = $fields[0]
                    channel_mask = [int]$fields[1]
                }
            }
        }
        $record = [ordered]@{
            timestamp_utc = [DateTime]::UtcNow.ToString('o')
            replay = $resolvedReplay
            reset = 'session_marker'
            observation = $observation
            coverage_count = [long]$coverageMatch.Groups[1].Value
            coverage_addresses = $coverageAddresses
            input_reader_count = [long]$inputReadersMatch.Groups[1].Value
            input_readers = $inputReaders
            raw = $rawObservation
        }

        $resultsDirectory = Split-Path -Parent $ResultsPath
        if ($resultsDirectory) {
            New-Item -ItemType Directory -Path $resultsDirectory -Force | Out-Null
        }
        $record | ConvertTo-Json -Depth 8 -Compress |
            Add-Content -LiteralPath $ResultsPath -Encoding UTF8

        $record | ConvertTo-Json -Depth 8
        if (-not $observation.sequence_completed) {
            throw 'The experiment input sequence did not complete.'
        }
    }
}
