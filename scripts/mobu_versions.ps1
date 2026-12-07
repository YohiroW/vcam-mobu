$mobuReleases = @('2024', '2025', '2026', '2027')

function Get-MobuBuildFolder([string] $year) {
    if ($year -eq '2026') {
        return 'build'
    }
    return "build-$year"
}

function Get-MobuBinaryVersion([string] $path) {
    # Both fbsdk.lib and a linked MSVC device DLL contain the SDK's versioned C++ symbols.
    $symbols = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($path))
    if ($symbols -notmatch '@ORSDK(20[0-9]{2})@@') {
        throw "Cannot identify the OpenReality SDK version in $path."
    }
    return $Matches[1]
}
