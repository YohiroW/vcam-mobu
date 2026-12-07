#Requires -Version 7.2
[CmdletBinding()]
param(
    [switch] $GatewayOnly,
    [string] $MobuSdkDir,
    [string] $CefRoot,
    [switch] $Test,
    [ValidateSet('2024', '2025', '2026', '2027')] [string] $MobuVersion
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$preset = 'windows-relwithdebinfo'
$buildDir = 'build'
$plugin = 'ON'
$sdkPath = $null
if ($GatewayOnly) {
    if ($MobuSdkDir -or $MobuVersion) {
        throw '-MobuSdkDir and -MobuVersion require a MotionBuilder plug-in build.'
    }
    $buildDir = 'build-gateway'
    $plugin = 'OFF'
} else {
    . (Join-Path $PSScriptRoot 'mobu_versions.ps1')
    if (!$MobuSdkDir) {
        $MobuSdkDir = $env:MOBU_SDK_DIR
    }
    if ($MobuSdkDir) {
        $sdkPath = (Resolve-Path -LiteralPath $MobuSdkDir).ProviderPath
        $sdkYear = Get-MobuBinaryVersion (Join-Path $sdkPath 'lib/x64/fbsdk.lib')
        if ($sdkYear -notin $mobuReleases -or ($MobuVersion -and $sdkYear -ne $MobuVersion)) {
            throw "OpenRealitySDK $sdkYear in $sdkPath does not match the requested MotionBuilder release ($MobuVersion)."
        }
        $MobuVersion = $sdkYear
    } elseif (!$MobuVersion) {
        $MobuVersion = '2026'
    }
    $buildDir = Get-MobuBuildFolder $MobuVersion
}

$configureArgs = @('--preset', $preset, '-B', $buildDir, '-DFETCHCONTENT_QUIET=OFF',
    '-DVCAM_ENABLE_CEF_HUD=ON', "-DVCAM_BUILD_MOBU_PLUGIN=$plugin")
if ($MobuVersion) {
    $configureArgs += "-DMOBU_VERSION:STRING=$MobuVersion"
}
if ($sdkPath) {
    $configureArgs += "-DMOBU_SDK_DIR:PATH=$sdkPath"
}
if ($CefRoot) {
    $cefPath = (Resolve-Path -LiteralPath $CefRoot).ProviderPath
    $configureArgs += "-DVCAM_CEF_ROOT:PATH=$cefPath"
}

$requiredCommands = @('cl.exe', 'cmake', 'ninja', 'node', 'pnpm')
if ($Test) {
    $requiredCommands += 'ctest'
}
foreach ($command in $requiredCommands) {
    if (!(Get-Command $command -ErrorAction SilentlyContinue)) {
        throw "Required build tool '$command' was not found in PATH. See the Build section in README.md."
    }
}

function Invoke-BuildStep([string] $Activity, [string] $Command, [string[]] $Arguments) {
    Write-Host "==> $Activity"
    Write-Host "    $Command $($Arguments -join ' ')"

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $progressJob = Start-ThreadJob -StreamingHost $Host -ArgumentList $Activity, $timer -ScriptBlock {
        param($activity, $timer)
        while ($true) {
            Start-Sleep -Seconds 10
            Write-Host ("[{0}s elapsed] {1}" -f [int]$timer.Elapsed.TotalSeconds, $activity)
        }
    }
    try {
        & $Command @Arguments
        if ($LASTEXITCODE -ne 0) {
            throw "$Activity failed. $Command exited with code $LASTEXITCODE."
        }
    }
    finally {
        $progressJob | Remove-Job -Force
    }
}

Push-Location -LiteralPath $repo
try {
    Invoke-BuildStep 'Installing Web HUD dependencies' 'pnpm' @('--dir', 'hud', 'install', '--frozen-lockfile')
    Invoke-BuildStep 'Building the Web HUD' 'pnpm' @('--dir', 'hud', 'build')
    Invoke-BuildStep "Configuring native build in $buildDir and preparing dependencies" 'cmake' $configureArgs
    Invoke-BuildStep "Compiling and linking native targets in $buildDir" 'cmake' @('--build', $buildDir, '--parallel')

    if ($Test) {
        Invoke-BuildStep 'Running Web HUD tests' 'pnpm' @('--dir', 'hud', 'test')
        Invoke-BuildStep 'Running native tests' 'ctest' @('--test-dir', $buildDir, '--output-on-failure')
    }

    Write-Host "Build complete. Gateway and launcher: $(Join-Path $repo "$buildDir\gateway")"
    if (!$GatewayOnly) {
        Write-Host "MotionBuilder plug-in: $(Join-Path $repo "$buildDir\plugins\motionbuilder\or_vcam_mobu.dll")"
    }
}
finally {
    Pop-Location
}
