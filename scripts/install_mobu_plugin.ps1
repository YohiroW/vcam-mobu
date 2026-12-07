[CmdletBinding(SupportsShouldProcess)]
param(
    [string] $BuildDir,
    [string] $MobuDir,
    [string] $TargetDir,
    [switch] $Symlink,
    [switch] $IncludePdb,
    [switch] $DryRun,
    [ValidateSet('2024', '2025', '2026', '2027', 'All')] [string] $MobuVersion = '2026',
    [ValidateSet('System', 'UserEnv')] [string] $Mode = 'System',
    [string] $PluginDir,
    [switch] $Uninstall,
    [int] $MaxAutoDetectYear = [int]::MaxValue
)

$ErrorActionPreference = 'Stop'
if ($DryRun) {
    $WhatIfPreference = $true
}
$repo = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'mobu_versions.ps1')
$explicitBuild = $PSBoundParameters.ContainsKey('BuildDir')
$legacyInstall = !$PSBoundParameters.ContainsKey('MobuVersion')
$packaged = Test-Path -Path (Join-Path $repo 'plugins\mobu20??') -PathType Container

function Get-HostYear([string] $directory) {
    $metadata = Join-Path $directory 'OpenRealitySDK\PRODUCT_VERSION.json'
    if (Test-Path -LiteralPath $metadata) {
        return (Get-Content -LiteralPath $metadata -Raw | ConvertFrom-Json).Major
    }
    $metadata = Join-Path $directory 'OpenRealitySDK\PRODUCT_VERSION.txt'
    if (Test-Path -LiteralPath $metadata) {
        return (Get-Content -LiteralPath $metadata -Raw).Trim()
    }
    if ((Split-Path ($directory.TrimEnd('\', '/')) -Leaf) -match 'MotionBuilder\s*(20\d{2})$') {
        return $Matches[1]
    }
}

if ($legacyInstall) {
    $hostHint = $MobuDir
    if (!$hostHint -and !$TargetDir -and $Mode -eq 'System' -and
        $env:MOTIONBUILDER_DIR -and (Test-Path -LiteralPath $env:MOTIONBUILDER_DIR -PathType Container)) {
        $hostHint = $env:MOTIONBUILDER_DIR
    }
    $detected = $null
    if ($hostHint) {
        $detected = Get-HostYear $hostHint
    }
    if (!$detected -and !$Uninstall -and ($explicitBuild -or $PluginDir)) {
        $folder = $PluginDir
        if (!$folder) {
            $folder = Join-Path $BuildDir 'plugins\motionbuilder'
        }
        $candidate = Join-Path $folder 'or_vcam_mobu.dll'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $detected = Get-MobuBinaryVersion (Resolve-Path -LiteralPath $candidate).ProviderPath
        }
    }
    if ($detected) {
        $MobuVersion = [string]$detected
    }
}

function Find-MobuDirectory([string] $version) {
    if ($MobuDir) {
        $detected = Get-HostYear $MobuDir
        if ($detected -and $version -ne $detected) {
            throw "MotionBuilder $detected in $MobuDir does not match the selected $version."
        }
        return $MobuDir
    }
    if ($env:MOTIONBUILDER_DIR -and (Test-Path -LiteralPath $env:MOTIONBUILDER_DIR -PathType Container)) {
        $detected = Get-HostYear $env:MOTIONBUILDER_DIR
        if ($version -eq $detected -or (!$detected -and $MobuVersion -ne 'All')) {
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
    $versions = @($mobuReleases | Where-Object {
        [int]$_ -le $MaxAutoDetectYear -and
            ((Find-MobuDirectory $_) -or ($Uninstall -and $Mode -eq 'UserEnv'))
    })
    if (!$versions) {
        throw 'No matching MotionBuilder installation found. Select a specific version to stage a user install.'
    }
    if ($versions.Count -gt 1 -and $Mode -eq 'UserEnv' -and !$Uninstall) {
        throw 'Multiple MotionBuilder releases share the user plug-in path. Select System to install side by side.'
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
        if (!$explicitBuild) {
            $build = Join-Path $repo (Get-MobuBuildFolder $version)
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
        if ($name -eq 'or_vcam_mobu.dll') {
            $sourceYear = Get-MobuBinaryVersion $source.FullName
            if ($sourceYear -ne $version) {
                throw "$($source.FullName) was built for MotionBuilder $sourceYear. Select the DLL for $version."
            }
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

if ($Mode -eq 'UserEnv') {
    $key = 'MOTIONBUILDER_PLUGIN_PATH'
    $previous = [Environment]::GetEnvironmentVariable($key, 'User')
    $entries = @($previous -split ';' | Where-Object { $_ })
    if (!$Uninstall) {
        foreach ($other in $mobuReleases) {
            if ($other -in $versions) {
                continue
            }
            $otherDir = Join-Path $env:LOCALAPPDATA "UnrealVCam\MotionBuilder$other"
            $onSearchPath = $entries | Where-Object { $_.Trim().TrimEnd('\', '/') -ieq $otherDir }
            if ($onSearchPath -and (Test-Path -LiteralPath (Join-Path $otherDir 'or_vcam_mobu.dll') -PathType Leaf)) {
                throw "MotionBuilder $other already uses the shared user plug-in path. Uninstall its UserEnv plug-in before switching to another year or moving to side-by-side System installs."
            }
        }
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
