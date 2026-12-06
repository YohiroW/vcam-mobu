[CmdletBinding(SupportsShouldProcess)]
param(
    [string] $BuildDir = (Join-Path $PSScriptRoot '..\build'),
    [string] $MobuDir,
    [string] $TargetDir,
    [switch] $Symlink,
    [switch] $IncludePdb,
    [switch] $DryRun
)

$ErrorActionPreference = 'Stop'
if ($DryRun) {
    $WhatIfPreference = $true
}
if (!$TargetDir) {
    if (!$MobuDir) {
        $candidates = @(
            $env:MOTIONBUILDER_DIR,
            'C:\Program Files\Autodesk\MotionBuilder 2026',
            'D:\Autodesk\MotionBuilder\MotionBuilder 2026'
        ) | Where-Object { $_ }
        $MobuDir = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Container } | Select-Object -First 1
        if (!$MobuDir) {
            $MobuDir = 'C:\Program Files\Autodesk\MotionBuilder 2026'
        }
    }
    $TargetDir = Join-Path $MobuDir 'bin\x64\plugins'
}
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($TargetDir)
$artifacts = Join-Path (Resolve-Path -LiteralPath $BuildDir).Path 'plugins\motionbuilder'
$names = @('or_vcam_mobu.dll')
if ($IncludePdb) {
    $names += 'or_vcam_mobu.pdb'
}

$pending = foreach ($name in $names) {
    $source = Get-Item -LiteralPath (Join-Path $artifacts $name)
    $target = Join-Path $destination $name
    $existing = Get-Item -LiteralPath $target -Force -ErrorAction SilentlyContinue
    if ($existing) {
        if ($existing.LinkType -eq 'SymbolicLink' -and $existing.Target -eq $source.FullName -and $Symlink) {
            Write-Verbose "Already linked $target"
            continue
        }
        if (!$Symlink -and !$existing.LinkType -and !$existing.PSIsContainer -and
            (Get-FileHash -LiteralPath $target).Hash -eq (Get-FileHash -LiteralPath $source.FullName).Hash) {
            Write-Verbose "Already installed $target"
            continue
        }
        throw "File already exists at $target. Close MotionBuilder and move the previous file before installing."
    }
    [pscustomobject]@{ Source = $source.FullName; Target = $target }
}

foreach ($file in $pending) {
    $operation = if ($Symlink) { "Link to $($file.Source)" } else { "Copy from $($file.Source)" }
    if ($PSCmdlet.ShouldProcess($file.Target, $operation)) {
        [void][IO.Directory]::CreateDirectory($destination)
        if ($Symlink) {
            New-Item -ItemType SymbolicLink -Path $file.Target -Target $file.Source | Out-Null
        } else {
            [IO.File]::Copy($file.Source, $file.Target, $false)
        }
        Write-Output $file.Target
    }
}
