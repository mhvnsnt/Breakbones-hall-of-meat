[CmdletBinding()]
param(
    [Parameter(Mandatory, Position = 0)]
    [string]$Manifest,
    [switch]$KeepGameRunning
)

$ErrorActionPreference = 'Stop'
$supervisorRoot = $PSScriptRoot
$harnessRoot = Split-Path -Parent $supervisorRoot
$projectRoot = Split-Path -Parent $harnessRoot
$inputClient = Join-Path $harnessRoot 'Skate3-Input.ps1'
$agentLauncher = Join-Path $harnessRoot 'Launch-Agent-Harness.ps1'
$buildScript = Join-Path $projectRoot 'Build-Recomp.ps1'
$runsRoot = Join-Path $harnessRoot 'runs'
$checkpointRoot = Join-Path $supervisorRoot 'checkpoints\last-known-good'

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

function Test-Property($Object, [string]$Name) {
    return $null -ne $Object.PSObject.Properties[$Name]
}

function Assert-Manifest($Value) {
    $required = @(
        'schema_version', 'name', 'build', 'starting_state', 'reset',
        'sequence', 'trace', 'timeouts', 'retry', 'expect'
    )
    foreach ($name in $required) {
        if (-not (Test-Property $Value $name)) {
            throw "Manifest is missing required property '$name'."
        }
    }
    if ([int]$Value.schema_version -ne 1) {
        throw "Unsupported experiment schema version '$($Value.schema_version)'."
    }
    if ([string]$Value.name -notmatch '^[a-z0-9][a-z0-9_-]{0,63}$') {
        throw "Manifest name '$($Value.name)' is not a safe run name."
    }
    if ([string]$Value.build.mode -notin @('current', 'rebuild')) {
        throw "build.mode must be 'current' or 'rebuild'."
    }
    if ([string]$Value.reset.strategy -notin @('none', 'session_marker')) {
        throw "reset.strategy must be 'none' or 'session_marker'."
    }
    foreach ($stateName in @('starting_state', 'required_state')) {
        $state = if ($stateName -eq 'starting_state') {
            $Value.starting_state
        } elseif (Test-Property $Value.reset 'required_state') {
            $Value.reset.required_state
        } else {
            $null
        }
        if ($null -eq $state) {
            continue
        }
        foreach ($field in @(
            'stable_samples', 'sample_interval_ms', 'ready',
            'gameplay_context', 'loading_or_frontend', 'enabled',
            'input_managers_min', 'input_frames_min'
        )) {
            if (-not (Test-Property $state $field)) {
                throw "$stateName is missing required property '$field'."
            }
        }
    }
    if ([int]$Value.retry.boot_attempts -lt 1 -or
        [int]$Value.retry.experiment_attempts -lt 1) {
        throw 'Retry counts must be at least one.'
    }
}

function Resolve-ManifestPath([string]$Reference, [string]$ManifestDirectory) {
    $candidate = if ([System.IO.Path]::IsPathRooted($Reference)) {
        $Reference
    } else {
        Join-Path $ManifestDirectory $Reference
    }
    return (Resolve-Path -LiteralPath $candidate).Path
}

function Convert-KeyValueResponse([string]$Response) {
    $result = [ordered]@{}
    foreach ($match in [regex]::Matches(
        $Response,
        '(?:^OK\s+|\s+)([a-z_]+)=([^ ]*)'
    )) {
        $key = $match.Groups[1].Value
        $text = $match.Groups[2].Value
        if ($text -match '^[01]$') {
            $result[$key] = [int]$text
        } elseif ($text -match '^\d+$') {
            $result[$key] = [long]$text
        } elseif ($key -in @(
            'tricks',
            'animations',
            'trick_sources',
            'trick_contexts',
            'trick_lifecycles',
            'actor_lifecycles',
            'focused_tricks',
            'focused_trick_sources',
            'scoring_events',
            'focused_scoring_events',
            'trick_pipeline_events',
            'local_spatial_samples',
            'animation_loader_registrations',
            'animation_loader_lookup_results',
            'animation_loader_loads',
            'animation_loader_async_paths',
            'animation_loader_completions',
            'playback_data_constructions',
            'playback_data_lookup_results',
            'andale_database_loads',
            'andale_database_contents',
            'custom_animation_asset_results',
            'custom_animation_asset_eval_results',
            'custom_trick_events'
        )) {
            $result[$key] = if ($text) { @($text -split ',') } else { @() }
        } elseif ($key -eq 'events') {
            $result[$key] = if ($text) { @($text -split '\|') } else { @() }
        } else {
            $result[$key] = $text
        }
    }
    return [pscustomobject]$result
}

function Invoke-Input([string]$Action, [string]$Path = $null,
                      [string]$Raw = $null) {
    $arguments = @{ Action = $Action }
    if ($Path) {
        $arguments.Path = $Path
    }
    if ($Raw) {
        $arguments.RawCommand = $Raw
    }
    return [string](& $inputClient @arguments)
}

function Write-JsonLine([string]$Path, $Value) {
    $Value | ConvertTo-Json -Depth 12 -Compress |
        Add-Content -LiteralPath $Path -Encoding UTF8
}

function Stop-Skate3 {
    $processes = @(Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)
    foreach ($process in $processes) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
    if ($processes.Count -gt 0) {
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        while ([DateTime]::UtcNow -lt $deadline -and
               (Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)) {
            Start-Sleep -Milliseconds 100
        }
    }
}

function Get-StringSha256([string]$Text) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($Text)
        return ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-', '')
    } finally {
        $sha.Dispose()
    }
}

function Get-FileRecord([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $null
    }
    $item = Get-Item -LiteralPath $Path
    return [ordered]@{
        path = $item.FullName
        bytes = $item.Length
        sha256 = Get-Sha256 $item.FullName
    }
}

function Get-TreeInventory([string[]]$Roots) {
    $entries = @()
    foreach ($root in $Roots) {
        if (-not (Test-Path -LiteralPath $root -PathType Container)) {
            continue
        }
        foreach ($file in Get-ChildItem -LiteralPath $root -File -Recurse) {
            $entries += [ordered]@{
                path = $file.FullName.Substring($projectRoot.Length + 1)
                bytes = $file.Length
                modified_utc = $file.LastWriteTimeUtc.ToString('o')
            }
        }
    }
    $canonical = ($entries | ForEach-Object {
        "$($_.path)|$($_.bytes)|$($_.modified_utc)"
    }) -join "`n"
    return [ordered]@{
        count = $entries.Count
        metadata_sha256 = Get-StringSha256 $canonical
        entries = $entries
    }
}

function Get-EnvironmentSnapshot {
    $runtimeRoot = Join-Path $projectRoot 'runtime'
    $enabledContentRoots = @(
        Join-Path $runtimeRoot '0000000000000000'
        Join-Path $runtimeRoot 'B13E07DFF9AB6772'
        Join-Path $runtimeRoot 'dlc'
    )
    $sourceStatus = @(& git -C (Join-Path $projectRoot 'recomp') status --short)
    $buildInfoPath = Join-Path $harnessRoot 'build-info.json'
    $buildInfo = Get-Content -LiteralPath $buildInfoPath -Raw | ConvertFrom-Json
    return [ordered]@{
        captured_utc = [DateTime]::UtcNow.ToString('o')
        host = [ordered]@{
            computer_name = $env:COMPUTERNAME
            os_version = [Environment]::OSVersion.VersionString
            powershell = $PSVersionTable.PSVersion.ToString()
        }
        source = [ordered]@{
            commit = [string]$buildInfo.source_commit
            dirty = $sourceStatus.Count -gt 0
            status = $sourceStatus
        }
        build = [ordered]@{
            configuration = [string]$buildInfo.configuration
            built_utc = [string]$buildInfo.built_utc
            executable = Get-FileRecord (Join-Path $harnessRoot 'skate3.input-lab.base.exe')
            runtime = Get-FileRecord (Join-Path $harnessRoot 'rexruntime.dll')
        }
        game_data = [ordered]@{
            default_xex = Get-FileRecord (Join-Path $runtimeRoot 'game\default.xex')
            default_xexp = Get-FileRecord (Join-Path $runtimeRoot 'game\default.xexp')
        }
        graphics_configuration = Get-FileRecord (Join-Path $runtimeRoot 'settings.toml')
        save_and_profile = Get-TreeInventory @(
            (Join-Path $runtimeRoot 'B13E07DFF9AB6772')
        )
        enabled_dlc = Get-TreeInventory $enabledContentRoots
        disabled_dlc = Get-TreeInventory @(
            (Join-Path $runtimeRoot '_DisabledDLC')
        )
    }
}

function Save-KnownGoodCheckpoint {
    New-Item -ItemType Directory -Path $checkpointRoot -Force | Out-Null
    $files = [ordered]@{
        'skate3.input-lab.base.exe' = Join-Path $harnessRoot 'skate3.input-lab.base.exe'
        'rexruntime.dll' = Join-Path $harnessRoot 'rexruntime.dll'
        'build-info.json' = Join-Path $harnessRoot 'build-info.json'
    }
    foreach ($entry in $files.GetEnumerator()) {
        if (-not (Test-Path -LiteralPath $entry.Value -PathType Leaf)) {
            throw "Cannot checkpoint missing harness file: $($entry.Value)"
        }
        Copy-Item -LiteralPath $entry.Value `
            -Destination (Join-Path $checkpointRoot $entry.Key) -Force
    }
}

function Restore-KnownGoodCheckpoint {
    $files = @(
        'skate3.input-lab.base.exe',
        'rexruntime.dll',
        'build-info.json'
    )
    foreach ($file in $files) {
        $source = Join-Path $checkpointRoot $file
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Known-good checkpoint is incomplete: $source"
        }
        Copy-Item -LiteralPath $source `
            -Destination (Join-Path $harnessRoot $file) -Force
    }
    foreach ($pending in @(
        'skate3.input-lab.next.exe',
        'rexruntime.next.dll'
    )) {
        $path = Join-Path $harnessRoot $pending
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            Remove-Item -LiteralPath $path -Force
        }
    }
}

function Test-State($Status, $Requirement) {
    $baseState = (
        [int]$Status.ready -eq [int]$Requirement.ready -and
        [int]$Status.gameplay_context -eq [int]$Requirement.gameplay_context -and
        [int]$Status.loading_or_frontend -eq [int]$Requirement.loading_or_frontend -and
        [int]$Status.enabled -eq [int]$Requirement.enabled -and
        [long]$Status.input_managers -ge [long]$Requirement.input_managers_min -and
        [long]$Status.input_frames -ge [long]$Requirement.input_frames_min
    )
    if (-not $baseState) {
        return $false
    }
    foreach ($field in @('player_state_valid', 'on_ground', 'in_air')) {
        if ((Test-Property $Requirement $field) -and
            [int]$Status.$field -ne [int]$Requirement.$field) {
            return $false
        }
    }
    if (Test-Property $Requirement 'player_state_max_age_frames') {
        if (-not (Test-Property $Status 'input_frame_sequence') -or
            -not (Test-Property $Status 'player_state_frame')) {
            return $false
        }
        $age = [long]$Status.input_frame_sequence -
               [long]$Status.player_state_frame
        if ($age -lt 0 -or
            $age -gt [long]$Requirement.player_state_max_age_frames) {
            return $false
        }
    }
    return $true
}

function Wait-SafeState($Requirement, [int]$TimeoutSeconds,
                        [string]$TelemetryPath, [string]$Phase) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $stable = 0
    $last = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        if (-not (Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)) {
            throw "CRASH: Skate 3 exited while waiting for safe state ($Phase)."
        }
        try {
            $raw = Invoke-Input 'status'
            $last = Convert-KeyValueResponse $raw
            Write-JsonLine $TelemetryPath ([ordered]@{
                timestamp_utc = [DateTime]::UtcNow.ToString('o')
                channel = 'status'
                phase = $Phase
                raw = $raw
                parsed = $last
            })
            if (Test-State $last $Requirement) {
                $stable++
                if ($stable -ge [int]$Requirement.stable_samples) {
                    return $last
                }
            } else {
                $stable = 0
            }
        } catch {
            $stable = 0
        }
        Start-Sleep -Milliseconds ([int]$Requirement.sample_interval_ms)
    }
    $lastJson = if ($null -ne $last) {
        $last | ConvertTo-Json -Compress
    } else {
        'unavailable'
    }
    throw "CONTAMINATED: safe-state predicate failed during $Phase; last=$lastJson"
}

function Invoke-Reset($Reset, [string]$TelemetryPath, [int]$TimeoutSeconds) {
    if ([string]$Reset.strategy -eq 'session_marker') {
        Invoke-Input 'raw' $null `
            'QUEUE REPLACE 257,0,0,0,0,0,0,8;0,0,0,0,0,0,0,30' |
            Out-Null
        Start-Sleep -Milliseconds ([int]$Reset.settle_ms)
        Invoke-Input 'disable' | Out-Null
    }
    if (Test-Property $Reset 'required_state') {
        return Wait-SafeState $Reset.required_state $TimeoutSeconds `
            $TelemetryPath 'post-reset'
    }
    return $null
}

function Convert-Coverage([string]$Raw) {
    $match = [regex]::Match($Raw, '^OK count=(\d+) addresses=(.*)$')
    if (-not $match.Success) {
        throw "Malformed coverage response: $Raw"
    }
    return [ordered]@{
        count = [long]$match.Groups[1].Value
        addresses = if ($match.Groups[2].Value) {
            @($match.Groups[2].Value -split ',')
        } else {
            @()
        }
    }
}

function Convert-InputReaders([string]$Raw) {
    $match = [regex]::Match($Raw, '^OK count=(\d+) readers=(.*)$')
    if (-not $match.Success) {
        throw "Malformed input-readers response: $Raw"
    }
    $readers = @()
    if ($match.Groups[2].Value) {
        foreach ($encoded in $match.Groups[2].Value -split ',') {
            $parts = $encoded -split ':', 2
            $readers += [ordered]@{
                function = $parts[0]
                channel_mask = [int]$parts[1]
            }
        }
    }
    return [ordered]@{
        count = [long]$match.Groups[1].Value
        readers = $readers
    }
}

function Convert-ProcessedInputs([string]$Raw) {
    $match = [regex]::Match($Raw, '^OK count=(\d+) frames=(.*)$')
    if (-not $match.Success) {
        throw "Malformed processed-input response: $Raw"
    }
    $frames = @()
    if ($match.Groups[2].Value) {
        foreach ($encoded in $match.Groups[2].Value -split ',') {
            $parts = $encoded -split ':'
            if ($parts.Count -ne 28) {
                throw "Malformed processed-input frame: $encoded"
            }
            $frames += [ordered]@{
                frame = [long]$parts[0]
                output = $parts[1]
                source = $parts[2]
                changed_mask = $parts[3]
                value_bits = @($parts[4..27])
            }
        }
    }
    return [ordered]@{
        count = [long]$match.Groups[1].Value
        frames = $frames
    }
}

function Convert-TargetTrace([string]$Raw) {
    $match = [regex]::Match($Raw, '^OK count=(\d+) events=(.*)$')
    if (-not $match.Success) {
        throw "Malformed targeted-trace response: $Raw"
    }
    $events = @()
    if ($match.Groups[2].Value) {
        foreach ($encoded in $match.Groups[2].Value -split ',') {
            $parts = $encoded -split ':'
            if ($parts.Count -ne 13) {
                throw "Malformed targeted-trace event: $encoded"
            }
            $events += [ordered]@{
                sequence = [long]$parts[0]
                frame = [long]$parts[1]
                thread = $parts[2]
                function = $parts[3]
                caller = $parts[4]
                arguments = @($parts[5..12])
            }
        }
    }
    return [ordered]@{
        count = [long]$match.Groups[1].Value
        events = $events
    }
}

function Invoke-Capture([string]$Label, [string]$SequencePath, $Config,
                        [string]$TelemetryPath) {
    Invoke-Reset $Config.reset $TelemetryPath `
        ([int]$Config.timeouts.experiment_seconds) | Out-Null
    Invoke-Input 'reset-observation' | Out-Null
    Invoke-Input 'replay' $SequencePath | Out-Null

    $deadline = [DateTime]::UtcNow.AddSeconds(
        [int]$Config.timeouts.experiment_seconds
    )
    $lastProgress = [DateTime]::UtcNow
    [long]$lastPolls = -1
    $observation = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        if (-not (Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)) {
            throw "CRASH: Skate 3 exited during $Label."
        }
        try {
            $rawObservation = Invoke-Input 'observe'
            $observation = Convert-KeyValueResponse $rawObservation
            Write-JsonLine $TelemetryPath ([ordered]@{
                timestamp_utc = [DateTime]::UtcNow.ToString('o')
                channel = 'observation'
                phase = $Label
                raw = $rawObservation
                parsed = $observation
            })
        } catch {
            if (([DateTime]::UtcNow - $lastProgress).TotalSeconds -ge
                [int]$Config.timeouts.heartbeat_seconds) {
                throw "HANG: input-lab heartbeat was unavailable during $Label."
            }
            Start-Sleep -Milliseconds 250
            continue
        }
        if ([long]$observation.polls_consumed -ne $lastPolls) {
            $lastPolls = [long]$observation.polls_consumed
            $lastProgress = [DateTime]::UtcNow
        } elseif ([int]$observation.queue_active -eq 1 -and
                  ([DateTime]::UtcNow - $lastProgress).TotalSeconds -ge
                  [int]$Config.timeouts.heartbeat_seconds) {
            throw "HANG: input polls stopped advancing during $Label."
        }
        if ([int]$observation.sequence_completed -eq 1) {
            break
        }
        Start-Sleep -Milliseconds 250
    }
    if ($null -eq $observation -or
        [int]$observation.sequence_completed -ne 1) {
        throw "TIMEOUT: sequence did not complete during $Label."
    }

    Start-Sleep -Milliseconds ([int]$Config.timeouts.observation_settle_ms)
    $rawFinal = Invoke-Input 'observe'
    $observation = Convert-KeyValueResponse $rawFinal
    $coverage = $null
    $inputReaders = $null
    if ([bool]$Config.trace.coverage) {
        $coverage = Convert-Coverage (Invoke-Input 'coverage')
    }
    if ([bool]$Config.trace.input_readers) {
        $inputReaders = Convert-InputReaders (Invoke-Input 'input-readers')
    }
    $processedInputs = $null
    if ((Test-Property $Config.trace 'processed_inputs') -and
        [bool]$Config.trace.processed_inputs) {
        $processedInputs = Convert-ProcessedInputs (
            Invoke-Input 'processed-inputs'
        )
    }
    $targetTrace = $null
    if (@($Config.trace.functions).Count -gt 0) {
        $targetTrace = Convert-TargetTrace (Invoke-Input 'target-trace')
    }
    Invoke-Input 'disable' | Out-Null
    return [ordered]@{
        label = $Label
        sequence = $SequencePath
        observation = $observation
        coverage = $coverage
        input_readers = $inputReaders
        processed_inputs = $processedInputs
        target_trace = $targetTrace
        raw_observation = $rawFinal
    }
}

function Test-LifecycleSubsequence(
    [string]$Encoded,
    [string[]]$ExpectedStates
) {
    $separator = $Encoded.IndexOf(':')
    if ($separator -lt 0) {
        return $false
    }
    $actualStates = @(
        $Encoded.Substring($separator + 1).Split('>') |
            ForEach-Object { ([string]$_).Split('@')[0] }
    )
    $matchedCount = 0
    foreach ($actualState in $actualStates) {
        if ($matchedCount -lt $ExpectedStates.Count -and
            $actualState -eq $ExpectedStates[$matchedCount]) {
            $matchedCount++
        }
    }
    return $matchedCount -eq $ExpectedStates.Count
}

function Convert-LifecycleExpectation($Expectation) {
    return @($Expectation | ForEach-Object {
        switch ([string]$_) {
            'ground' { 'G' }
            'air' { 'A' }
            default { 'U' }
        }
    })
}

function Get-TrickStateContexts($Observation, [string]$Trick) {
    $prefix = "$Trick@"
    return @(
        @($Observation.trick_contexts) | ForEach-Object {
            $encoded = [string]$_
            if (-not $encoded.StartsWith(
                $prefix,
                [System.StringComparison]::OrdinalIgnoreCase
            )) {
                return
            }
            $fields = $encoded.Split(':')
            if ($fields.Count -ge 3) {
                $fields[2]
            }
        } | Sort-Object -Unique
    )
}

function Get-ScoringStateContexts($Events) {
    return @(
        @($Events) | ForEach-Object {
            $fields = ([string]$_).Split(':')
            if ($fields.Count -ge 4) {
                $fields[3]
            }
        } | Sort-Object -Unique
    )
}

function Get-TrickPipelineMatches($Observation, [string]$Trick) {
    $trickContexts = @(
        Get-TrickStateContexts $Observation $Trick
    )
    $events = @($Observation.trick_pipeline_events | ForEach-Object {
        [string]$_
    })
    $createEvents = @($events | Where-Object { $_.StartsWith('C@') })
    $gestureEvents = @($events | Where-Object { $_.StartsWith('G@') })
    $gestureMatchEvents = @(
        $events | Where-Object { $_.StartsWith('GM@') }
    )
    $mappedGestureDescriptors = @(
        $gestureMatchEvents | ForEach-Object {
            $fields = $_.Split(':')
            if ($fields.Count -ge 15 -and
                $fields[5] -eq $Trick -and
                $fields[6] -eq $Trick) {
                @($fields[9..14]) -join ':'
            }
        } | Sort-Object -Unique
    )
    # A custom input may enter the same native pipeline without a retail
    # hashtable match. GI records identify the exact player-bound synthetic
    # GetGestureIntents result; recover its descriptor from the paired G event
    # instead of requiring a PlayAnimation name or a retail GM event.
    $injectedGestureDescriptors = @(
        $events | Where-Object { $_.StartsWith('GI@') } |
            ForEach-Object {
                $injectionFields = $_.Split(':')
                if ($injectionFields.Count -lt 7 -or
                    $injectionFields[5] -ne 'result' -or
                    $injectionFields[6] -ne $Trick) {
                    return
                }
                $pairedGesture = @(
                    $gestureEvents | Where-Object {
                        $fields = $_.Split(':')
                        $fields.Count -ge 13 -and
                            $fields[0].Split('@')[1] -eq
                                $injectionFields[0].Split('@')[1] -and
                            $fields[1] -eq $injectionFields[1] -and
                            $fields[3] -eq $injectionFields[2] -and
                            $fields[5] -eq $injectionFields[4] -and
                            $fields[6] -eq '1'
                    }
                ) | Select-Object -First 1
                if ($null -ne $pairedGesture) {
                    $pairedFields = ([string]$pairedGesture).Split(':')
                    @($pairedFields[7..12]) -join ':'
                }
            } | Sort-Object -Unique
    )
    $expectedGestureDescriptors = @(
        @($mappedGestureDescriptors) + @($injectedGestureDescriptors) |
            Sort-Object -Unique
    )
    $animationCurrentEvents = @(
        $events | Where-Object { $_.StartsWith('AC@') }
    )
    $animationCompletedEvents = @(
        $events | Where-Object { $_.StartsWith('AD@') }
    )
    $scoreEvents = @($events | Where-Object { $_.StartsWith('S@') })

    return @(
        foreach ($createEvent in $createEvents) {
            $createFields = $createEvent.Split(':')
            if ($createFields.Count -lt 14 -or
                $createFields[7] -ne '1') {
                continue
            }
            $createFrame = [long]($createFields[0].Split('@')[1])
            $descriptor = @($createFields[8..13]) -join ':'
            if ($trickContexts -notcontains $createFields[4] -and
                $expectedGestureDescriptors -notcontains $descriptor) {
                continue
            }
            $gesture = @(
                $gestureEvents | Where-Object {
                    $fields = $_.Split(':')
                    $fields.Count -ge 13 -and
                        $fields[1] -eq '0x82BA1D70' -and
                        $fields[6] -eq '1' -and
                        (@($fields[7..12]) -join ':') -eq $descriptor
                }
            ) | Select-Object -First 1
            $animationCurrent = @(
                $animationCurrentEvents | Where-Object {
                    $fields = $_.Split(':')
                    if ($fields.Count -lt 12 -or
                        (@($fields[6..11]) -join ':') -ne $descriptor) {
                        return $false
                    }
                    $frame = [long]($fields[0].Split('@')[1])
                    return $frame -ge $createFrame -and
                        $frame -le ($createFrame + 4)
                }
            ) | Select-Object -First 1
            $animationCompleted = @(
                $animationCompletedEvents | Where-Object {
                    $fields = $_.Split(':')
                    if ($fields.Count -lt 12 -or
                        (@($fields[6..11]) -join ':') -ne $descriptor) {
                        return $false
                    }
                    $frame = [long]($fields[0].Split('@')[1])
                    return $frame -ge $createFrame -and
                        $frame -le ($createFrame + 4)
                }
            ) | Select-Object -First 1
            if ($null -eq $gesture -or
                $null -eq $animationCurrent -or
                $null -eq $animationCompleted) {
                continue
            }
            $currentFields = ([string]$animationCurrent).Split(':')
            $score = @(
                $scoreEvents | Where-Object {
                    $fields = $_.Split(':')
                    $fields.Count -ge 8 -and
                        $fields[5] -eq $currentFields[3]
                }
            ) | Select-Object -First 1
            if ($null -eq $score) {
                continue
            }
            $scoreFields = ([string]$score).Split(':')
            [pscustomobject]@{
                create_frame = $createFrame
                descriptor = $descriptor
                state_context = $createFields[4]
                phys_out = $currentFields[3]
                air_collector = $scoreFields[6]
                score_holder = $scoreFields[7]
            }
        }
    )
}

function Test-Expectations($Capture, $ControlCapture, $Expect) {
    $failures = @()
    $observation = $Capture.observation
    if ([bool]$Expect.sequence_completed -ne
        ([int]$observation.sequence_completed -eq 1)) {
        $failures += 'sequence_completed'
    }
    $alive = [bool](Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)
    if ([bool]$Expect.process_alive -ne $alive) {
        $failures += 'process_alive'
    }
    if (Test-Property $Expect 'gesture_mapping_initialized') {
        if ([bool]$Expect.gesture_mapping_initialized -ne
            ([int]$observation.gesture_mapping_initialized -eq 1)) {
            $failures += 'gesture_mapping_initialized'
        }
    }
    if (Test-Property $Expect 'gesture_mapping_table_counts') {
        $expectedCounts = @(
            $Expect.gesture_mapping_table_counts | ForEach-Object {
                [string][int]$_
            }
        ) -join ':'
        if ([string]$observation.gesture_mapping_table_counts -ne
            $expectedCounts) {
            $failures += "gesture_mapping_table_counts:$expectedCounts"
        }
    }
    if (Test-Property $Expect 'gesture_mapping_bucket_counts') {
        $expectedBuckets = @(
            $Expect.gesture_mapping_bucket_counts | ForEach-Object {
                [string][int]$_
            }
        ) -join ':'
        if ([string]$observation.gesture_mapping_bucket_counts -ne
            $expectedBuckets) {
            $failures += "gesture_mapping_bucket_counts:$expectedBuckets"
        }
    }
    if (Test-Property $Expect 'ollie_confirmed') {
        if ([bool]$Expect.ollie_confirmed -ne
            ([int]$observation.ollie_confirmed -eq 1)) {
            $failures += 'ollie_confirmed'
        }
    }
    if ((Test-Property $Expect 'trick') -and
        (-not (Test-Property $Expect 'require_animation_trick') -or
         [bool]$Expect.require_animation_trick)) {
        $animationTrick = if (
            Test-Property $Expect 'animation_trick'
        ) {
            [string]$Expect.animation_trick
        } else {
            [string]$Expect.trick
        }
        $expectedPrefix = "$animationTrick@"
        $experimentSources = @(
            @($observation.trick_sources) | Where-Object {
                ([string]$_).StartsWith(
                    $expectedPrefix,
                    [System.StringComparison]::OrdinalIgnoreCase
                )
            }
        )
        if ($experimentSources.Count -eq 0) {
            $failures += "animation_trick:$animationTrick"
        }
        if ((Test-Property $Expect 'control_excludes_expected_trick') -and
            [bool]$Expect.control_excludes_expected_trick -and
            $null -ne $ControlCapture) {
            $controlSources = @(
                @($ControlCapture.observation.trick_sources) | Where-Object {
                    ([string]$_).StartsWith(
                        $expectedPrefix,
                        [System.StringComparison]::OrdinalIgnoreCase
                    )
                }
            )
            $specificSources = @(
                $experimentSources | Where-Object {
                    $controlSources -notcontains $_
                }
            )
            if ($specificSources.Count -eq 0) {
                $failures += "control_contaminated:$animationTrick"
            }
        }
    }
    if (Test-Property $Expect 'focused_tricks_exclude') {
        $focusedTricks = @($observation.focused_tricks)
        foreach ($excludedTrick in @($Expect.focused_tricks_exclude)) {
            if ($focusedTricks -contains [string]$excludedTrick) {
                $failures += "focused_tricks_exclude:$excludedTrick"
            }
        }
    }
    if ((Test-Property $Expect 'focused_scoring_for_expected_trick') -and
        [bool]$Expect.focused_scoring_for_expected_trick) {
        $trickContexts = @(
            Get-TrickStateContexts $observation ([string]$Expect.trick)
        )
        $scoringContexts = @(
            Get-ScoringStateContexts $observation.focused_scoring_events
        )
        $matchingScoringContexts = @(
            $trickContexts | Where-Object { $scoringContexts -contains $_ }
        )
        if ($matchingScoringContexts.Count -eq 0) {
            $failures += "focused_scoring_context:$($Expect.trick)"
        }
        if (
            (Test-Property $Expect 'control_excludes_scoring_context') -and
            [bool]$Expect.control_excludes_scoring_context -and
            $null -ne $ControlCapture
        ) {
            $controlScoringContexts = @(
                Get-ScoringStateContexts (
                    $ControlCapture.observation.focused_scoring_events
                )
            )
            $controlMatches = @(
                $trickContexts | Where-Object {
                    $controlScoringContexts -contains $_
                }
            )
            if ($controlMatches.Count -ne 0) {
                $failures += "control_scoring_context:$($Expect.trick)"
            }
        }
    }
    $intentPipelines = @()
    if ((Test-Property $Expect 'intent_pipeline_for_expected_trick') -and
        [bool]$Expect.intent_pipeline_for_expected_trick) {
        $intentPipelines = @(
            Get-TrickPipelineMatches $observation ([string]$Expect.trick)
        )
        if ($intentPipelines.Count -eq 0) {
            $failures += "intent_pipeline:$($Expect.trick)"
        }
    }
    if (
        (Test-Property $Expect 'animation_completed_transition_for_expected_trick') -and
        [bool]$Expect.animation_completed_transition_for_expected_trick
    ) {
        if ($intentPipelines.Count -eq 0) {
            $intentPipelines = @(
                Get-TrickPipelineMatches $observation ([string]$Expect.trick)
            )
        }
        $expectedDescriptors = @(
            $intentPipelines | ForEach-Object { [string]$_.descriptor } |
                Sort-Object -Unique
        )
        $completedAnimationTransitions = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('AE@') -and
                    $fields.Count -ge 18 -and
                    $fields[5] -eq '1' -and
                    $expectedDescriptors -contains
                        (@($fields[12..17]) -join ':')
            }
        )
        if ($completedAnimationTransitions.Count -eq 0) {
            $failures += "animation_completed_transition:$($Expect.trick)"
        }
    }
    if (
        (Test-Property $Expect 'gesture_mapping_match_for_expected_trick') -and
        [bool]$Expect.gesture_mapping_match_for_expected_trick
    ) {
        $expectedTrick = [string]$Expect.trick
        $mappingMatches = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('GM@') -and
                    $fields.Count -ge 9 -and
                    $fields[5] -eq $expectedTrick -and
                    $fields[6] -eq $expectedTrick
            }
        )
        if ($mappingMatches.Count -eq 0) {
            $failures += "gesture_mapping_match:$expectedTrick"
        }
    }
    if (Test-Property $Expect 'gesture_replacement_enabled') {
        if ([bool]$Expect.gesture_replacement_enabled -ne
            ([int]$observation.gesture_replacement_enabled -eq 1)) {
            $failures += 'gesture_replacement_enabled'
        }
    }
    if ((Test-Property $Expect 'gesture_replacement_from') -or
        (Test-Property $Expect 'gesture_replacement_to')) {
        $expectedFrom = [string]$Expect.gesture_replacement_from
        $expectedTo = [string]$Expect.gesture_replacement_to
        $replacements = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('GR@') -and
                    $fields.Count -ge 6 -and
                    $fields[3] -eq $expectedFrom -and
                    $fields[4] -eq $expectedFrom -and
                    $fields[5] -eq $expectedTo
            }
        )
        if ($replacements.Count -eq 0) {
            $failures += "gesture_replacement:$expectedFrom->$expectedTo"
        }
    }
    if (Test-Property $Expect 'gesture_disable_enabled') {
        if ([bool]$Expect.gesture_disable_enabled -ne
            ([int]$observation.gesture_disable_enabled -eq 1)) {
            $failures += 'gesture_disable_enabled'
        }
    }
    if (Test-Property $Expect 'gesture_disabled_trick') {
        $disabledTrick = [string]$Expect.gesture_disabled_trick
        $disableEvents = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('GD@') -and
                    $fields.Count -ge 6 -and
                    $fields[3] -eq $disabledTrick -and
                    $fields[4] -eq 'DISABLED'
            }
        )
        if ($disableEvents.Count -eq 0) {
            $failures += "gesture_disable:$disabledTrick"
        } else {
            $disabledFrames = @(
                $disableEvents | ForEach-Object {
                    ([string]$_).Split(':')[0].Substring(3)
                }
            )
            $sameFrameCreates = @(
                @($observation.trick_pipeline_events) | Where-Object {
                    $fields = ([string]$_).Split(':')
                    ([string]$_).StartsWith('C@') -and
                        $disabledFrames -contains
                            $fields[0].Substring(2)
                }
            )
            if ($sameFrameCreates.Count -ne 0) {
                $failures += "gesture_disable_created_intent:$disabledTrick"
            }
        }
        $disabledPrefix = "$disabledTrick@"
        $focusedDisabledSources = @(
            @($observation.focused_trick_sources) | Where-Object {
                ([string]$_).StartsWith(
                    $disabledPrefix,
                    [System.StringComparison]::OrdinalIgnoreCase
                )
            }
        )
        if ($focusedDisabledSources.Count -ne 0) {
            $failures += "gesture_disable_observed_trick:$disabledTrick"
        }
    }
    if (Test-Property $Expect 'gesture_override_file_loaded') {
        if ([bool]$Expect.gesture_override_file_loaded -ne
            ([int]$observation.gesture_override_file_loaded -eq 1)) {
            $failures += 'gesture_override_file_loaded'
        }
    }
    if (Test-Property $Expect 'gesture_override_file_status') {
        if ([string]$Expect.gesture_override_file_status -ne
            [string]$observation.gesture_override_file_status) {
            $failures += "gesture_override_file_status:$($Expect.gesture_override_file_status)"
        }
    }
    if (Test-Property $Expect 'gesture_override_rule_count') {
        if ([int]$Expect.gesture_override_rule_count -ne
            [int]$observation.gesture_override_rule_count) {
            $failures += "gesture_override_rule_count:$($Expect.gesture_override_rule_count)"
        }
    }
    if (Test-Property $Expect 'scorable_override_rule_count') {
        if ([int]$Expect.scorable_override_rule_count -ne
            [int]$observation.scorable_override_rule_count) {
            $failures += "scorable_override_rule_count:$($Expect.scorable_override_rule_count)"
        }
    }
    if (Test-Property $Expect 'animation_override_rule_count') {
        if ([int]$Expect.animation_override_rule_count -ne
            [int]$observation.animation_override_rule_count) {
            $failures += "animation_override_rule_count:$($Expect.animation_override_rule_count)"
        }
    }
    if (Test-Property $Expect 'animation_asset_rule_count') {
        if ([int]$Expect.animation_asset_rule_count -ne
            [int]$observation.animation_asset_rule_count) {
            $failures += "animation_asset_rule_count:$($Expect.animation_asset_rule_count)"
        }
    }
    if (Test-Property $Expect 'animation_override_count') {
        if ([int]$Expect.animation_override_count -ne
            [int]$observation.animation_override_count) {
            $failures += "animation_override_count:$($Expect.animation_override_count)"
        }
    }
    if (Test-Property $Expect 'animation_override_count_min') {
        if ([int]$observation.animation_override_count -lt
            [int]$Expect.animation_override_count_min) {
            $failures += "animation_override_count_min:$($Expect.animation_override_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_animation_asset_load_attempt_count_min') {
        if ([int]$observation.custom_animation_asset_load_attempt_count -lt
            [int]$Expect.custom_animation_asset_load_attempt_count_min) {
            $failures += "custom_animation_asset_load_attempt_count_min:$($Expect.custom_animation_asset_load_attempt_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_animation_asset_load_success_count_min') {
        if ([int]$observation.custom_animation_asset_load_success_count -lt
            [int]$Expect.custom_animation_asset_load_success_count_min) {
            $failures += "custom_animation_asset_load_success_count_min:$($Expect.custom_animation_asset_load_success_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_animation_asset_stream_eval_count_min') {
        if ([int]$observation.custom_animation_asset_stream_eval_count -lt
            [int]$Expect.custom_animation_asset_stream_eval_count_min) {
            $failures += "custom_animation_asset_stream_eval_count_min:$($Expect.custom_animation_asset_stream_eval_count_min)"
        }
    }
    if (Test-Property $Expect 'animation_leaf_replacement_rule_count') {
        if ([int]$observation.animation_leaf_replacement_rule_count -ne
            [int]$Expect.animation_leaf_replacement_rule_count) {
            $failures += "animation_leaf_replacement_rule_count:$($Expect.animation_leaf_replacement_rule_count)"
        }
    }
    if (Test-Property $Expect 'animation_leaf_replacement_bind_count') {
        if ([int]$observation.animation_leaf_replacement_bind_count -ne
            [int]$Expect.animation_leaf_replacement_bind_count) {
            $failures += "animation_leaf_replacement_bind_count:$($Expect.animation_leaf_replacement_bind_count)"
        }
    }
    if (Test-Property $Expect 'animation_leaf_replacement_eval_count_min') {
        if ([int]$observation.animation_leaf_replacement_eval_count -lt
            [int]$Expect.animation_leaf_replacement_eval_count_min) {
            $failures += "animation_leaf_replacement_eval_count_min:$($Expect.animation_leaf_replacement_eval_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_animation_asset_loaded_rule') {
        $expectedRule = [string]$Expect.custom_animation_asset_loaded_rule
        $loadedPrefix = "$expectedRule@loaded@"
        if (-not @($observation.custom_animation_asset_results |
                Where-Object {
                    ([string]$_).StartsWith(
                        $loadedPrefix,
                        [StringComparison]::OrdinalIgnoreCase)
                }).Count) {
            $failures += "custom_animation_asset_loaded_rule:$expectedRule"
        }
    }
    if (Test-Property $Expect 'custom_animation_asset_evaluated_rule') {
        $expectedRule = [string]$Expect.custom_animation_asset_evaluated_rule
        $evaluatedPrefix = "$expectedRule@"
        if (-not @($observation.custom_animation_asset_eval_results |
                Where-Object {
                    ([string]$_).StartsWith(
                        $evaluatedPrefix,
                        [StringComparison]::OrdinalIgnoreCase)
                }).Count) {
            $failures += "custom_animation_asset_evaluated_rule:$expectedRule"
        }
    }
    if (Test-Property $Expect 'custom_input_token_insert_count_min') {
        if ([int]$observation.custom_input_token_insert_count -lt
            [int]$Expect.custom_input_token_insert_count_min) {
            $failures += "custom_input_token_insert_count_min:$($Expect.custom_input_token_insert_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_input_token_insert_count') {
        if ([int]$observation.custom_input_token_insert_count -ne
            [int]$Expect.custom_input_token_insert_count) {
            $failures += "custom_input_token_insert_count:$($Expect.custom_input_token_insert_count)"
        }
    }
    if (Test-Property $Expect 'outer_circle_intent_injection_count') {
        if ([int]$observation.outer_circle_intent_injection_count -ne
            [int]$Expect.outer_circle_intent_injection_count) {
            $failures += "outer_circle_intent_injection_count:$($Expect.outer_circle_intent_injection_count)"
        }
    }
    if (Test-Property $Expect 'custom_input_token') {
        $expectedToken = [string]$Expect.custom_input_token
        $customInputEvents = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('CI@') -and
                    $fields.Count -ge 4 -and
                    $fields[2] -eq $expectedToken
            }
        )
        if ($customInputEvents.Count -eq 0) {
            $failures += "custom_input_token:$expectedToken"
        }
    }
    if ((Test-Property $Expect 'custom_input_token_unconsumed') -and
        [bool]$Expect.custom_input_token_unconsumed) {
        $events = @($observation.trick_pipeline_events | ForEach-Object {
            [string]$_
        })
        $customInputFrames = @(
            $events | Where-Object { $_.StartsWith('CI@') } |
                ForEach-Object {
                    [long](($_.Split(':')[0]).Substring(3))
                }
        )
        $downstreamIntentEvents = @(
            $events | Where-Object {
                $event = [string]$_
                if (-not ($event.StartsWith('GM@') -or
                          $event.StartsWith('C@'))) {
                    return $false
                }
                $tagEnd = $event.IndexOf('@') + 1
                $frameEnd = $event.IndexOf(':')
                if ($tagEnd -le 0 -or $frameEnd -le $tagEnd) {
                    return $false
                }
                $frame = [long]$event.Substring(
                    $tagEnd, $frameEnd - $tagEnd)
                return @($customInputFrames | Where-Object {
                    $frame -ge $_ -and $frame -le ($_ + 4)
                }).Count -ne 0
            }
        )
        if ($customInputFrames.Count -eq 0 -or
            $downstreamIntentEvents.Count -ne 0) {
            $failures += 'custom_input_token_unconsumed'
        }
    }
    if (Test-Property $Expect 'custom_trick_consumer_enabled') {
        if ([int][bool]$Expect.custom_trick_consumer_enabled -ne
            [int]$observation.custom_trick_consumer_enabled) {
            $failures += "custom_trick_consumer_enabled:$($Expect.custom_trick_consumer_enabled)"
        }
    }
    if (Test-Property $Expect 'custom_trick_dispatch_enabled') {
        if ([int][bool]$Expect.custom_trick_dispatch_enabled -ne
            [int]$observation.custom_trick_dispatch_enabled) {
            $failures += "custom_trick_dispatch_enabled:$($Expect.custom_trick_dispatch_enabled)"
        }
    }
    if (Test-Property $Expect 'custom_trick_scoring_enabled') {
        if ([int][bool]$Expect.custom_trick_scoring_enabled -ne
            [int]$observation.custom_trick_scoring_enabled) {
            $failures += "custom_trick_scoring_enabled:$($Expect.custom_trick_scoring_enabled)"
        }
    }
    if (Test-Property $Expect 'custom_trick_request_count_min') {
        if ([int]$observation.custom_trick_request_count -lt
            [int]$Expect.custom_trick_request_count_min) {
            $failures += "custom_trick_request_count_min:$($Expect.custom_trick_request_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_request_count') {
        if ([int]$observation.custom_trick_request_count -ne
            [int]$Expect.custom_trick_request_count) {
            $failures += "custom_trick_request_count:$($Expect.custom_trick_request_count)"
        }
    }
    if (Test-Property $Expect 'custom_trick_candidate_count_min') {
        if ([int]$observation.custom_trick_candidate_count -lt
            [int]$Expect.custom_trick_candidate_count_min) {
            $failures += "custom_trick_candidate_count_min:$($Expect.custom_trick_candidate_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_rejected_candidate_count_min') {
        if ([int]$observation.custom_trick_rejected_candidate_count -lt
            [int]$Expect.custom_trick_rejected_candidate_count_min) {
            $failures += "custom_trick_rejected_candidate_count_min:$($Expect.custom_trick_rejected_candidate_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_controller_match_count_min') {
        if ([int]$observation.custom_trick_controller_match_count -lt
            [int]$Expect.custom_trick_controller_match_count_min) {
            $failures += "custom_trick_controller_match_count_min:$($Expect.custom_trick_controller_match_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_dispatch_count') {
        if ([int]$observation.custom_trick_dispatch_count -ne
            [int]$Expect.custom_trick_dispatch_count) {
            $failures += "custom_trick_dispatch_count:$($Expect.custom_trick_dispatch_count)"
        }
    }
    if (Test-Property $Expect 'custom_trick_dispatch_count_min') {
        if ([int]$observation.custom_trick_dispatch_count -lt
            [int]$Expect.custom_trick_dispatch_count_min) {
            $failures += "custom_trick_dispatch_count_min:$($Expect.custom_trick_dispatch_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_evaluation_count_min') {
        if ([int]$observation.custom_trick_evaluation_count -lt
            [int]$Expect.custom_trick_evaluation_count_min) {
            $failures += "custom_trick_evaluation_count_min:$($Expect.custom_trick_evaluation_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_state') {
        if ([string]$observation.custom_trick_state -ne
            [string]$Expect.custom_trick_state) {
            $failures += "custom_trick_state:$($Expect.custom_trick_state)"
        }
    }
    if (Test-Property $Expect 'custom_trick_registry_count_min') {
        if ([int]$observation.custom_trick_registry_count -lt
            [int]$Expect.custom_trick_registry_count_min) {
            $failures += "custom_trick_registry_count_min:$($Expect.custom_trick_registry_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_registry_bind_count_min') {
        if ([int]$observation.custom_trick_registry_bind_count -lt
            [int]$Expect.custom_trick_registry_bind_count_min) {
            $failures += "custom_trick_registry_bind_count_min:$($Expect.custom_trick_registry_bind_count_min)"
        }
    }
    foreach ($property in @(
        'custom_trick_logical_id',
        'custom_trick_retail_proxy_id',
        'custom_trick_definition_name',
        'custom_trick_base_points',
        'custom_trick_board_animation'
    )) {
        if ((Test-Property $Expect $property) -and
            [string]$observation.$property -ne [string]$Expect.$property) {
            $failures += "${property}:$($Expect.$property)"
        }
    }
    if (Test-Property $Expect 'custom_trick_score_committed') {
        if ([int][bool]$Expect.custom_trick_score_committed -ne
            [int]$observation.custom_trick_score_committed) {
            $failures += "custom_trick_score_committed:$($Expect.custom_trick_score_committed)"
        }
    }
    if (Test-Property $Expect 'custom_trick_carrier_bind_count_min') {
        if ([int]$observation.custom_trick_carrier_bind_count -lt
            [int]$Expect.custom_trick_carrier_bind_count_min) {
            $failures += "custom_trick_carrier_bind_count_min:$($Expect.custom_trick_carrier_bind_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_carrier_restore_count_min') {
        if ([int]$observation.custom_trick_carrier_restore_count -lt
            [int]$Expect.custom_trick_carrier_restore_count_min) {
            $failures += "custom_trick_carrier_restore_count_min:$($Expect.custom_trick_carrier_restore_count_min)"
        }
    }
    if (Test-Property $Expect 'score_reward_event_count_min') {
        if ([int]$observation.score_reward_event_count -lt
            [int]$Expect.score_reward_event_count_min) {
            $failures += "score_reward_event_count_min:$($Expect.score_reward_event_count_min)"
        }
    }
    if (Test-Property $Expect 'score_bank_event_count_min') {
        if ([int]$observation.score_bank_event_count -lt
            [int]$Expect.score_bank_event_count_min) {
            $failures += "score_bank_event_count_min:$($Expect.score_bank_event_count_min)"
        }
    }
    if (Test-Property $Expect 'score_grind_exit_event_count_min') {
        if ([int]$observation.score_grind_exit_event_count -lt
            [int]$Expect.score_grind_exit_event_count_min) {
            $failures += "score_grind_exit_event_count_min:$($Expect.score_grind_exit_event_count_min)"
        }
    }
    if (Test-Property $Expect 'score_collector_transition_event_count_min') {
        if ([int]$observation.score_collector_transition_event_count -lt
            [int]$Expect.score_collector_transition_event_count_min) {
            $failures += "score_collector_transition_event_count_min:$($Expect.score_collector_transition_event_count_min)"
        }
    }
    if (Test-Property $Expect 'local_score_collector_transition_event_count_min') {
        if ([int]$observation.local_score_collector_transition_event_count -lt
            [int]$Expect.local_score_collector_transition_event_count_min) {
            $failures += "local_score_collector_transition_event_count_min:$($Expect.local_score_collector_transition_event_count_min)"
        }
    }
    if (Test-Property $Expect 'local_score_grind_exit_event_count_min') {
        if ([int]$observation.local_score_grind_exit_event_count -lt
            [int]$Expect.local_score_grind_exit_event_count_min) {
            $failures += "local_score_grind_exit_event_count_min:$($Expect.local_score_grind_exit_event_count_min)"
        }
    }
    if (Test-Property $Expect 'score_auxiliary_event_count_min') {
        if ([int]$observation.score_auxiliary_event_count -lt
            [int]$Expect.score_auxiliary_event_count_min) {
            $failures += "score_auxiliary_event_count_min:$($Expect.score_auxiliary_event_count_min)"
        }
    }
    if (Test-Property $Expect 'score_reward_events_include') {
        $rewardEvents = [string]$observation.score_reward_events
        foreach ($fragment in @($Expect.score_reward_events_include)) {
            if (-not $rewardEvents.Contains([string]$fragment)) {
                $failures += "score_reward_events_include:$fragment"
            }
        }
    }
    if (Test-Property $Expect 'trick_pipeline_events_include') {
        $pipelineEvents = [string]::Join(',', @($observation.trick_pipeline_events))
        foreach ($fragment in @($Expect.trick_pipeline_events_include)) {
            if (-not $pipelineEvents.Contains([string]$fragment)) {
                $failures += "trick_pipeline_events_include:$fragment"
            }
        }
    }
    if (Test-Property $Expect 'trick_pipeline_events_exclude') {
        $pipelineEvents = [string]::Join(',', @($observation.trick_pipeline_events))
        foreach ($fragment in @($Expect.trick_pipeline_events_exclude)) {
            if ($pipelineEvents.Contains([string]$fragment)) {
                $failures += "trick_pipeline_events_exclude:$fragment"
            }
        }
    }
    if (Test-Property $Expect 'custom_trick_events_include') {
        $customEvents = [string]::Join(',', @($observation.custom_trick_events))
        foreach ($fragment in @($Expect.custom_trick_events_include)) {
            if (-not $customEvents.Contains([string]$fragment)) {
                $failures += "custom_trick_events_include:$fragment"
            }
        }
    }
    if (Test-Property $Expect 'custom_trick_carrier_owned_by_target') {
        $carrierOwnedByTarget =
            [uint64]$observation.custom_trick_carrier_phys_out -ne 0 -and
            [uint64]$observation.custom_trick_carrier_phys_out -eq
                [uint64]$observation.custom_trick_target_entity
        if ([bool]$Expect.custom_trick_carrier_owned_by_target -ne
            $carrierOwnedByTarget) {
            $failures += "custom_trick_carrier_owned_by_target:$($Expect.custom_trick_carrier_owned_by_target)"
        }
    }
    if (Test-Property $Expect 'custom_trick_penalty_observation_count_min') {
        if ([int]$observation.custom_trick_penalty_observation_count -lt
            [int]$Expect.custom_trick_penalty_observation_count_min) {
            $failures += "custom_trick_penalty_observation_count_min:$($Expect.custom_trick_penalty_observation_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_repetition_isolation_count_min') {
        if ([int]$observation.custom_trick_repetition_isolation_count -lt
            [int]$Expect.custom_trick_repetition_isolation_count_min) {
            $failures += "custom_trick_repetition_isolation_count_min:$($Expect.custom_trick_repetition_isolation_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_display_name_apply_count_min') {
        if ([int]$observation.custom_trick_display_name_apply_count -lt
            [int]$Expect.custom_trick_display_name_apply_count_min) {
            $failures += "custom_trick_display_name_apply_count_min:$($Expect.custom_trick_display_name_apply_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_score_commit_count_min') {
        if ([int]$observation.custom_trick_score_commit_count -lt
            [int]$Expect.custom_trick_score_commit_count_min) {
            $failures += "custom_trick_score_commit_count_min:$($Expect.custom_trick_score_commit_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_score_cancel_count_min') {
        if ([int]$observation.custom_trick_score_cancel_count -lt
            [int]$Expect.custom_trick_score_cancel_count_min) {
            $failures += "custom_trick_score_cancel_count_min:$($Expect.custom_trick_score_cancel_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_lifecycle_cancel_count_min') {
        if ([int]$observation.custom_trick_lifecycle_cancel_count -lt
            [int]$Expect.custom_trick_lifecycle_cancel_count_min) {
            $failures += "custom_trick_lifecycle_cancel_count_min:$($Expect.custom_trick_lifecycle_cancel_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_lifecycle_complete_count_min') {
        if ([int]$observation.custom_trick_lifecycle_complete_count -lt
            [int]$Expect.custom_trick_lifecycle_complete_count_min) {
            $failures += "custom_trick_lifecycle_complete_count_min:$($Expect.custom_trick_lifecycle_complete_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_landing_policy_check_count_min') {
        if ([int]$observation.custom_trick_landing_policy_check_count -lt
            [int]$Expect.custom_trick_landing_policy_check_count_min) {
            $failures += "custom_trick_landing_policy_check_count_min:$($Expect.custom_trick_landing_policy_check_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_landing_policy_accept_count_min') {
        if ([int]$observation.custom_trick_landing_policy_accept_count -lt
            [int]$Expect.custom_trick_landing_policy_accept_count_min) {
            $failures += "custom_trick_landing_policy_accept_count_min:$($Expect.custom_trick_landing_policy_accept_count_min)"
        }
    }
    if (Test-Property $Expect 'custom_trick_recovery_start_count_min') {
        if ([int]$observation.custom_trick_recovery_start_count -lt
            [int]$Expect.custom_trick_recovery_start_count_min) {
            $failures += "custom_trick_recovery_start_count_min:$($Expect.custom_trick_recovery_start_count_min)"
        }
    }
    foreach ($property in @(
        'custom_trick_bank_observation_count',
        'custom_trick_bank_commit_count',
        'custom_trick_bank_cancel_count'
    )) {
        $expectProperty = "${property}_min"
        if (Test-Property $Expect $expectProperty) {
            if ([int]$observation.$property -lt
                [int]$Expect.$expectProperty) {
                $failures += "${expectProperty}:$($Expect.$expectProperty)"
            }
        }
    }
    if (Test-Property $Expect 'custom_trick_recovery_complete_count_min') {
        if ([int]$observation.custom_trick_recovery_complete_count -lt
            [int]$Expect.custom_trick_recovery_complete_count_min) {
            $failures += "custom_trick_recovery_complete_count_min:$($Expect.custom_trick_recovery_complete_count_min)"
        }
    }
    if (Test-Property $Expect 'wipeout_requested_true_count_min') {
        if ([int]$observation.wipeout_requested_true_count -lt
            [int]$Expect.wipeout_requested_true_count_min) {
            $failures += "wipeout_requested_true_count_min:$($Expect.wipeout_requested_true_count_min)"
        }
    }
    foreach ($property in @(
        'custom_trick_carrier_retail_id',
        'custom_trick_carrier_restored_points',
        'custom_trick_committed_points',
        'custom_trick_score_state',
        'custom_trick_penalty_adapter_count',
        'custom_trick_penalty_full_count',
        'custom_trick_penalty_half_count',
        'custom_trick_active_display_name',
        'custom_trick_repetition_count',
        'custom_trick_retail_repetition_count_after',
        'custom_trick_observed_retail_repetition_count',
        'custom_trick_landing_policy_accept_count',
        'custom_trick_collision_wipeout_request_count',
        'custom_trick_collision_wipeout_motion_match_count',
        'custom_trick_collision_wipeout_cancel_count',
        'custom_trick_bank_cancel_count',
        'custom_trick_bank_published_reward_bits'
    )) {
        if ((Test-Property $Expect $property) -and
            [string]$observation.$property -ne [string]$Expect.$property) {
            $failures += "${property}:$($Expect.$property)"
        }
    }
    if ((Test-Property $Expect 'animation_override_source_prefix') -or
        (Test-Property $Expect 'animation_override_target_prefix')) {
        $expectedSourcePrefix =
            [string]$Expect.animation_override_source_prefix
        $expectedTargetPrefix =
            [string]$Expect.animation_override_target_prefix
        $animationOverrides = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('AO@') -and
                    $fields.Count -ge 19 -and
                    $fields[5].StartsWith(
                        $expectedSourcePrefix,
                        [System.StringComparison]::Ordinal
                    ) -and
                    $fields[6].StartsWith(
                        $expectedTargetPrefix,
                        [System.StringComparison]::Ordinal
                    )
            }
        )
        if ($animationOverrides.Count -eq 0) {
            $failures += "animation_override:$expectedSourcePrefix->$expectedTargetPrefix"
        }
    }
    if (Test-Property $Expect 'display_name_override_count_min') {
        if ([int]$observation.display_name_override_count -lt
            [int]$Expect.display_name_override_count_min) {
            $failures += "display_name_override_count_min:$($Expect.display_name_override_count_min)"
        }
    }
    if ((Test-Property $Expect 'trick_display_rule') -or
        (Test-Property $Expect 'trick_display_retail_text') -or
        (Test-Property $Expect 'trick_display_final_text')) {
        $expectedDisplayRule = [string]$Expect.trick_display_rule
        $expectedRetailText = [string]$Expect.trick_display_retail_text
        $expectedFinalText = [string]$Expect.trick_display_final_text
        $displayEvents = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('TD@') -and
                    $fields.Count -ge 7 -and
                    $fields[4] -eq $expectedDisplayRule -and
                    $fields[5] -eq $expectedRetailText -and
                    $fields[6] -eq $expectedFinalText
            }
        )
        if ($displayEvents.Count -eq 0) {
            $failures += "trick_display:$expectedDisplayRule/$expectedRetailText->$expectedFinalText"
        }
    }
    if ((Test-Property $Expect 'scorable_start_name') -or
        (Test-Property $Expect 'scorable_start_id') -or
        (Test-Property $Expect 'scorable_start_base_points')) {
        $expectedName = [string]$Expect.scorable_start_name
        $expectedScorableId =
            '0x{0:X}' -f [uint32]$Expect.scorable_start_id
        $expectedBasePoints =
            '0x{0:X}' -f [uint32]$Expect.scorable_start_base_points
        $scorableStarts = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('SC@') -and
                    $fields.Count -ge 37 -and
                    $fields[3] -eq $expectedName -and
                    $fields[11] -eq $expectedBasePoints -and
                    $fields[13] -eq $expectedScorableId -and
                    $fields[36] -eq '1'
            }
        )
        if ($scorableStarts.Count -eq 0) {
            $failures += "scorable_start:$expectedName/$expectedScorableId/$expectedBasePoints"
        }
    }
    if ((Test-Property $Expect 'scorable_override_rule') -or
        (Test-Property $Expect 'scorable_override_from_points') -or
        (Test-Property $Expect 'scorable_override_to_points')) {
        $expectedRule = [string]$Expect.scorable_override_rule
        $expectedFromPoints =
            '0x{0:X}' -f [uint32]$Expect.scorable_override_from_points
        $expectedToPoints =
            '0x{0:X}' -f [uint32]$Expect.scorable_override_to_points
        $scorableOverrides = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('SO@') -and
                    $fields.Count -ge 6 -and
                    $fields[3] -eq $expectedRule -and
                    $fields[4] -eq $expectedFromPoints -and
                    $fields[5] -eq $expectedToPoints
            }
        )
        if ($scorableOverrides.Count -eq 0) {
            $failures += "scorable_override:$expectedRule/$expectedFromPoints->$expectedToPoints"
        }
    }
    if (Test-Property $Expect 'completed_scorable_id') {
        if ($intentPipelines.Count -eq 0) {
            $intentPipelines = @(
                Get-TrickPipelineMatches $observation ([string]$Expect.trick)
            )
        }
        $expectedId = '0x{0:X}' -f [uint32]$Expect.completed_scorable_id
        $expectedValue = if (
            Test-Property $Expect 'completed_scorable_value'
        ) {
            '0x{0:X}' -f [uint32]$Expect.completed_scorable_value
        } else {
            $null
        }
        $pipelineEvents = @(
            $observation.trick_pipeline_events | ForEach-Object {
                [string]$_
            }
        )
        $completionMatched = $false
        foreach ($pipeline in $intentPipelines) {
            $collector = [string]$pipeline.air_collector
            $holder = [string]$pipeline.score_holder
            $start = @(
                $pipelineEvents | Where-Object {
                    $fields = $_.Split(':')
                    $_.StartsWith('A+@') -and
                        $fields.Count -ge 4 -and
                        $fields[2] -eq $collector -and
                        $fields[3] -eq $expectedId
                }
            )
            $record = @(
                $pipelineEvents | Where-Object {
                    $fields = $_.Split(':')
                    $_.StartsWith('HR@') -and
                        $fields.Count -ge 6 -and
                        $fields[2] -eq $holder -and
                        $fields[4] -eq $expectedId -and
                        $fields[5] -eq '1' -and
                        ($null -eq $expectedValue -or
                         ($fields.Count -ge 7 -and
                          $fields[6] -eq $expectedValue))
                }
            )
            $end = @(
                $pipelineEvents | Where-Object {
                    $fields = $_.Split(':')
                    $_.StartsWith('HE@') -and
                        $fields.Count -ge 4 -and
                        $fields[2] -eq $holder -and
                        $fields[3] -eq $expectedId
                }
            )
            $cancel = @(
                $pipelineEvents | Where-Object {
                    $fields = $_.Split(':')
                    $_.StartsWith('HX@') -and
                        $fields.Count -ge 5 -and
                        $fields[2] -eq $holder -and
                        $fields[4] -eq $expectedId
                }
            )
            if ($start.Count -gt 0 -and
                $record.Count -gt 0 -and
                $end.Count -gt 0 -and
                $cancel.Count -eq 0) {
                $completionMatched = $true
                break
            }
        }
        if (-not $completionMatched) {
            $suffix = if ($null -ne $expectedValue) {
                "/$expectedValue"
            } else {
                ''
            }
            $failures += "completed_scorable_id:$expectedId$suffix"
        }
    }
    if (Test-Property $Expect 'cancelled_scorable_id') {
        if ($intentPipelines.Count -eq 0) {
            $intentPipelines = @(
                Get-TrickPipelineMatches $observation ([string]$Expect.trick)
            )
        }
        $expectedCancelledId =
            '0x{0:X}' -f [uint32]$Expect.cancelled_scorable_id
        $cancelMatched = $false
        foreach ($pipeline in $intentPipelines) {
            $holder = [string]$pipeline.score_holder
            $cancelEvents = @(
                @($observation.trick_pipeline_events) | Where-Object {
                    $fields = ([string]$_).Split(':')
                    ([string]$_).StartsWith('HX@') -and
                        $fields.Count -ge 6 -and
                        $fields[2] -eq $holder -and
                        $fields[4] -eq $expectedCancelledId -and
                        $fields[5] -eq '1'
                }
            )
            if ($cancelEvents.Count -gt 0) {
                $cancelMatched = $true
                break
            }
        }
        if (-not $cancelMatched) {
            $failures += "cancelled_scorable_id:$expectedCancelledId"
        }
    }
    if (
        (Test-Property $Expect 'focused_intent_excludes_calibration_trick') -and
        [bool]$Expect.focused_intent_excludes_calibration_trick
    ) {
        $calibrationContexts = @(
            Get-TrickStateContexts $observation (
                [string]$Expect.calibration_trick
            )
        )
        $matchingCreates = @(
            @($observation.trick_pipeline_events) | Where-Object {
                $fields = ([string]$_).Split(':')
                ([string]$_).StartsWith('C@') -and
                    $fields.Count -ge 8 -and
                    $fields[7] -eq '1' -and
                    $calibrationContexts -contains $fields[4]
            }
        )
        if ($matchingCreates.Count -ne 0) {
            $failures += 'focused_intent_on_calibration_trick'
        }
    }
    if ((Test-Property $Expect 'no_trick') -and [bool]$Expect.no_trick) {
        if (@($observation.tricks).Count -ne 0) {
            $failures += 'no_trick'
        }
    }
    if (Test-Property $Expect 'calibration_trick') {
        $calibrationPrefix = "$([string]$Expect.calibration_trick)@"
        $calibrationSources = @(
            @($observation.trick_sources) | Where-Object {
                ([string]$_).StartsWith(
                    $calibrationPrefix,
                    [System.StringComparison]::OrdinalIgnoreCase
                )
            }
        )
        if ($calibrationSources.Count -eq 0) {
            $failures += "calibration_trick:$($Expect.calibration_trick)"
        } elseif (
            (Test-Property $Expect 'no_focused_trick_on_calibration_source') -and
            [bool]$Expect.no_focused_trick_on_calibration_source
        ) {
            $calibrationControllers = @(
                $calibrationSources | ForEach-Object {
                    ([string]$_).Substring(([string]$_).IndexOf('@') + 1)
                }
            )
            $contaminatingFocusedSources = @(
                @($observation.focused_trick_sources) | Where-Object {
                    $source = [string]$_
                    $separator = $source.IndexOf('@')
                    $separator -ge 0 -and
                        $calibrationControllers -contains
                            $source.Substring($separator + 1)
                }
            )
            if ($contaminatingFocusedSources.Count -ne 0) {
                $failures += 'focused_trick_on_calibration_source'
            }
        }
    }
    if (Test-Property $Expect 'trick_lifecycle') {
        $expectedStates = @(Convert-LifecycleExpectation $Expect.trick_lifecycle)
        $expectedPrefix = "$([string]$Expect.trick)@"
        $matchingLifecycle = $false
        foreach ($encoded in @($observation.trick_lifecycles)) {
            if (-not ([string]$encoded).StartsWith(
                $expectedPrefix,
                [System.StringComparison]::OrdinalIgnoreCase
            )) {
                continue
            }
            if (Test-LifecycleSubsequence ([string]$encoded) $expectedStates) {
                $matchingLifecycle = $true
                break
            }
        }
        if (-not $matchingLifecycle) {
            $failures += "trick_lifecycle:$(
                @($Expect.trick_lifecycle) -join '>'
            )"
        }
    }
    if (Test-Property $Expect 'actor_lifecycle') {
        $expectedStates = @(Convert-LifecycleExpectation $Expect.actor_lifecycle)
        $matchingActors = @(
            foreach ($encoded in @($observation.actor_lifecycles)) {
                if (Test-LifecycleSubsequence ([string]$encoded) $expectedStates) {
                    ([string]$encoded).Split(':')[0]
                }
            }
        )
        if ($matchingActors.Count -eq 0) {
            $failures += "actor_lifecycle:$(
                @($Expect.actor_lifecycle) -join '>'
            )"
        } elseif (
            (Test-Property $Expect 'control_excludes_actor_lifecycle') -and
            [bool]$Expect.control_excludes_actor_lifecycle -and
            $null -ne $ControlCapture
        ) {
            $controlExcludes = $false
            foreach ($actor in $matchingActors) {
                $controlLifecycle = @(
                    @($ControlCapture.observation.actor_lifecycles) |
                        Where-Object {
                            ([string]$_).StartsWith(
                                "$actor`:",
                                [System.StringComparison]::OrdinalIgnoreCase
                            )
                        }
                ) | Select-Object -First 1
                if ($null -ne $controlLifecycle -and
                    -not (Test-LifecycleSubsequence (
                        [string]$controlLifecycle
                    ) $expectedStates)) {
                    $controlExcludes = $true
                    break
                }
            }
            if (-not $controlExcludes) {
                $failures += 'control_actor_lifecycle_contaminated'
            }
        }
    }
    foreach ($assertion in @(
        @{
            name = 'processed_nonzero_channels'
            capture = $Capture
        },
        @{
            name = 'control_processed_nonzero_channels'
            capture = $ControlCapture
        }
    )) {
        if (-not (Test-Property $Expect $assertion.name)) {
            continue
        }
        if ($null -eq $assertion.capture -or
            $null -eq $assertion.capture.processed_inputs) {
            $failures += "$($assertion.name):missing"
            continue
        }
        $actual = [System.Collections.Generic.SortedSet[int]]::new()
        foreach ($frame in @($assertion.capture.processed_inputs.frames)) {
            for ($channel = 0; $channel -lt 24; $channel++) {
                if ([string]$frame.value_bits[$channel] -notmatch
                    '^0x0+$') {
                    [void]$actual.Add($channel)
                }
            }
        }
        $expected = @($Expect.($assertion.name) | ForEach-Object {
            [int]$_
        } | Sort-Object -Unique)
        if (($actual -join ',') -ne ($expected -join ',')) {
            $failures += '{0}:expected={1}:actual={2}' -f
                $assertion.name, ($expected -join ','), ($actual -join ',')
        }
    }
    return $failures
}

function Compare-Captures($ControlCapture, $ExperimentCapture) {
    if ($null -eq $ControlCapture -or $null -eq $ExperimentCapture -or
        $null -eq $ControlCapture.coverage -or
        $null -eq $ExperimentCapture.coverage) {
        return $null
    }
    $controlSet = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::OrdinalIgnoreCase
    )
    foreach ($address in @($ControlCapture.coverage.addresses)) {
        [void]$controlSet.Add([string]$address)
    }
    $experimentOnly = @()
    $shared = 0
    foreach ($address in @($ExperimentCapture.coverage.addresses)) {
        if ($controlSet.Contains([string]$address)) {
            $shared++
        } else {
            $experimentOnly += [string]$address
        }
    }
    return [ordered]@{
        control_coverage_count = @($ControlCapture.coverage.addresses).Count
        experiment_coverage_count =
            @($ExperimentCapture.coverage.addresses).Count
        shared_coverage_count = $shared
        experiment_only_count = $experimentOnly.Count
        experiment_only_addresses = $experimentOnly
    }
}

function Get-FailureOutcome([string]$Message) {
    foreach ($candidate in @('CRASH', 'HANG', 'TIMEOUT', 'CONTAMINATED')) {
        if ($Message.StartsWith("$candidate`:")) {
            return $candidate.ToLowerInvariant()
        }
    }
    return 'error'
}

$resolvedManifest = (Resolve-Path -LiteralPath $Manifest).Path
$manifestDirectory = Split-Path -Parent $resolvedManifest
$config = Get-Content -LiteralPath $resolvedManifest -Raw | ConvertFrom-Json
Assert-Manifest $config
$sequencePath = Resolve-ManifestPath ([string]$config.sequence) $manifestDirectory
$controlSequencePath = if (Test-Property $config 'control_sequence') {
    Resolve-ManifestPath ([string]$config.control_sequence) $manifestDirectory
} else {
    $null
}

$runId = '{0}-{1}-{2}' -f
    ([DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')),
    ([string]$config.name),
    ([Guid]::NewGuid().ToString('N').Substring(0, 8))
$runDirectory = Join-Path $runsRoot $runId
$telemetryPath = Join-Path $runDirectory 'telemetry.jsonl'
$resultPath = Join-Path $runDirectory 'result.json'
New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
Copy-Item -LiteralPath $resolvedManifest `
    -Destination (Join-Path $runDirectory 'manifest.json')

$startedUtc = [DateTime]::UtcNow
$outcome = 'error'
$failure = $null
$captures = @()
$attempts = @()
$environment = $null

try {
    Stop-Skate3
    Save-KnownGoodCheckpoint
    if ([string]$config.build.mode -eq 'rebuild') {
        try {
            & $buildScript
        } catch {
            Restore-KnownGoodCheckpoint
            throw "BUILD: rebuild failed and the known-good harness was restored: $($_.Exception.Message)"
        }
    }
    $environment = Get-EnvironmentSnapshot
    $environment | ConvertTo-Json -Depth 12 |
        Set-Content -LiteralPath (Join-Path $runDirectory 'environment.json') `
            -Encoding UTF8

    $launched = $false
    for ($bootAttempt = 1;
         $bootAttempt -le [int]$config.retry.boot_attempts;
         $bootAttempt++) {
        try {
            Stop-Skate3
            $launchArguments = @($config.build.launch_arguments) +
                @($config.build.feature_flags)
            $launchOutput = @(& $agentLauncher `
                -TimeoutSeconds ([int]$config.timeouts.boot_seconds) `
                -AdditionalArguments $launchArguments)
            $attempts += [ordered]@{
                kind = 'boot'
                attempt = $bootAttempt
                outcome = 'pass'
                output = $launchOutput
            }
            $launched = $true
            break
        } catch {
            $attempts += [ordered]@{
                kind = 'boot'
                attempt = $bootAttempt
                outcome = Get-FailureOutcome $_.Exception.Message
                message = $_.Exception.Message
            }
            Stop-Skate3
            if ($bootAttempt -eq [int]$config.retry.boot_attempts) {
                Restore-KnownGoodCheckpoint
                throw "BOOT: all boot attempts failed; known-good harness restored: $($_.Exception.Message)"
            }
        }
    }
    if (-not $launched) {
        throw 'BOOT: launcher returned without a running game.'
    }

    # The launcher may atomically install a pending build after the initial
    # preflight snapshot. Refresh hashes here so every successful run records
    # the executable and runtime that are actually running.
    $environment = Get-EnvironmentSnapshot
    $environment | ConvertTo-Json -Depth 12 |
        Set-Content -LiteralPath (Join-Path $runDirectory 'environment.json') `
            -Encoding UTF8

    Invoke-Input 'disable' | Out-Null
    if (@($config.trace.functions).Count -gt 0) {
        & $inputClient -Action trace-config `
            -Addresses @($config.trace.functions) | Out-Null
    }
    Wait-SafeState $config.starting_state `
        ([int]$config.timeouts.experiment_seconds) $telemetryPath 'initial' |
        Out-Null

    $experimentPassed = $false
    for ($experimentAttempt = 1;
         $experimentAttempt -le [int]$config.retry.experiment_attempts;
         $experimentAttempt++) {
        $attemptCaptures = @()
        try {
            if ($controlSequencePath) {
                $attemptCaptures += Invoke-Capture 'control' `
                    $controlSequencePath $config $telemetryPath
            }
            $experimentCapture = Invoke-Capture 'experiment' `
                $sequencePath $config $telemetryPath
            $attemptCaptures += $experimentCapture
            $controlCapture = if ($controlSequencePath) {
                $attemptCaptures[0]
            } else {
                $null
            }
            $expectationFailures = @(
                Test-Expectations $experimentCapture $controlCapture `
                    $config.expect
            )
            if ($expectationFailures.Count -gt 0) {
                throw "EXPECTATION: failed checks: $($expectationFailures -join ', ')"
            }
            $captures = $attemptCaptures
            $attempts += [ordered]@{
                kind = 'experiment'
                attempt = $experimentAttempt
                outcome = 'pass'
            }
            $experimentPassed = $true
            break
        } catch {
            if ($attemptCaptures.Count -gt 0) {
                $captures = $attemptCaptures
            }
            $attempts += [ordered]@{
                kind = 'experiment'
                attempt = $experimentAttempt
                outcome = Get-FailureOutcome $_.Exception.Message
                message = $_.Exception.Message
            }
            try {
                Invoke-Input 'disable' | Out-Null
            } catch {
            }
            if (-not (Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)) {
                throw
            }
            if ($experimentAttempt -eq [int]$config.retry.experiment_attempts) {
                throw
            }
        }
    }
    if (-not $experimentPassed) {
        throw 'EXPERIMENT: attempts exhausted without a passing capture.'
    }
    $outcome = 'pass'
} catch {
    $failure = $_.Exception.Message
    $outcome = Get-FailureOutcome $failure
} finally {
    try {
        Invoke-Input 'disable' | Out-Null
    } catch {
    }
    $processAliveBeforeCleanup =
        [bool](Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)
    if (-not $KeepGameRunning) {
        Stop-Skate3
    }
    $endedUtc = [DateTime]::UtcNow
    $recentDumps = @(
        Get-ChildItem -LiteralPath $harnessRoot -Filter '*.dmp' -File -Recurse `
            -ErrorAction SilentlyContinue |
            Where-Object { $_.LastWriteTimeUtc -ge $startedUtc } |
            Select-Object -ExpandProperty FullName
    )
    $recentLogs = @(
        Get-ChildItem -LiteralPath (Join-Path $harnessRoot 'logs') -File `
            -ErrorAction SilentlyContinue |
            Where-Object { $_.LastWriteTimeUtc -ge $startedUtc } |
            Select-Object -ExpandProperty FullName
    )
    $controlForComparison = @(
        $captures | Where-Object { $_.label -eq 'control' }
    ) | Select-Object -First 1
    $experimentForComparison = @(
        $captures | Where-Object { $_.label -eq 'experiment' }
    ) | Select-Object -First 1
    $comparison = Compare-Captures $controlForComparison `
        $experimentForComparison
    $result = [ordered]@{
        schema_version = 1
        run_id = $runId
        experiment = [string]$config.name
        outcome = $outcome
        failure = $failure
        started_utc = $startedUtc.ToString('o')
        ended_utc = $endedUtc.ToString('o')
        duration_seconds = [Math]::Round(
            ($endedUtc - $startedUtc).TotalSeconds, 3
        )
        manifest_path = $resolvedManifest
        run_directory = $runDirectory
        environment_path = Join-Path $runDirectory 'environment.json'
        telemetry_path = $telemetryPath
        process_alive_before_cleanup = $processAliveBeforeCleanup
        process_alive_after_cleanup =
            [bool](Get-Process -Name 'skate3' -ErrorAction SilentlyContinue)
        attempts = $attempts
        captures = $captures
        comparison = $comparison
        artifacts = [ordered]@{
            logs = $recentLogs
            minidumps = $recentDumps
        }
        build = if ($null -ne $environment) { $environment.build } else { $null }
    }
    $result | ConvertTo-Json -Depth 16 |
        Set-Content -LiteralPath $resultPath -Encoding UTF8
    $indexPath = Join-Path $runsRoot 'index.jsonl'
    Write-JsonLine $indexPath ([ordered]@{
        run_id = $runId
        experiment = [string]$config.name
        outcome = $outcome
        started_utc = $startedUtc.ToString('o')
        duration_seconds = $result.duration_seconds
        source_commit = if ($null -ne $environment) {
            $environment.source.commit
        } else {
            $null
        }
        executable_sha256 = if ($null -ne $environment) {
            $environment.build.executable.sha256
        } else {
            $null
        }
        result_path = $resultPath
    })
}

$summary = [ordered]@{
    schema_version = 1
    run_id = $runId
    experiment = [string]$config.name
    outcome = $outcome
    failure = $failure
    duration_seconds = $result.duration_seconds
    result_path = $resultPath
    telemetry_path = $telemetryPath
    capture_count = $captures.Count
    executable_sha256 = if ($null -ne $environment) {
        $environment.build.executable.sha256
    } else {
        $null
    }
}
$summary | ConvertTo-Json -Depth 4
if ($outcome -ne 'pass') {
    exit 1
}
