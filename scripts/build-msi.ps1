[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$BuildDir,
    [string]$OutputPath = '',
    [string]$OutputDirectory = '',
    [string]$Version = '',
    [string]$WixPath = '',
    [string]$CertificatePath = '',
    [string]$CertificatePassword = '',
    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'

function Resolve-WixTool {
    param([string]$Candidate)

    if ($Candidate) {
        if (-not (Test-Path -LiteralPath $Candidate -PathType Leaf)) {
            throw "WiX executable was not found: $Candidate. Correct -WixPath or omit it to search PATH."
        }
        return (Resolve-Path -LiteralPath $Candidate).Path
    }

    $command = Get-Command wix -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    $dotnetTool = Join-Path $env:USERPROFILE '.dotnet\tools\wix.exe'
    if (Test-Path $dotnetTool) {
        return $dotnetTool
    }

    throw 'WiX Toolset was not found. Install a supported modern WiX release (for example: dotnet tool install --global wix --version 7.0.1), or specify -WixPath.'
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

if ([string]::IsNullOrWhiteSpace($Version)) {
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        throw 'Git was not found. Install Git or specify -Version major.minor.patch.'
    }
    $root = Split-Path -Parent $PSScriptRoot
    $tags = & git -C $root tag --merged HEAD --sort=-version:refname
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not read Git tags. Specify -Version when building outside a Git checkout.'
    }
    $releaseTags = @($tags | Where-Object { $_ -cmatch '^v?(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' })
    if ($releaseTags.Count -eq 0) {
        throw 'No release tag reachable from HEAD. Fetch tags (git fetch --tags), create a vMAJOR.MINOR.PATCH tag, or specify -Version.'
    }
    $tag = $releaseTags | Sort-Object { [version]($_ -creplace '^v', '') } -Descending | Select-Object -First 1
    $Version = $tag -creplace '^v', ''
    Write-Host "Using installer version $Version from Git tag $tag"
}
if ($Version -cnotmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') {
    throw "Invalid MSI version '$Version'. Expected major.minor.patch without suffixes."
}
$parts = $Version.Split('.')
if ([decimal]$parts[0] -gt 255 -or [decimal]$parts[1] -gt 255 -or [decimal]$parts[2] -gt 65535) {
    throw "MSI version '$Version' exceeds the limits 255.255.65535."
}
if ($OutputPath -and $OutputDirectory) {
    throw 'Specify either -OutputPath or -OutputDirectory, not both.'
}
if (-not $OutputPath) {
    if (-not $OutputDirectory) {
        $OutputDirectory = $BuildDir
    }
    $OutputPath = Join-Path $OutputDirectory "SHA256-Shell-Extension-$Version-x64.msi"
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
$versionOutput = & $wix --version
if ($LASTEXITCODE -ne 0) {
    throw 'WiX Toolset did not report its version.'
}
# Informational versions include a commit suffix that is not part of the NuGet version.
$versionText = ($versionOutput -join "`n").Trim()
if ($versionText -notmatch '^(?<release>\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?)(?:\+[0-9A-Za-z.-]+)?$') {
    throw "Unrecognized WiX version: $versionText"
}
$wixVersion = $Matches.release
$wixMajor = [int]($wixVersion.Split('.')[0])
if ($wixMajor -lt 4 -or $wixMajor -gt 7 -or $wixVersion.Contains('-')) {
    throw "WiX $wixVersion is outside the supported stable CLI range (4 through 7). Validate installer compatibility before using this release."
}
$uiExtension = "WixToolset.UI.wixext/$wixVersion"
$extensionPattern = '^WixToolset\.UI\.wixext\s+' + [regex]::Escape($wixVersion) + '\s*$'
$extensionFound = $false
foreach ($scope in @('local', 'global')) {
    $listArguments = @('extension', 'list')
    if ($scope -eq 'global') {
        $listArguments += '-g'
    }
    $extensions = & $wix @listArguments
    if ($LASTEXITCODE -eq 0 -and ($extensions | Where-Object { $_ -match $extensionPattern })) {
        $extensionFound = $true
        break
    }
}
if (-not $extensionFound) {
    $quotedWix = $wix.Replace("'", "''")
    throw "Required UI extension $uiExtension was not found in the local or global WiX cache. Install it explicitly with: & '$quotedWix' extension add -g $uiExtension . Then rerun the build. No extensions were downloaded."
}
Write-Host "Using WiX $wixVersion with $uiExtension"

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
    '-ext', $uiExtension,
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
