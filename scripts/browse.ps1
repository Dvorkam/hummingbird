# Launches Hummingbird with the layout diagnostics turned on, in ONE process, so
# the environment cannot miss it.
#
#   scripts\browse.ps1                       # invariants reported, no capture
#   scripts\browse.ps1 -Capture wider        # capture the first width balloon
#   scripts\browse.ps1 -Capture 1 -State     # capture anything; add relayout tracing
#
# This exists because setting `$env:HB_DEBUG_LAYOUT_INVARIANTS` in one shell and
# starting the browser from another is silent when it fails: the log simply has
# no invariant lines, which reads exactly like a page with no violations. One
# seznam.cz browse was spent that way (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1). The
# engine now announces the net at startup; this script is the other half, making
# the vars and the process the same shell's business.
param(
    # Substring of the invariant name to aim the capture at, e.g. "wider" for
    # "box wider than the document". "1" captures whichever violation comes
    # first. Omitted, no capture is armed.
    [string]$Capture = "",
    # Relayout/scroll tracing (HB_DEBUG_LAYOUT_STATE). Separate because it is
    # noisy and answers a different question.
    [switch]$State,
    [string]$Config = "Release"
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $repo "build\$Config\Hummingbird.exe"
if (-not (Test-Path $exe)) {
    throw "No browser at $exe - run scripts\build.ps1 first."
}

# Fail loudly on a stale binary. Verifying a fix against the previous build is a
# whole browse wasted, and the mtimes are right here to be compared.
$newestSource = Get-ChildItem (Join-Path $repo "src") -Recurse -Include *.cpp, *.h |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
$built = (Get-Item $exe).LastWriteTime
if ($newestSource -and $newestSource.LastWriteTime -gt $built) {
    Write-Warning "$($newestSource.Name) is newer than Hummingbird.exe ($($newestSource.LastWriteTime) > $built)."
    Write-Warning "Run scripts\build.ps1 first, or this session tests the previous build."
}

# Dot-sourced or run in the caller's session, these assignments OUTLIVE the
# script: every later browser launch from the same shell would silently inherit
# invariant checking and tracing, and the next log would be full of diagnostics
# nobody asked for. Saved and restored in `finally`, so Ctrl-C restores them too.
$names = @("HB_DEBUG_LAYOUT_INVARIANTS", "HB_DEBUG_LAYOUT_CAPTURE", "HB_DEBUG_LAYOUT_STATE")
$saved = @{}
foreach ($name in $names) { $saved[$name] = [Environment]::GetEnvironmentVariable($name) }

$set = {
    param($name, $value)
    if ($null -eq $value) {
        Remove-Item "env:$name" -ErrorAction SilentlyContinue
    } else {
        Set-Item "env:$name" $value
    }
}

try {
    # `if` rather than `?:`. The ternary is PowerShell 7 syntax and this script
    # is the one thing a reporter runs before anything else, so it must not fail
    # to PARSE under the `powershell.exe` that ships with Windows — a syntax
    # error there is indistinguishable from the browser being broken.
    $captureValue = if ($Capture) { $Capture } else { $null }
    $stateValue = if ($State) { "1" } else { $null }
    & $set "HB_DEBUG_LAYOUT_INVARIANTS" "1"
    & $set "HB_DEBUG_LAYOUT_CAPTURE" $captureValue
    & $set "HB_DEBUG_LAYOUT_STATE" $stateValue

    Write-Host "HB_DEBUG_LAYOUT_INVARIANTS=1"
    if ($Capture) { Write-Host "HB_DEBUG_LAYOUT_CAPTURE=$Capture" }
    if ($State) { Write-Host "HB_DEBUG_LAYOUT_STATE=1" }
    Write-Host "launching $exe (built $built)"
    & $exe @args
} finally {
    foreach ($name in $names) { & $set $name $saved[$name] }
}
