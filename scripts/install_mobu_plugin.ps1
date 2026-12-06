[CmdletBinding(SupportsShouldProcess)]
param(
    [string] $BuildDir,
    [string] $MobuDir,
    [string] $TargetDir,
    [switch] $Symlink,
    [switch] $IncludePdb,
    [switch] $DryRun,
    [ValidateSet('2024', '2026', 'All')] [string] $MobuVersion = '2026',
    [ValidateSet('System', 'UserEnv')] [string] $Mode = 'System',
    [string] $PluginDir,
    [switch] $Uninstall
)

$ErrorActionPreference = 'Stop'
if ($DryRun) {
    $WhatIfPreference = $true
}
$repo = Split-Path $PSScriptRoot -Parent
$explicitBuild = $PSBoundParameters.ContainsKey('BuildDir')
if (!$explicitBuild) {
    $BuildDir = Join-Path $repo 'build'
}
$legacyInstall = !$PSBoundParameters.ContainsKey('MobuVersion')
$packaged = Test-Path -LiteralPath (Join-Path $repo 'plugins\mobu2026') -PathType Container

function Find-MobuDirectory([string] $version) {
    if ($MobuDir) {
        return $MobuDir
    }
    if ($env:MOTIONBUILDER_DIR -and (Test-Path -LiteralPath $env:MOTIONBUILDER_DIR -PathType Container)) {
        $metadata = Join-Path $env:MOTIONBUILDER_DIR 'OpenRealitySDK\PRODUCT_VERSION.json'
        $detected = $null
        if (Test-Path -LiteralPath $metadata) {
            $detected = (Get-Content -LiteralPath $metadata -Raw | ConvertFrom-Json).Major
        } elseif ($env:MOTIONBUILDER_DIR -match '20\d{2}') {
            $detected = $Matches[0]
        }
        if ($legacyInstall -or $version -eq $detected -or (!$detected -and $MobuVersion -ne 'All')) {
            return $env:MOTIONBUILDER_DIR
        }
    }
    $registry = Get-ItemProperty -LiteralPath "HKLM:\SOFTWARE\Autodesk\MotionBuilder\$version" -ErrorAction SilentlyContinue
    foreach ($candidate in @($registry.InstallPath, $registry.InstallDir, $registry.InstallLocation,
            (Join-Path $env:ProgramFiles "Autodesk\MotionBuilder $version"), "D:\Autodesk\MotionBuilder\MotionBuilder $version")) {
        if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Container)) {
            return $candidate
        }
    }
}

if ($MobuVersion -eq 'All' -and ($TargetDir -or $MobuDir -or $PluginDir -or $explicitBuild)) {
    throw 'Select one MotionBuilder version when specifying a single install, build, or plug-in directory.'
}
$versions = @($MobuVersion)
if ($MobuVersion -eq 'All') {
    $versions = @('2024', '2026') | Where-Object {
        (Find-MobuDirectory $_) -or ($Uninstall -and $Mode -eq 'UserEnv')
    }
    if (!$versions) {
        throw 'No MotionBuilder 2024 or 2026 installation found. Select a specific version to stage a user install.'
    }
}

$names = @('or_vcam_mobu.dll')
if ($IncludePdb) {
    $names += 'or_vcam_mobu.pdb'
}
$destinations = @()
$pending = foreach ($version in $versions) {
    $destination = $TargetDir
    if (!$destination -and $Mode -eq 'UserEnv') {
        $destination = Join-Path $env:LOCALAPPDATA "UnrealVCam\MotionBuilder$version"
    } elseif (!$destination) {
        $root = Find-MobuDirectory $version
        if (!$root -and $legacyInstall) {
            $root = Join-Path $env:ProgramFiles "Autodesk\MotionBuilder $version"
        }
        if (!$root) {
            throw "MotionBuilder $version was not found. Specify -MobuDir or use -Mode UserEnv."
        }
        $destination = Join-Path $root 'bin\x64\plugins'
    }
    $destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($destination)
    $destinations += $destination

    $artifacts = $PluginDir
    if (!$artifacts -and $packaged -and !$explicitBuild) {
        $artifacts = Join-Path $repo "plugins\mobu$version"
    } elseif (!$artifacts) {
        $build = $BuildDir
        if ($version -eq '2024' -and !$explicitBuild) {
            $build = Join-Path $repo 'build-2024'
        }
        $artifacts = Join-Path $build 'plugins\motionbuilder'
    }
    foreach ($name in $names) {
        $target = Join-Path $destination $name
        $existing = Get-Item -LiteralPath $target -Force -ErrorAction SilentlyContinue
        if ($existing -and $existing.PSIsContainer) {
            throw "Expected a file at $target."
        }
        if ($Uninstall) {
            if ($existing) {
                [pscustomobject]@{ Source = $null; Target = $target }
            }
            continue
        }
        $source = Get-Item -LiteralPath (Join-Path $artifacts $name) -ErrorAction SilentlyContinue
        if (!$source -or $source.PSIsContainer) {
            throw "Missing $name for MotionBuilder $version in $artifacts. Supply a matching build with -PluginDir."
        }
        if ($existing) {
            if ($Symlink -and $existing.LinkType -eq 'SymbolicLink' -and $existing.Target -eq $source.FullName) {
                continue
            }
            if (!$Symlink -and !$existing.LinkType -and
                (Get-FileHash -LiteralPath $target).Hash -eq (Get-FileHash -LiteralPath $source.FullName).Hash) {
                Write-Verbose "Already installed: $target"
                continue
            }
            throw "File already exists at $target. Close MotionBuilder and move the previous file before installing."
        }
        [pscustomobject]@{ Source = $source.FullName; Target = $target }
    }
}

foreach ($file in $pending) {
    if ($Uninstall) {
        if ($PSCmdlet.ShouldProcess($file.Target, 'Remove plug-in file')) {
            Remove-Item -LiteralPath $file.Target -Force
        }
        continue
    }
    $operation = if ($Symlink) {
        "Link to $($file.Source)"
    } else {
        "Copy from $($file.Source)"
    }
    if ($PSCmdlet.ShouldProcess($file.Target, $operation)) {
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file.Target))
        if ($Symlink) {
            New-Item -ItemType SymbolicLink -Path $file.Target -Target $file.Source | Out-Null
        } else {
            [IO.File]::Copy($file.Source, $file.Target, $false)
        }
        Write-Output $file.Target
    }
}

if ($Mode -eq 'UserEnv') {
    $key = 'MOTIONBUILDER_PLUGIN_PATH'
    $previous = [Environment]::GetEnvironmentVariable($key, 'User')
    $entries = @($previous -split ';' | Where-Object { $_ })
    foreach ($dir in $destinations) {
        $match = { $_.Trim().TrimEnd('\', '/') -ieq $dir.TrimEnd('\', '/') }
        if ($Uninstall) {
            $entries = @($entries | Where-Object { !(& $match) })
        } elseif (!($entries | Where-Object $match)) {
            $entries += $dir
        }
    }
    $updated = $entries -join ';'
    if ($updated -cne [string]$previous -and $PSCmdlet.ShouldProcess("User $key", "Set to '$updated'")) {
        [Environment]::SetEnvironmentVariable($key, $updated, 'User')
        Write-Output 'Sign out and sign in again, then start MotionBuilder to pick up the updated plug-in path.'
    }
}
