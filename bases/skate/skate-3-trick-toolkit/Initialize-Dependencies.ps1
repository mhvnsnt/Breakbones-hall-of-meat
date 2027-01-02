[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

$projectRoot = $PSScriptRoot
$sdkRelative = 'third_party/rexglue-sdk'
$sdkRoot = Join-Path $projectRoot $sdkRelative
$imguiRoot = Join-Path $sdkRoot 'thirdparty\imgui'
$imguiCommit = 'b9adace7b575b401cef8cd77bfee1fed4706b913'
$overrideRoot = Join-Path $projectRoot 'rexglue_overrides'

& git -C $projectRoot submodule update --init $sdkRelative
if ($LASTEXITCODE -ne 0) {
    throw 'Failed to initialize the Skate-specific rexglue SDK.'
}

# The pinned Skate SDK references an imgui commit that is no longer available
# from the public remote. The known-good replacement is public and also removes
# APIs that the source override below no longer calls. Skip the broken gitlink
# during recursive initialization, then check out the replacement explicitly.
& git -C $sdkRoot config submodule.thirdparty/imgui.update none
& git -C $sdkRoot submodule update --init --recursive
if ($LASTEXITCODE -ne 0) {
    throw 'Failed to initialize rexglue SDK dependencies.'
}

if (-not (Test-Path -LiteralPath (Join-Path $imguiRoot '.git'))) {
    & git clone https://github.com/ocornut/imgui.git $imguiRoot
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to clone the imgui dependency.'
    }
}
$currentImguiCommit = [string](
    & git -C $imguiRoot rev-parse HEAD 2>$null
)
if ($currentImguiCommit.Trim() -ne $imguiCommit) {
    & git -C $imguiRoot fetch origin $imguiCommit
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to fetch known-good imgui commit $imguiCommit."
    }
    & git -C $imguiRoot checkout --detach $imguiCommit
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to check out known-good imgui commit $imguiCommit."
    }
}

$overrides = @(
    'include/rex/kernel/xam/input_injection.h',
    'src/kernel/xam/xam_input.cpp',
    'src/ui/imgui_drawer.cpp'
)
foreach ($relative in $overrides) {
    $source = Join-Path $overrideRoot $relative
    $destination = Join-Path $sdkRoot $relative
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Required rexglue override is missing: $source"
    }
    Copy-Item -LiteralPath $source -Destination $destination -Force
}

Write-Host "Dependencies initialized; imgui=$imguiCommit"
