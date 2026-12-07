[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$BuildDir,
    [Parameter(Mandatory = $true)]
    [string]$OutputPath,
    [string]$Version = '1.0.0',
    [string]$WixPath = '',
    [string]$CertificatePath = '',
    [string]$CertificatePassword = '',
    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'

function Resolve-WixTool {
    param([string]$Candidate)

    if ($Candidate -and (Test-Path $Candidate)) {
        return (Resolve-Path $Candidate).Path
    }

    $command = Get-Command wix -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    $dotnetTool = Join-Path $env:USERPROFILE '.dotnet\tools\wix.exe'
    if (Test-Path $dotnetTool) {
        return $dotnetTool
    }

    throw 'WiX Toolset 4 was not found. Install it with: dotnet tool install --global wix --version 4.0.4'
}

function Resolve-SignTool {
    $command = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    $roots = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'),
        (Join-Path $env:ProgramFiles 'Windows Kits\10\bin')
    )
    foreach ($root in $roots) {
        if (-not (Test-Path $root)) {
            continue
        }
        $candidate = Get-ChildItem -Path $root -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($candidate) {
            return $candidate.FullName
        }
    }

    throw 'signtool.exe was not found. Install the Windows SDK or omit the signing certificate.'
}

function Sign-Artifact {
    param([string]$Path)

    if ([string]::IsNullOrWhiteSpace($CertificatePath)) {
        return
    }
    if (-not (Test-Path $CertificatePath)) {
        throw "Signing certificate was not found: $CertificatePath"
    }

    $signTool = Resolve-SignTool
    $arguments = @(
        'sign',
        '/fd', 'SHA256',
        '/f', $CertificatePath,
        '/p', $CertificatePassword,
        '/tr', $TimestampUrl,
        '/td', 'SHA256',
        $Path
    )
    & $signTool @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Signing failed: $Path"
    }
}

$buildDirectory = (Resolve-Path $BuildDir).Path
$shellDll = Join-Path $buildDirectory 'sha256shell.dll'
$shaDll = Join-Path $buildDirectory 'sha-256.dll'
$uninstallCaDll = Join-Path $buildDirectory 'uninstall_ca.dll'

if (-not (Test-Path $shellDll)) {
    throw "sha256shell.dll was not found in $buildDirectory. Build the DLL first."
}
if (-not (Test-Path $shaDll)) {
    throw "sha-256.dll was not found in $buildDirectory. Build the DLL first."
}
if (-not (Test-Path $uninstallCaDll)) {
    throw "uninstall_ca.dll was not found in $buildDirectory. Build the DLL first."
}

$wix = Resolve-WixTool $WixPath
& $wix --version
if ($LASTEXITCODE -ne 0) {
    throw 'WiX Toolset did not report its version.'
}

Sign-Artifact $shellDll
Sign-Artifact $shaDll

$source = Join-Path $PSScriptRoot '..\installer\product.wxs'
$source = (Resolve-Path $source).Path
$uiSource = Join-Path $PSScriptRoot '..\installer\ui.wxs'
$uiSource = (Resolve-Path $uiSource).Path
$licenseRtf = Join-Path $PSScriptRoot '..\installer\license.rtf'
$licenseRtf = (Resolve-Path $licenseRtf).Path
$outputFull = [System.IO.Path]::GetFullPath($OutputPath)
$outputDirectory = Split-Path -Parent $outputFull
if ($outputDirectory -and -not (Test-Path $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}

$wixArguments = @(
    'build',
    '-arch', 'x64',
    '-ext', 'WixToolset.UI.wixext/4.0.4',
    '-d', "BuildDir=$buildDirectory",
    '-d', "ProductVersion=$Version",
    '-d', "LicenseRtf=$licenseRtf",
    '-o', $outputFull,
    $source,
    $uiSource
)
& $wix @wixArguments
if ($LASTEXITCODE -ne 0) {
    throw 'WiX build failed.'
}

Sign-Artifact $outputFull

Write-Host "Built $outputFull"
