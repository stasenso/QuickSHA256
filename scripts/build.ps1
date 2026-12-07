[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [switch]$ShaNi,
    [switch]$RunTests,
    [string]$BuildDir = 'build'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

Push-Location $root
try {
    git submodule update --init --recursive
    if ($LASTEXITCODE -ne 0) {
        throw 'git submodule update failed.'
    }

    $cmakeArgs = @(
        '-S', '.',
        '-B', $BuildDir,
        '-G', 'Visual Studio 17 2022',
        '-A', 'x64'
    )
    if ($ShaNi) {
        $cmakeArgs += '-DSHA256_USE_SHA_NI=ON'
    }

    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) {
        throw 'CMake configuration failed.'
    }

    & cmake --build $BuildDir --config $Configuration
    if ($LASTEXITCODE -ne 0) {
        throw 'Build failed.'
    }

    if ($RunTests) {
        & ctest --test-dir $BuildDir -C $Configuration --output-on-failure
        if ($LASTEXITCODE -ne 0) {
            throw 'Tests failed.'
        }
    }
}
finally {
    Pop-Location
}
