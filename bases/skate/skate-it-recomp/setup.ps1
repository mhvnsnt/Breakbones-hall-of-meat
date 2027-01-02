# Builds the game from your own disc image. Started by setup.bat.
param([string]$Source, [switch]$ToolsOnly)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$root = $PSScriptRoot
$toolchain = Join-Path $root "toolchain"
New-Item -ItemType Directory -Force $toolchain | Out-Null

# Portable tools, kept inside this folder. Nothing is installed on the PC.
$tools = @(
    @{ Name = "Python"; Dir = "python"; Bin = "."
       Url = "https://www.python.org/ftp/python/3.14.2/python-3.14.2-embed-amd64.zip"
       Sha256 = "f05e28d161c6b15af64a7cb7f08b4a22b3a6b03eee71baee24ea557b3bdd5798" },
    @{ Name = "Ninja"; Dir = "ninja"; Bin = "."
       Url = "https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip"
       Sha256 = "07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65" },
    @{ Name = "CMake"; Dir = "cmake"; Bin = "cmake-4.5.2-windows-x86_64\bin"
       Url = "https://github.com/Kitware/CMake/releases/download/v4.5.2/cmake-4.5.2-windows-x86_64.zip"
       Sha256 = "146cb18047db605762c0ac1297fc52236d6d03ac0b866a40bbd680534d96d01d" },
    @{ Name = "Clang (190 MB)"; Dir = "clang"; Bin = "llvm-mingw-20261215-ucrt-x86_64\bin"
       Url = "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-x86_64.zip"
       Sha256 = "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797" }
)
foreach ($t in $tools) {
    $dir = Join-Path $toolchain $t.Dir
    if (-not (Test-Path $dir)) {
        Write-Host "Downloading $($t.Name) ..."
        $zip = Join-Path $toolchain "$($t.Dir).zip"
        Invoke-WebRequest -UseBasicParsing $t.Url -OutFile $zip
        if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $t.Sha256) { throw "The download of $($t.Name) is damaged, please try again." }
        $part = "$dir.part"
        if (Test-Path $part) { Remove-Item -Recurse -Force $part }
        New-Item -ItemType Directory $part | Out-Null
        # (tar is much faster here than Expand-Archive)
        & "$env:SystemRoot\System32\tar.exe" -xf $zip -C $part
        if ($LASTEXITCODE) { throw "Unpacking $($t.Name) failed." }
        Remove-Item $zip
        Move-Item $part $dir
    }
    $env:PATH = (Join-Path $dir $t.Bin) + ";" + $env:PATH
}
if ($ToolsOnly) { exit 0 }

$haveGame = Test-Path (Join-Path $root "game\RVSP69\sys\main.dol")
$images = @(Get-ChildItem $root -File | Where-Object { $_.Extension -match '^\.(iso|rvz|wia|wbfs|ciso|gcz)$' })
if (-not $Source -and -not $haveGame -and $images.Count -ne 1) {
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = "Choose your Skate It disc image (PAL)"
    $dialog.Filter = "Disc images|*.iso;*.rvz;*.wia;*.wbfs;*.ciso;*.gcz"
    if ($dialog.ShowDialog() -ne "OK") { exit 1 }
    $Source = $dialog.FileName
}
$arguments = @("-I", (Join-Path $root "tools\build_game.py"))
if ($Source) { $arguments += $Source }
& (Join-Path $toolchain "python\python.exe") $arguments
exit $LASTEXITCODE
