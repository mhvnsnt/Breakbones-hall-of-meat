[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('status', 'observe', 'coverage', 'input-readers', 'processed-inputs', 'player', 'target-trace', 'trace-config', 'reset-observation', 'disable', 'neutral', 'set', 'tap', 'replay', 'raw')]
    [string]$Action = 'status',

    [string[]]$Buttons = @(),
    [ValidateRange(0, 255)][int]$LeftTrigger = 0,
    [ValidateRange(0, 255)][int]$RightTrigger = 0,
    [ValidateRange(-32768, 32767)][int]$LeftX = 0,
    [ValidateRange(-32768, 32767)][int]$LeftY = 0,
    [ValidateRange(-32768, 32767)][int]$RightX = 0,
    [ValidateRange(-32768, 32767)][int]$RightY = 0,
    [ValidateRange(1, 4294967295)][long]$Polls = 5,
    [ValidateSet('replace', 'merge')][string]$Mode = 'replace',
    [string[]]$Addresses = @(),
    [string]$Path,
    [string]$RawCommand
)

$ErrorActionPreference = 'Stop'

$buttonMasks = @{
    UP = 0x0001; DOWN = 0x0002; LEFT = 0x0004; RIGHT = 0x0008
    START = 0x0010; BACK = 0x0020; LS = 0x0040; RS = 0x0080
    LB = 0x0100; RB = 0x0200; GUIDE = 0x0400
    A = 0x1000; B = 0x2000; X = 0x4000; Y = 0x8000
}

function Get-ButtonMask([string[]]$Names) {
    [int]$mask = 0
    foreach ($name in $Names) {
        foreach ($part in ($name -split '[,+| ]+' | Where-Object { $_ })) {
            $key = $part.Trim().ToUpperInvariant()
            if (-not $buttonMasks.ContainsKey($key)) {
                throw "Unknown button '$part'. Use A, B, X, Y, LB, RB, LS, RS, START, BACK, UP, DOWN, LEFT, RIGHT, or GUIDE."
            }
            $mask = $mask -bor $buttonMasks[$key]
        }
    }
    return $mask
}

function Format-State(
    [int]$Mask,
    [int]$LT,
    [int]$RT,
    [int]$LX,
    [int]$LY,
    [int]$RX,
    [int]$RY,
    $PollCount
) {
    $values = @($Mask, $LT, $RT, $LX, $LY, $RX, $RY)
    if ($null -ne $PollCount) {
        $values += [long]$PollCount
    }
    return ($values -join ',')
}

function Convert-ReplayButtonMask($Step) {
    if ($null -ne $Step.buttons) {
        if ($Step.buttons -is [string]) {
            return Get-ButtonMask ($Step.buttons -split '[,+| ]+' | Where-Object { $_ })
        }
        if ($Step.buttons -is [System.Collections.IEnumerable]) {
            return Get-ButtonMask @($Step.buttons)
        }
        return [int]$Step.buttons
    }
    return 0
}

$modeToken = $Mode.ToUpperInvariant()
$mask = Get-ButtonMask $Buttons
$state = Format-State $mask $LeftTrigger $RightTrigger $LeftX $LeftY $RightX $RightY $null

switch ($Action) {
    'status'  { $command = 'STATUS' }
    'observe' { $command = 'OBSERVE' }
    'coverage' { $command = 'COVERAGE' }
    'input-readers' { $command = 'INPUT_READERS' }
    'processed-inputs' { $command = 'PROCESSED_INPUTS' }
    'player' { $command = 'PLAYER' }
    'target-trace' { $command = 'TARGET_TRACE' }
    'trace-config' {
        if ($Addresses.Count -eq 0) {
            throw 'trace-config requires -Addresses.'
        }
        $command = "TRACE_CONFIG $($Addresses -join ',')"
    }
    'reset-observation' { $command = 'RESET_OBSERVATION' }
    'disable' { $command = 'DISABLE' }
    'neutral' { $command = "SET $modeToken 0,0,0,0,0,0,0" }
    'set'     { $command = "SET $modeToken $state" }
    'tap' {
        $pressed = Format-State $mask $LeftTrigger $RightTrigger $LeftX $LeftY $RightX $RightY ([long]$Polls)
        $released = Format-State 0 0 0 0 0 0 0 ([long]([Math]::Max(2, $Polls)))
        $command = "QUEUE $modeToken $pressed;$released"
    }
    'replay' {
        if (-not $Path) {
            throw 'replay requires -Path to a JSON file.'
        }
        # Windows PowerShell 5 returns a top-level JSON array as one nested
        # Object[] while PowerShell 7 enumerates it. Normalize both behaviors.
        $parsedReplay = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
        $steps = @()
        foreach ($parsedStep in $parsedReplay) {
            if ($null -ne $parsedStep.steps) {
                $repeat = if ($null -ne $parsedStep.repeat) {
                    [int]$parsedStep.repeat
                } else {
                    1
                }
                if ($repeat -lt 1 -or $repeat -gt 4096) {
                    throw 'Replay group repeat must be between 1 and 4096.'
                }
                for ($iteration = 0; $iteration -lt $repeat; $iteration++) {
                    foreach ($groupStep in @($parsedStep.steps)) {
                        $steps += $groupStep
                    }
                }
            } else {
                $steps += $parsedStep
            }
            if ($steps.Count -gt 8192) {
                throw 'Expanded replay exceeds 8192 steps.'
            }
        }
        if ($steps.Count -eq 0) {
            throw 'Replay contains no steps.'
        }
        $encoded = foreach ($step in $steps) {
            $stepMask = Convert-ReplayButtonMask $step
            $stepPolls = if ($null -ne $step.polls) { [long]$step.polls } else { 1L }
            $encodedState = Format-State $stepMask ([int]$step.lt) ([int]$step.rt) ([int]$step.lx) ([int]$step.ly) ([int]$step.rx) ([int]$step.ry) $stepPolls
            if ($null -ne $step.coverage_marker) {
                "$encodedState,$([int]$step.coverage_marker)"
            } else {
                $encodedState
            }
        }
        $command = "QUEUE $modeToken $($encoded -join ';')"
    }
    'raw' {
        if (-not $RawCommand) {
            throw 'raw requires -RawCommand.'
        }
        $command = $RawCommand
    }
}

$pipe = [System.IO.Pipes.NamedPipeClientStream]::new(
    '.',
    'Skate3InputLab',
    [System.IO.Pipes.PipeDirection]::InOut,
    [System.IO.Pipes.PipeOptions]::None
)
try {
    $pipe.Connect(3000)
    $reader = [System.IO.StreamReader]::new($pipe, [System.Text.UTF8Encoding]::new($false), $false, 4096, $true)
    # Preserve the input-lab message boundary for long replay queues. A
    # StreamWriter can split a command at its internal 4 KiB buffer, causing
    # the message-mode server to parse an incomplete final state.
    $requestBytes = [System.Text.Encoding]::UTF8.GetBytes("$command`n")
    $pipe.Write($requestBytes, 0, $requestBytes.Length)
    $pipe.Flush()
    $response = $reader.ReadLine()
    if ($response -notlike 'OK*') {
        throw "Skate 3 input lab rejected the command: $response"
    }
    $response
}
catch [System.TimeoutException] {
    throw 'Skate 3 input lab was not found. Launch the newly built skate3.exe and wait for the main menu.'
}
finally {
    if ($null -ne $reader) { $reader.Dispose() }
    $pipe.Dispose()
}
