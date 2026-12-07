#Requires -Version 7.2
[CmdletBinding()]
param(
    [string] $BuildDir = (Join-Path $PSScriptRoot '..\build'),
    [string] $HudDistDir = (Join-Path $PSScriptRoot '..\hud\dist'),
    [string] $OutDir = (Join-Path $PSScriptRoot '..\dist'),
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._+-]*$')] [string] $Version = '0.1.0',
    [string] $Mobu2024PluginDir,
    [switch] $SmokeTest,
    [string] $Mobu2025PluginDir,
    [string] $Mobu2026PluginDir,
    [string] $Mobu2027PluginDir,
    [ValidateSet('2024', '2025', '2026', '2027')] [string[]] $MobuVersions
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'mobu_versions.ps1')
$build = (Resolve-Path -LiteralPath $BuildDir).ProviderPath
$hud = (Resolve-Path -LiteralPath $HudDistDir).ProviderPath
$outputRoot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$outputRoot = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($outputRoot))
$package = "UnrealVCam-Mobu-$Version-win64"
$work = Join-Path $outputRoot ('.package-' + [guid]::NewGuid().ToString('N'))
$stage = Join-Path $work $package
$zip = "$stage.zip"
$finalStage = Join-Path $outputRoot $package
$finalZip = "$finalStage.zip"
$runtime = @('vcam_launcher.exe', 'vcam_gateway.exe', 'vcam_hud_helper.exe', 'libcef.dll', 'chrome_elf.dll',
    'd3dcompiler_47.dll', 'dxcompiler.dll', 'vk_swiftshader.dll', 'vk_swiftshader_icd.json', 'vulkan-1.dll',
    'icudtl.dat', 'v8_context_snapshot.bin', 'chrome_100_percent.pak', 'chrome_200_percent.pak', 'resources.pak')
$manifest = [Collections.Generic.List[string]]::new()
$utf8 = [Text.UTF8Encoding]::new($false)

function Test-Within([string] $parent, [string] $path) {
    $relative = [IO.Path]::GetRelativePath($parent, [IO.Path]::GetFullPath($path))
    return ![IO.Path]::IsPathRooted($relative) -and $relative -ne '..' -and !$relative.StartsWith('..\')
}

function Assert-OutputChild([string] $path) {
    if (!(Test-Within $outputRoot $path) -or [IO.Path]::GetFullPath($path) -eq $outputRoot) {
        throw "Unsafe package output path: $path"
    }
}

function Assert-Allowed([string] $relative) {
    if ($relative -match '(?i)(^|/)node_modules(/|$)|(^|/)(?:[^/]*\.(?:pdb|ilk|lib|exp)|[^/]*\.loaded-[^/]*|[^/]*test[^/]*\.exe|vcam_cef\.log)$') {
        throw "Forbidden release artifact: $relative"
    }
}

function Stage-File([string] $source, [string] $relative) {
    Assert-Allowed $relative
    $dest = Join-Path $stage $relative
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
    [IO.File]::Copy($source, $dest)
    $manifest.Add($relative)
}

function Test-Stage {
    $found = @(Get-ChildItem -LiteralPath $stage -Recurse -Force | ForEach-Object {
        $rel = [IO.Path]::GetRelativePath($stage, $_.FullName).Replace('\','/')
        Assert-Allowed $rel
        if (!$_.PSIsContainer) {
            $rel
        }
    })
    if (Compare-Object $manifest $found -CaseSensitive) {
        throw 'Staged file list differs from the release manifest.'
    }
    foreach ($entry in $hashes.GetEnumerator()) {
        if ((Get-FileHash -LiteralPath (Join-Path $stage $entry.Key)).Hash -ne $entry.Value) {
            throw "Staged SHA-256 mismatch: $($entry.Key)"
        }
    }
    Write-Output "Stage verified: $($found.Count) manifest files, SHA-256 matched, zero forbidden artifacts."
}

function Test-Zip {
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $found = foreach ($entry in $archive.Entries) {
            $name = $entry.FullName.Replace('\','/')
            if (!$name.StartsWith("$package/", [StringComparison]::Ordinal)) {
                throw "Unexpected ZIP path: $name"
            }
            $rel = $name.Substring($package.Length + 1).TrimEnd('/')
            Assert-Allowed $rel
            if ($entry.Name) {
                $stream = $entry.Open()
                $sha = [Security.Cryptography.SHA256]::Create()
                try {
                    $hash = [Convert]::ToHexString($sha.ComputeHash($stream))
                    if ($hash -ne $hashes[$rel]) {
                        throw "ZIP SHA-256 mismatch: $rel"
                    }
                } finally {
                    $sha.Dispose()
                    $stream.Dispose()
                }
                $rel
            }
        }
        if (Compare-Object $manifest $found -CaseSensitive) {
            throw 'ZIP file list differs from the staged manifest.'
        }
        Write-Output "ZIP verified: $($found.Count) manifest files, SHA-256 matched, zero forbidden artifacts."
    } finally {
        $archive.Dispose()
    }
}

function Test-Gateway([switch] $StopEvent) {
    $psi = [Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = Join-Path $stage 'vcam_gateway.exe'
    $psi.WorkingDirectory = $stage
    $psi.CreateNoWindow = $true
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.Arguments = '--source pattern --port 0'
    $event = $null
    $p = $null
    try {
        if ($StopEvent) {
            $eventName = 'Local\UnrealVCamSmoke-' + [guid]::NewGuid().ToString('N')
            $event = [Threading.EventWaitHandle]::new($false, 'ManualReset', $eventName)
            $psi.Arguments += " --no-hud --stop-event $eventName"
        } else {
            $psi.Arguments += ' --duration 2'
        }
        $p = [Diagnostics.Process]::Start($psi)
        $stderr = $p.StandardError.ReadToEndAsync()
        $output = [Text.StringBuilder]::new()
        if ($StopEvent) {
            $timeout = [DateTime]::UtcNow.AddSeconds(30)
            do {
                $read = $p.StandardOutput.ReadLineAsync()
                $remaining = [Math]::Max(0, [int]($timeout - [DateTime]::UtcNow).TotalMilliseconds)
                if (!$read.Wait($remaining) -or $null -eq $read.Result) {
                    throw "Gateway did not become ready for the stop event. $output"
                }
                [void]$output.AppendLine($read.Result)
            } until ($read.Result.StartsWith('[Gateway] Ready!'))
            [void]$event.Set()
        }
        $stdout = $p.StandardOutput.ReadToEndAsync()
        $waitMs = if ($StopEvent) {
            5000
        } else {
            30000
        }
        if (!$p.WaitForExit($waitMs)) {
            throw "Gateway failed to exit in $waitMs ms. $output"
        }
        if (!$stdout.Wait(5000) -or !$stderr.Wait(5000)) {
            throw 'A staged subprocess held the output pipe open after gateway exit.'
        }
        [void]$output.Append($stdout.GetAwaiter().GetResult())
        [void]$output.Append($stderr.GetAwaiter().GetResult())
        $lines = $output.ToString()
        if ($p.ExitCode -ne 0 -or !$lines.Contains('[Gateway] Shutting down...') -or
            (!$StopEvent -and !$lines.Contains('[HUD] Renderer bridge ready.'))) {
            throw "Gateway smoke failed with exit $($p.ExitCode). $lines"
        }
        $lines -split '\r?\n' | Where-Object { $_ -match '^\[(HUD\] Renderer bridge ready|Gateway\] (Ready!|Shutting down))' }
        Write-Output "Gateway $($psi.Arguments): exit $($p.ExitCode)."
    } finally {
        if ($p) {
            if (!$p.HasExited) {
                $p.Kill($true)
                $p.WaitForExit()
            }
            $p.Dispose()
        }
        if ($event) {
            $event.Dispose()
        }
    }
    $helperPath = Join-Path $stage 'vcam_hud_helper.exe'
    if (Get-Process vcam_hud_helper -ErrorAction SilentlyContinue | Where-Object Path -eq $helperPath) {
        throw "Staged helper still running: $helperPath"
    }
}

foreach ($path in @($work, $stage, $zip, $finalStage, $finalZip)) {
    Assert-OutputChild $path
}
if (Test-Within $hud $stage) {
    throw 'Output must be outside the HUD input directory.'
}
if ($SmokeTest -and (Test-Within $build $stage)) {
    throw 'Run the portable smoke test with an output directory outside the build directory.'
}
[void][IO.Directory]::CreateDirectory($stage)
$preserveBackup = $false
try {
    Stage-File (Join-Path $repo 'LICENSE') 'LICENSE'
    Stage-File (Join-Path $repo 'THIRD_PARTY_NOTICES.txt') 'THIRD_PARTY_NOTICES.txt'
    $licenseManifest = Join-Path $build 'release-licenses.txt'
    if (!(Test-Path -LiteralPath $licenseManifest -PathType Leaf)) {
        throw 'Reconfigure the CEF-enabled gateway build to generate release-licenses.txt.'
    }
    foreach ($notice in (Import-Csv -LiteralPath $licenseManifest -Delimiter '|')) {
        if ($notice.File -notmatch '^[a-zA-Z0-9][a-zA-Z0-9._-]*$') {
            throw "Invalid license filename in release-licenses.txt: $($notice.File)"
        }
        Stage-File $notice.Source "licenses/$($notice.File)"
    }
    foreach ($file in $runtime) {
        Stage-File (Join-Path $build "gateway\$file") $file
    }
    $locales = @(Get-ChildItem -LiteralPath (Join-Path $build 'gateway\locales') -File -Filter '*.pak')
    if (!$locales.Count) {
        throw 'No CEF locale packs found.'
    }
    foreach ($file in $locales) {
        Stage-File $file.FullName "locales/$($file.Name)"
    }
    if (!(Test-Path -LiteralPath (Join-Path $hud 'index.html') -PathType Leaf)) {
        throw 'Build the HUD first with pnpm --dir hud build.'
    }
    if (!(Test-Path -LiteralPath (Join-Path $hud 'THIRD_PARTY_LICENSES.md') -PathType Leaf)) {
        throw 'Rebuild the HUD with pnpm --dir hud build to include its third-party licenses.'
    }
    foreach ($file in (Get-ChildItem -LiteralPath $hud -Recurse -Force -File)) {
        Stage-File $file.FullName ('hud/' + [IO.Path]::GetRelativePath($hud, $file.FullName).Replace('\','/'))
    }
    $pluginFile = 'or_vcam_mobu.dll'
    $primaryPlugin = Join-Path $build "plugins\motionbuilder\$pluginFile"
    $primaryYear = $null
    if (Test-Path -LiteralPath $primaryPlugin -PathType Leaf) {
        $primaryYear = Get-MobuBinaryVersion $primaryPlugin
        if ($primaryYear -notin $mobuReleases) {
            throw "Unsupported MotionBuilder $primaryYear in $primaryPlugin."
        }
    }
    $includedYears = foreach ($year in $mobuReleases) {
        if ($MobuVersions -and $year -notin $MobuVersions) {
            continue
        }
        $override = $PSBoundParameters["Mobu${year}PluginDir"]
        if ($override) {
            $source = Join-Path $override $pluginFile
        } elseif ($year -eq $primaryYear) {
            $source = $primaryPlugin
        } else {
            $source = Join-Path $repo "$(Get-MobuBuildFolder $year)\plugins\motionbuilder\$pluginFile"
        }
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
            if ($override -or $MobuVersions) {
                throw "Missing MotionBuilder $year plug-in: $source"
            }
            continue
        }
        $source = (Resolve-Path -LiteralPath $source).ProviderPath
        $sourceYear = Get-MobuBinaryVersion $source
        if ($sourceYear -ne $year) {
            # An older build/ tree can hold a different SDK. Its DLL is already
            # accounted for under primaryYear when discovering available builds.
            if (!$override -and !$MobuVersions -and $source -eq $primaryPlugin) {
                continue
            }
            throw "$source was built for MotionBuilder $sourceYear. Cannot package it for $year."
        }
        Stage-File $source "plugins/mobu$year/$pluginFile"
        $year
    }
    if (!$includedYears) {
        throw 'Build at least one MotionBuilder plug-in before packaging.'
    }
    foreach ($script in @('install_mobu_plugin.ps1', 'mobu_versions.ps1', 'configure_firewall.ps1')) {
        Stage-File (Join-Path $PSScriptRoot $script) "scripts/$script"
    }

    $supported = $includedYears -join ', '
    [IO.File]::WriteAllText((Join-Path $stage 'README.txt'), @"
Unreal VCam for MotionBuilder $Version
Windows x64. Included MotionBuilder plug-ins: $supported.

1. Extract the whole ZIP into a permanent folder. Install the Microsoft Visual C++ x64 runtime if needed.
2. Close MotionBuilder. Open vcam_launcher.exe, select your MotionBuilder version and click Install MoBu Plugin.
   UserEnv installs for the current user. Sign out and back in to refresh the plug-in path.
   For side-by-side releases, select System. Each host needs its matching DLL listed above.
3. Click Configure Windows Firewall and approve the Windows elevation prompt.
4. Click Start Gateway. In MotionBuilder, add Unreal VCam from Templates > Devices, choose
   Create VCam Camera, and enable Online and Live.
5. Connect the iPad or iPhone to the same LAN. In Unreal VCam, choose the discovery name
   or enter the launcher's LAN IP:Port. Stop Gateway or choose Exit from the tray when finished.
"@, $utf8)
    $manifest.Add('README.txt')
    $hashes = @{}
    $checksumLines = foreach ($name in ($manifest | Sort-Object -CaseSensitive)) {
        $digest = (Get-FileHash -LiteralPath (Join-Path $stage $name)).Hash.ToLowerInvariant()
        $hashes[$name] = $digest
        "$digest  $name"
    }
    $checksumPath = Join-Path $stage 'checksums.sha256'
    [IO.File]::WriteAllLines($checksumPath, [string[]]$checksumLines, $utf8)
    $manifest.Add('checksums.sha256')
    $hashes['checksums.sha256'] = (Get-FileHash -LiteralPath $checksumPath).Hash

    if ($SmokeTest) {
        # Exercise a fresh artist install even on a workstation with an older plug-in installed.
        $savedLocal = $env:LOCALAPPDATA
        try {
            $env:LOCALAPPDATA = Join-Path $work 'smoke-user'
            foreach ($year in $includedYears) {
                & (Join-Path $stage 'scripts\install_mobu_plugin.ps1') -MobuVersion $year -Mode UserEnv -DryRun
            }
            if (Test-Path -LiteralPath $env:LOCALAPPDATA) {
                throw 'Installer dry run created files.'
            }
        } finally {
            $env:LOCALAPPDATA = $savedLocal
        }
        & (Join-Path $stage 'scripts\configure_firewall.ps1') -DryRun
        Test-Gateway
        Test-Gateway -StopEvent
        # CEF writes this runtime log beside the executable during the HUD smoke test.
        $cefLog = Join-Path $stage 'vcam_cef.log'
        if (Test-Path -LiteralPath $cefLog) {
            Remove-Item -LiteralPath $cefLog
        }
    }
    Test-Stage
    Compress-Archive -LiteralPath $stage -DestinationPath $zip -Force
    if ($SmokeTest) {
        Test-Zip
    }

    # Publish the pair only after verification. Restore the previous pair if either rename fails.
    $oldStage = Join-Path $work 'previous-stage'
    $oldZip = Join-Path $work 'previous.zip'
    Assert-OutputChild $oldStage
    Assert-OutputChild $oldZip
    $publishedStage = $false
    $lock = [IO.FileStream]::new((Join-Path $outputRoot ".$package.lock"), [IO.FileMode]::OpenOrCreate,
        [IO.FileAccess]::Write, [IO.FileShare]::None, 1, [IO.FileOptions]::DeleteOnClose)
    try {
        if (Test-Path -LiteralPath $finalStage) {
            [IO.Directory]::Move($finalStage, $oldStage)
        }
        if (Test-Path -LiteralPath $finalZip) {
            [IO.File]::Move($finalZip, $oldZip)
        }
        [IO.Directory]::Move($stage, $finalStage)
        $publishedStage = $true
        [IO.File]::Move($zip, $finalZip)
    } catch {
        $preserveBackup = $true
        if ($publishedStage) {
            [IO.Directory]::Move($finalStage, $stage)
        }
        if (Test-Path -LiteralPath $oldStage) {
            [IO.Directory]::Move($oldStage, $finalStage)
        }
        if (Test-Path -LiteralPath $oldZip) {
            [IO.File]::Move($oldZip, $finalZip)
        }
        $preserveBackup = $false
        throw
    } finally {
        $lock.Dispose()
    }
    Write-Output "Published $finalZip ($((Get-Item -LiteralPath $finalZip).Length) bytes). MotionBuilder: $supported."
} finally {
    if ($preserveBackup) {
        Write-Warning "Could not restore the previous release. Its backup is in $work."
    } else {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
