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

function Invoke-RedirectedBuildCommand($Activity, $Command, $Arguments, $Timer) {
    $executable = (Get-Command $Command -CommandType Application | Select-Object -First 1).Source
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.WorkingDirectory = (Get-Location).ProviderPath
    $startInfo.UseShellExecute = $false
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    if ([IO.Path]::GetExtension($executable) -in '.cmd', '.bat') {
        $startInfo.FileName = $env:COMSPEC
        # cmd /s strips the outer quotes. Keep the batch path quoted through that pass.
        $startInfo.Environment['VCAM_BUILD_BATCH'] = $executable
        $quotedArguments = foreach ($argument in $Arguments) {
            '"{0}"' -f $argument
        }
        $startInfo.Arguments = '/d /v:off /s /c ""%VCAM_BUILD_BATCH%" {0}"' -f ($quotedArguments -join ' ')
    } else {
        $startInfo.FileName = $executable
        foreach ($argument in $Arguments) {
            $startInfo.ArgumentList.Add($argument)
        }
    }

    $process = [Diagnostics.Process]::new()
    try {
        $process.StartInfo = $startInfo
        [void]$process.Start()
        $streams = @(
            @{ Reader = $process.StandardOutput; Writer = [Console]::Out }
            @{ Reader = $process.StandardError; Writer = [Console]::Error }
        )
        foreach ($stream in $streams) {
            $stream.Buffer = [char[]]::new(4096)
            $stream.Read = $stream.Reader.ReadAsync($stream.Buffer, 0, $stream.Buffer.Length)
        }

        # Only this loop writes output or updates the clock. Each pipe has one outstanding read.
        $lastActivityMs = [Environment]::TickCount64
        do {
            $pendingReads = foreach ($stream in $streams) {
                if ($null -eq $stream.Read) {
                    continue
                }
                if ($stream.Read.IsCompleted) {
                    $count = $stream.Read.GetAwaiter().GetResult()
                    if ($count -eq 0) {
                        $stream.Read = $null
                        continue
                    }
                    $stream.Writer.Write($stream.Buffer, 0, $count)
                    $stream.Writer.Flush()
                    $stream.LineOpen = $stream.Buffer[$count - 1] -ne "`n"
                    $lastActivityMs = [Environment]::TickCount64
                    $stream.Read = $stream.Reader.ReadAsync($stream.Buffer, 0, $stream.Buffer.Length)
                }
                $stream.Read
            }

            $finished = !$pendingReads -and $process.HasExited
            if ($finished -or [Environment]::TickCount64 - $lastActivityMs -ge 10000) {
                foreach ($stream in $streams) {
                    if ($stream.LineOpen) {
                        $stream.Writer.WriteLine()
                        $stream.LineOpen = $false
                    }
                }
                if (!$finished) {
                    Write-Host ("[{0}s elapsed] {1}" -f [int]$Timer.Elapsed.TotalSeconds, $Activity)
                    $lastActivityMs = [Environment]::TickCount64
                }
            }
            if ($pendingReads) {
                [void][Threading.Tasks.Task]::WaitAny([Threading.Tasks.Task[]]$pendingReads, 250)
            } elseif (!$finished) {
                [void]$process.WaitForExit(250)
            }
        } until ($finished)
        return $process.ExitCode
    }
    finally {
        $process.Dispose()
    }
}

function Invoke-BuildStep([string] $Activity, [string] $Command, [string[]] $Arguments) {
    Write-Host "==> $Activity"
    Write-Host "    $Command $($Arguments -join ' ')"

    $timer = [Diagnostics.Stopwatch]::StartNew()
    if ([Console]::IsOutputRedirected -or [Console]::IsErrorRedirected) {
        $exitCode = Invoke-RedirectedBuildCommand $Activity $Command $Arguments $timer
    } else {
        $progressJob = Start-ThreadJob -StreamingHost $Host -ArgumentList $Activity, $timer, $Host.UI.RawUI -ScriptBlock {
            param($activity, $timer, $rawUI)

            function Get-ConsoleSnapshot {
                try {
                    $cursor = $rawUI.CursorPosition
                } catch {
                    return
                }
                $text = ''
                try {
                    # Scrolling can leave the cursor parked on a blank bottom row.
                    $top = [Math]::Max(0, $cursor.Y - $rawUI.WindowSize.Height + 1)
                    $region = [Management.Automation.Host.Rectangle]::new(0, $top, $rawUI.BufferSize.Width - 1, $cursor.Y)
                    $text = -join $rawUI.GetBufferContents($region).Character
                } catch {
                    # Some hosts expose only the cursor position.
                }
                [pscustomobject]@{ Cursor = $cursor; Text = $text }
            }

            $previous = Get-ConsoleSnapshot
            $lastActivityMs = [Environment]::TickCount64
            while ($true) {
                Start-Sleep -Seconds 1
                $current = Get-ConsoleSnapshot
                if ($current.Cursor -ne $previous.Cursor -or $current.Text -cne $previous.Text) {
                    $lastActivityMs = [Environment]::TickCount64
                } elseif ([Environment]::TickCount64 - $lastActivityMs -ge 10000) {
                    if ($current.Cursor.X -gt 0) {
                        Write-Host ''
                    }
                    Write-Host ("[{0}s elapsed] {1}" -f [int]$timer.Elapsed.TotalSeconds, $activity)
                    $current = Get-ConsoleSnapshot
                    $lastActivityMs = [Environment]::TickCount64
                }
                $previous = $current
            }
        }
        try {
            & $Command @Arguments
            $exitCode = $LASTEXITCODE
        }
        finally {
            $progressJob | Remove-Job -Force
            try {
                $column = $Host.UI.RawUI.CursorPosition.X
            } catch {
                $column = 0
            }
            if ($column -gt 0) {
                Write-Host ''
            }
        }
    }
    if ($exitCode -ne 0) {
        throw "$Activity failed. $Command exited with code $exitCode."
    }
    Write-Host ("==> Done ({0}s): {1}" -f [int]$timer.Elapsed.TotalSeconds, $Activity)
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

    Write-Host ''
    Write-Host '============================================================'
    Write-Host "Build complete. Gateway and launcher: $(Join-Path $repo "$buildDir\gateway")"
    if (!$GatewayOnly) {
        Write-Host "MotionBuilder plug-in: $(Join-Path $repo "$buildDir\plugins\motionbuilder\or_vcam_mobu.dll")"
    }
    Write-Host '============================================================'
}
finally {
    Pop-Location
}
