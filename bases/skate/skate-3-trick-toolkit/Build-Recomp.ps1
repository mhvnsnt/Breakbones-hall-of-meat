[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release', 'RelWithDebInfo')]
    [string]$Configuration = 'Release',
    [ValidateRange(1, 64)]
    [int]$Jobs = 4,
    [string]$GameDataRoot = (Join-Path $PSScriptRoot 'runtime\game'),
    [switch]$NoStage
)

$ErrorActionPreference = 'Stop'

$sourceRoot = $PSScriptRoot
$gameData = [IO.Path]::GetFullPath($GameDataRoot)
$sdkRoot = Join-Path $sourceRoot 'third_party\rexglue-sdk'
$preset = $Configuration.ToLowerInvariant()
$buildRoot = Join-Path $sourceRoot "out\build\$preset"
$harnessRoot = Join-Path $sourceRoot 'harness'

foreach ($directory in @($gameData, $harnessRoot)) {
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
        throw "Required directory is missing: $directory"
    }
}

& (Join-Path $sourceRoot 'Initialize-Dependencies.ps1')
if ($LASTEXITCODE -ne 0) {
    throw "Dependency initialization failed with exit code $LASTEXITCODE."
}
if (-not (Test-Path -LiteralPath $sdkRoot -PathType Container)) {
    throw "Required SDK directory is missing: $sdkRoot"
}

if ($IsWindows -or $env:OS -eq 'Windows_NT') {
    $programFilesX86 = [Environment]::GetFolderPath(
        [Environment+SpecialFolder]::ProgramFilesX86
    )
    $vswhere = Join-Path $programFilesX86 `
        'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
        throw "Visual Studio discovery tool is missing: $vswhere"
    }
    $visualStudioRoot = [string](& $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath)
    if (-not $visualStudioRoot.Trim()) {
        throw 'A Visual Studio installation with the C++ toolchain was not found.'
    }
    $vcvars = Join-Path $visualStudioRoot.Trim() `
        'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
        throw "Visual Studio x64 environment is missing: $vcvars"
    }
    $environmentLines = & cmd.exe /d /s /c `
        "call `"$vcvars`" >nul && set"
    foreach ($line in $environmentLines) {
        if ($line -match '^([^=]+)=(.*)$') {
            Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
        }
    }

    $llvmBin = Join-Path (
        [Environment]::GetFolderPath(
            [Environment+SpecialFolder]::ProgramFiles
        )
    ) 'LLVM\bin'
    $cCompiler = Join-Path $llvmBin 'clang.exe'
    $cxxCompiler = Join-Path $llvmBin 'clang++.exe'
    $linker = Join-Path $llvmBin 'lld-link.exe'
    $rcCommand = Get-Command rc.exe -ErrorAction SilentlyContinue
    foreach ($tool in @($cCompiler, $cxxCompiler, $linker)) {
        if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
            throw "Required LLVM tool is missing: $tool"
        }
    }
    if ($null -eq $rcCommand) {
        throw 'The Windows resource compiler was not found after vcvars64.'
    }

    $configureArguments = @(
        '-S', $sourceRoot,
        '-B', $buildRoot,
        '-G', 'Ninja',
        "-DCMAKE_BUILD_TYPE=$Configuration",
        "-DCMAKE_C_COMPILER=$($cCompiler.Replace('\', '/'))",
        "-DCMAKE_CXX_COMPILER=$($cxxCompiler.Replace('\', '/'))",
        "-DCMAKE_LINKER=$($linker.Replace('\', '/'))",
        "-DCMAKE_RC_COMPILER=$($rcCommand.Source.Replace('\', '/'))",
        "-DREXSDK_DIR=$($sdkRoot.Replace('\', '/'))",
        "-DSKATE3_GAME_DATA_ROOT=$($gameData.Replace('\', '/'))",
        '-DREXGLUE_USE_VULKAN=OFF'
    )
} else {
    $configureArguments = @(
        '--preset', $preset,
        "-DSKATE3_GAME_DATA_ROOT=$($gameData.Replace('\', '/'))"
    )
}
& cmake @configureArguments
if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed with exit code $LASTEXITCODE."
}

# A clean source checkout has no generated recompilation body. Build codegen,
# whose target also applies the source-controlled generated-code patches, then
# configure again so CMake can add generated/sources.cmake to the skate3 target.
if (-not (Test-Path -LiteralPath (
    Join-Path $sourceRoot 'generated\sources.cmake'
) -PathType Leaf)) {
    & cmake --build $buildRoot --target generate-all -j $Jobs
    if ($LASTEXITCODE -ne 0) {
        throw "Code generation failed with exit code $LASTEXITCODE."
    }
    & cmake @configureArguments
    if ($LASTEXITCODE -ne 0) {
        throw "Post-codegen configure failed with exit code $LASTEXITCODE."
    }
}

$patchScript = Join-Path $sourceRoot 'cmake\ApplySkate3CodegenPatches.cmake'
& cmake "-DSKATE3_SOURCE_DIR=$($sourceRoot.Replace('\', '/'))" -P $patchScript
if ($LASTEXITCODE -ne 0) {
    throw "Generated-code patching failed with exit code $LASTEXITCODE."
}

& cmake --build $buildRoot --target skate3 -j $Jobs
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE."
}

if ($NoStage) {
    return
}

$builtExecutable = Join-Path $buildRoot 'skate3.exe'
$builtRuntime = Join-Path $buildRoot 'rexruntime.dll'
foreach ($file in @($builtExecutable, $builtRuntime)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
        throw "Built file is missing: $file"
    }
}

$gameRunning = [bool](Get-Process -Name skate3 -ErrorAction SilentlyContinue)
$exeName = if ($gameRunning) {
    'skate3.input-lab.next.exe'
} else {
    'skate3.input-lab.base.exe'
}
$runtimeName = if ($gameRunning) {
    'rexruntime.next.dll'
} else {
    'rexruntime.dll'
}
Copy-Item -LiteralPath $builtExecutable `
    -Destination (Join-Path $harnessRoot $exeName) -Force
Copy-Item -LiteralPath $builtRuntime `
    -Destination (Join-Path $harnessRoot $runtimeName) -Force

$sourceCommit = ''
try {
    $sourceCommit = [string](& git -C $sourceRoot rev-parse HEAD 2>$null)
} catch {
    $sourceCommit = ''
}
$buildInfo = [ordered]@{
    executable_sha256 = (
        Get-FileHash -Algorithm SHA256 -LiteralPath $builtExecutable
    ).Hash
    runtime_sha256 = (
        Get-FileHash -Algorithm SHA256 -LiteralPath $builtRuntime
    ).Hash
    source_commit = $sourceCommit.Trim()
    built_utc = [DateTime]::UtcNow.ToString('o')
    configuration = $Configuration
}
$buildInfo | ConvertTo-Json |
    Set-Content -LiteralPath (Join-Path $harnessRoot 'build-info.json') `
        -Encoding UTF8

if ($gameRunning) {
    Write-Host 'Build staged as a pending harness update.'
} else {
    Write-Host 'Build installed into the local harness.'
}
