# Screenshots one page in Hummingbird AND a reference browser, headless, at the
# same viewport, and writes both PNGs, a diff image and a mismatch summary into
# a fresh run directory.
#
#   scripts\ref_diff.ps1 https://example.com
#   scripts\ref_diff.ps1 m10                                # an example.dev demo page
#   scripts\ref_diff.ps1 tests\fixtures\some.html -Size 1024,768
#   scripts\ref_diff.ps1 https://news.ycombinator.com -Reference edge -FullPage
#
# Output: runs\refdiff\<timestamp>-<slug>\ holding hummingbird.png,
# reference.png, diff.png (mismatched pixels red over a faded copy of the
# reference), summary.txt / summary.json, and both browsers' logs.
#
# Both browsers get the SAME screenshot arguments — Chrome's headless flags,
# which Hummingbird accepts for exactly this reason:
#   --headless --hide-scrollbars --force-device-scale-factor=1 --disable-gpu
#   --window-size=W,H --screenshot=<png> --timeout=<ms> <url>
# Both honour --hide-scrollbars: Hummingbird leaves out its overlay thumbs.
#
# The reference additionally gets, because these are about the machine rather
# than the screenshot:
#   --user-data-dir=<throwaway>  never touch, or collide with, a Chrome the user
#                                has open (Hummingbird always starts from an
#                                empty in-memory profile); with -ReferenceProfile
#                                the throwaway starts as a copy of that seed;
#   --blink-settings=preferredColorScheme=1
#                                light colour scheme. Hummingbird has no dark
#                                mode, and without this a Windows set to dark
#                                hands Chrome `prefers-color-scheme: dark` and
#                                the reference changes with the desktop theme.
#
# A local file or demo page is served over http://127.0.0.1 from a short-lived
# Python http.server, so both browsers load the same URL the same way
# (Hummingbird refuses file:// by design). Demo pages are the files behind
# example.dev/<name> (assets\stub\pages\<name>.html); absolute example.dev links
# inside them resolve only in Hummingbird, which serves that host itself.
#
# The number to read is "mismatch": the share of pixels where any channel
# differs by more than -Tolerance. Font rasterisation differs between any two
# engines, so expect a few percent on text-heavy pages even when the layout is
# right; look at diff.png to tell a misplaced block from anti-aliasing.
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$Target,
    # Viewport WIDTH,HEIGHT in CSS pixels (= device pixels: scale factor 1).
    # `-Size 1280,800` arrives as a two-element array, "1280x800" as a string;
    # both work.
    [string[]]$Size = @("1280", "800"),
    [ValidateSet("chrome", "edge")]
    [string]$Reference = "chrome",
    # Explicit reference browser executable; overrides -Reference's default path.
    [string]$ReferencePath = "",
    # Whole document height. Hummingbird runs first; Chrome's window is then
    # sized to the height Hummingbird captured, since Chrome's command line has
    # no full-page screenshot of its own.
    [switch]$FullPage,
    # Per-channel difference (0-255) a pixel may have and still count as equal.
    [int]$Tolerance = 16,
    [int]$TimeoutMs = 30000,
    [string]$Config = "Release",
    [string]$OutRoot = "",
    # A seed Chrome profile (a --user-data-dir) the reference starts from, for
    # sites that put a consent wall in front of their pages: Seznam's articles
    # show "To proceed, we require your consent..." to an empty profile, and
    # Hummingbird, which does not run the consent script, shows the article.
    # Each run COPIES the seed, so the seed never changes and runs never share
    # a live profile. Default: $env:HB_REFDIFF_PROFILE. Create it with
    # -SetupReferenceProfile.
    [string]$ReferenceProfile = $env:HB_REFDIFF_PROFILE,
    # Opens a normal (visible) Chrome window on -Target with -ReferenceProfile,
    # so a person can accept the consent once; then close the window. Captures
    # nothing.
    [switch]$SetupReferenceProfile,
    # Chrome's --virtual-time-budget in ms: lets the reference's scripts run
    # that long (in virtual time) before the capture. 0 = Chrome's default,
    # capture at load.
    [int]$ReferenceSettleMs = 0
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $repo "build\$Config\Hummingbird.exe"
if (-not (Test-Path $exe)) {
    throw "No browser at $exe - run scripts\build.ps1 first."
}

# Fail loudly on a stale binary: a diff of the previous build is a wasted run.
$newestSource = Get-ChildItem (Join-Path $repo "src") -Recurse -Include *.cpp, *.h |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
$built = (Get-Item $exe).LastWriteTime
if ($newestSource -and $newestSource.LastWriteTime -gt $built) {
    Write-Warning "$($newestSource.Name) is newer than Hummingbird.exe ($($newestSource.LastWriteTime) > $built)."
    Write-Warning "Run scripts\build.ps1 first, or this diff measures the previous build."
}

$sizeText = $Size -join ","
if ($sizeText -notmatch '^\s*(\d+)\s*[,x]\s*(\d+)\s*$') { throw "-Size expects WIDTH,HEIGHT, got '$sizeText'" }
$width = [int]$Matches[1]
$height = [int]$Matches[2]

if (-not $ReferencePath) {
    $ReferencePath = if ($Reference -eq "edge") {
        "C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
    } else {
        "C:\Program Files\Google\Chrome\Application\chrome.exe"
    }
}
if (-not (Test-Path $ReferencePath)) { throw "No reference browser at $ReferencePath (use -ReferencePath)." }

# --- what to load -----------------------------------------------------------
$serveDir = $null
$serveFile = $null
if ($Target -match '^https?://') {
    $url = $Target
    if ($Target -match '^https?://example\.dev(/|$)') {
        Write-Warning "example.dev exists only inside Hummingbird; pass the page name (e.g. 'm10') to serve it to both browsers."
    }
} elseif (Test-Path $Target -PathType Leaf) {
    $item = Get-Item $Target
    $serveDir = $item.DirectoryName
    $serveFile = $item.Name
} else {
    $page = Join-Path $repo "assets\stub\pages\$Target.html"
    if (-not (Test-Path $page)) { throw "'$Target' is not a URL, a file, or a demo page (no $page)." }
    $serveDir = Split-Path -Parent $page
    $serveFile = "$Target.html"
}

if ($SetupReferenceProfile) {
    if (-not $ReferenceProfile) { throw "-SetupReferenceProfile needs -ReferenceProfile <dir> (or HB_REFDIFF_PROFILE)." }
    if (-not $url) { throw "-SetupReferenceProfile needs an http(s) URL, the site whose consent to accept." }
    New-Item -ItemType Directory -Force -Path $ReferenceProfile | Out-Null
    Start-Process -FilePath $ReferencePath -ArgumentList @("--user-data-dir=`"$ReferenceProfile`"", "--no-first-run",
        "--no-default-browser-check", $url) | Out-Null
    Write-Host "Opened $ReferencePath on $url with the profile $ReferenceProfile."
    Write-Host "Accept the site's consent, close that window, then run ref_diff with -ReferenceProfile (or set HB_REFDIFF_PROFILE)."
    exit 0
}
# Absolute once, here: Chrome, Test-Path and robocopy would each resolve a
# relative path against their own idea of the current directory.
if ($ReferenceProfile) { $ReferenceProfile = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $ReferenceProfile)) }
if ($ReferenceProfile -and -not (Test-Path $ReferenceProfile -PathType Container)) {
    throw "No reference profile at $ReferenceProfile (create it with -SetupReferenceProfile)."
}

# --- run directory ----------------------------------------------------------
if (-not $OutRoot) { $OutRoot = Join-Path $repo "runs\refdiff" }
# Absolute: the profile cleanup below runs rd with the \\?\ prefix, which takes
# no relative path.
$OutRoot = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $OutRoot))
$slugSource = if ($serveFile) { $serveFile } else { $Target -replace '^https?://', '' }
$slug = ($slugSource -replace '[^A-Za-z0-9]+', '-').Trim('-').ToLowerInvariant()
if ($slug.Length -gt 40) { $slug = $slug.Substring(0, 40).Trim('-') }
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$runDir = Join-Path $OutRoot "$stamp-$slug"
$suffix = 1
while (Test-Path $runDir) { $runDir = Join-Path $OutRoot "$stamp-$slug-$suffix"; $suffix++ }
New-Item -ItemType Directory -Force -Path $runDir | Out-Null

$hbPng = Join-Path $runDir "hummingbird.png"
$refPng = Join-Path $runDir "reference.png"
$diffPng = Join-Path $runDir "diff.png"

# Runs an executable with an argument list, waits at most $limitMs, and returns
# its exit code (or $null if it had to be killed). Output goes to files so a
# chatty browser cannot fill a pipe and stall.
function Invoke-Browser([string]$path, [string[]]$arguments, [string]$stdout, [string]$stderr, [int]$limitMs) {
    $quoted = $arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    $process = Start-Process -FilePath $path -ArgumentList $quoted -NoNewWindow -PassThru `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    # Windows PowerShell 5.1 reports an empty ExitCode for a Start-Process'd
    # process unless its handle was opened while it was still running.
    $null = $process.Handle
    if (-not $process.WaitForExit($limitMs)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        return $null
    }
    return $process.ExitCode
}

# Chrome 157 (seen 2026-11-15) returns from chrome.exe within ~0.1 s and writes
# the screenshot from a detached browser process a moment later, so "the
# launcher exited" no longer means "the PNG is written". Wait (for at most the
# launch limit again) until no process is using this run's throwaway profile,
# then until the PNG exists and its size has stopped changing. Before this, the
# script reported "wrote no screenshot" while the PNG landed a second later, and
# deleted the profile under the running browser.
function Wait-ReferenceBrowser([string]$profileDir, [string]$png, [int]$limitMs) {
    $deadline = (Get-Date).AddMilliseconds($limitMs)
    # Full path: a relative -OutRoot would not match the browser's command line.
    $needle = [IO.Path]::GetFullPath($profileDir).ToLowerInvariant()
    while ((Get-Date) -lt $deadline) {
        $alive = Get-CimInstance Win32_Process -Filter "Name='chrome.exe' or Name='msedge.exe'" -ErrorAction SilentlyContinue |
            Where-Object { $_.CommandLine -and $_.CommandLine.ToLowerInvariant().Contains($needle) }
        if (-not $alive) { break }
        Start-Sleep -Milliseconds 200
    }
    $lastSize = -1
    while ((Get-Date) -lt $deadline) {
        if (Test-Path $png) {
            $size = (Get-Item $png).Length
            if ($size -gt 0 -and $size -eq $lastSize) { return $true }
            $lastSize = $size
        }
        Start-Sleep -Milliseconds 200
    }
    return (Test-Path $png)
}

$server = $null
$savedLogFile = [Environment]::GetEnvironmentVariable("HB_LOG_FILE")
try {
    if ($serveDir) {
        $python = Get-Command python -ErrorAction SilentlyContinue
        if (-not $python) { throw "Serving a local page needs Python on PATH (python -m http.server)." }
        # The real interpreter, not whatever `python` resolves to: under pyenv
        # that is a shim which starts the interpreter as a CHILD, and stopping
        # the shim in `finally` left the server running — and, under Windows
        # PowerShell 5.1, holding this script's output pipe open so it never
        # returned. Found in this script's first end-to-end run.
        $pythonExe = (& $python.Source -c "import sys; print(sys.executable)").Trim()
        if (-not $pythonExe -or -not (Test-Path $pythonExe)) { $pythonExe = $python.Source }
        $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
        $listener.Start()
        $port = $listener.LocalEndpoint.Port
        $listener.Stop()
        $server = Start-Process -FilePath $pythonExe -PassThru -WindowStyle Hidden `
            -ArgumentList @("-m", "http.server", "$port", "--bind", "127.0.0.1", "--directory", "`"$serveDir`"") `
            -RedirectStandardOutput (Join-Path $runDir "server-stdout.txt") `
            -RedirectStandardError (Join-Path $runDir "server.log")
        $url = "http://127.0.0.1:$port/$serveFile"
        $deadline = (Get-Date).AddSeconds(10)
        while ($true) {
            try {
                Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 2 | Out-Null
                break
            } catch {
                if ((Get-Date) -gt $deadline) { throw "The local server for $serveDir did not come up on port $port." }
                Start-Sleep -Milliseconds 200
            }
        }
    }

    $shared = @("--headless", "--hide-scrollbars", "--force-device-scale-factor=1", "--disable-gpu")
    $limit = $TimeoutMs + 30000

    # Hummingbird first: with -FullPage its PNG decides the reference height.
    $hbArgs = $shared + @("--window-size=$width,$height", "--screenshot=$hbPng", "--timeout=$TimeoutMs")
    if ($FullPage) { $hbArgs += "--full-page" }
    $hbArgs += $url
    $env:HB_LOG_FILE = Join-Path $runDir "hummingbird.log"
    Write-Host "hummingbird: $exe (built $built)"
    $hbExit = Invoke-Browser $exe $hbArgs (Join-Path $runDir "hummingbird-stdout.txt") `
        (Join-Path $runDir "hummingbird-stderr.txt") $limit
    $hbSays = ((Get-Content (Join-Path $runDir "hummingbird-stdout.txt"), (Join-Path $runDir "hummingbird-stderr.txt") -ErrorAction SilentlyContinue) |
        Where-Object { $_.StartsWith("[headless]") }) -join " "
    Write-Host "  exit $hbExit $hbSays"
    if (-not (Test-Path $hbPng)) { throw "Hummingbird wrote no screenshot (exit $hbExit). See $runDir." }

    Add-Type -AssemblyName System.Drawing
    $refHeight = $height
    if ($FullPage) {
        $probe = [System.Drawing.Image]::FromFile($hbPng)
        $refHeight = $probe.Height
        $probe.Dispose()
    }

    $profileDir = Join-Path $runDir "reference-profile"
    if ($ReferenceProfile) {
        # A copy, not the seed: Chrome rewrites its profile on every run, and the
        # Singleton* files would make a second run think the first still owns it.
        # robocopy, not Copy-Item: profile paths nested under a run directory
        # pass 260 characters, which Windows PowerShell 5.1's Copy-Item cannot
        # create. Exit codes below 8 mean success.
        $null = & robocopy $ReferenceProfile $profileDir /E /XF "Singleton*" "lockfile" /XD "Cache" "Code Cache" "GPUCache" "CacheStorage" /R:0 /W:0 /NFL /NDL /NJH /NJS /NP
        if ($LASTEXITCODE -ge 8) { throw "Copying the reference profile $ReferenceProfile failed (robocopy exit $LASTEXITCODE)." }
    }
    $refArgs = $shared + @("--window-size=$width,$refHeight", "--screenshot=$refPng", "--timeout=$TimeoutMs",
        "--user-data-dir=$profileDir", "--no-first-run", "--no-default-browser-check",
        "--blink-settings=preferredColorScheme=1")
    if ($ReferenceSettleMs -gt 0) { $refArgs += "--virtual-time-budget=$ReferenceSettleMs" }
    $refArgs += $url
    Write-Host "reference:   $ReferencePath"
    $refExit = Invoke-Browser $ReferencePath $refArgs (Join-Path $runDir "reference-stdout.txt") `
        (Join-Path $runDir "reference-stderr.txt") $limit
    Write-Host "  exit $refExit"
    $null = Wait-ReferenceBrowser $profileDir $refPng $limit
    Remove-Item -Recurse -Force $profileDir -ErrorAction SilentlyContinue
    # A copied seed profile nests past 260 characters, which Remove-Item
    # cannot delete on Windows PowerShell 5.1; `rd` with the \\?\ prefix can.
    if (Test-Path $profileDir) { cmd /c rd /s /q "\\?\$profileDir" 2>$null }
    if (-not (Test-Path $refPng)) { throw "The reference browser wrote no screenshot (exit $refExit). See $runDir." }
} finally {
    if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
    if ($null -eq $savedLogFile) { Remove-Item env:HB_LOG_FILE -ErrorAction SilentlyContinue } else { $env:HB_LOG_FILE = $savedLogFile }
}

# --- diff -------------------------------------------------------------------
# The per-pixel loop is C#, compiled on the fly: a PowerShell loop over a
# million pixels takes minutes. It touches only byte arrays, so it needs no
# assembly references and compiles the same under Windows PowerShell 5.1 and
# PowerShell 7 (System.Drawing's types do not: on 7 they pull in internal GDI+
# assemblies Add-Type cannot reference). PNG decode/encode stays in
# PowerShell, through System.Drawing, which both editions can load.
if (-not ("HbRefDiff" -as [type])) {
    Add-Type -TypeDefinition @"
public static class HbRefDiff {
    // a, b: 32bpp BGRA rows of the given strides. Writes the diff into `outPixels`
    // (width = max, height = max, stride = maxW*4) and returns
    // [compared, mismatched, maxDelta, outsideOverlap].
    public static long[] Compare(byte[] a, int aw, int ah, int astride, byte[] b, int bw, int bh, int bstride,
                                 byte[] outPixels, int tolerance) {
        int w = System.Math.Max(aw, bw), h = System.Math.Max(ah, bh);
        long compared = 0, mismatched = 0, maxDelta = 0, outside = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int o = (y * w + x) * 4;
                bool inA = x < aw && y < ah, inB = x < bw && y < bh;
                if (!inA || !inB) {
                    outside++;
                    outPixels[o] = 255; outPixels[o + 1] = 0; outPixels[o + 2] = 255; outPixels[o + 3] = 255;
                    continue;
                }
                int ia = y * astride + x * 4, ib = y * bstride + x * 4;
                int d = 0;
                for (int c = 0; c < 3; c++) {
                    int delta = System.Math.Abs(a[ia + c] - b[ib + c]);
                    if (delta > d) d = delta;
                }
                compared++;
                if (d > maxDelta) maxDelta = d;
                if (d > tolerance) {
                    mismatched++;
                    outPixels[o] = 0; outPixels[o + 1] = 0; outPixels[o + 2] = 255; outPixels[o + 3] = 255;
                } else {
                    // Faded grey of the reference, so the red reads as a location.
                    int grey = (b[ib] + b[ib + 1] + b[ib + 2]) / 3;
                    byte faded = (byte)(192 + grey / 4);
                    outPixels[o] = faded; outPixels[o + 1] = faded; outPixels[o + 2] = faded; outPixels[o + 3] = 255;
                }
            }
        }
        return new long[] { compared, mismatched, maxDelta, outside };
    }
}
"@
}

function Read-Pixels([string]$path) {
    $image = [System.Drawing.Bitmap]::new($path)
    try {
        $rect = [System.Drawing.Rectangle]::new(0, 0, $image.Width, $image.Height)
        $data = $image.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
            [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            $bytes = New-Object byte[] ($data.Stride * $image.Height)
            [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
            return @{ Bytes = $bytes; Width = $image.Width; Height = $image.Height; Stride = $data.Stride }
        } finally { $image.UnlockBits($data) }
    } finally { $image.Dispose() }
}

$a = Read-Pixels $hbPng
$b = Read-Pixels $refPng
$dw = [Math]::Max($a.Width, $b.Width)
$dh = [Math]::Max($a.Height, $b.Height)
$out = New-Object byte[] ($dw * $dh * 4)
$r = [HbRefDiff]::Compare($a.Bytes, $a.Width, $a.Height, $a.Stride, $b.Bytes, $b.Width, $b.Height, $b.Stride, $out, $Tolerance)

$diffImage = [System.Drawing.Bitmap]::new($dw, $dh, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
try {
    $rect = [System.Drawing.Rectangle]::new(0, 0, $dw, $dh)
    $data = $diffImage.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::WriteOnly,
        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        # Row by row: the bitmap's stride may be wider than dw*4.
        for ($y = 0; $y -lt $dh; $y++) {
            [System.Runtime.InteropServices.Marshal]::Copy($out, $y * $dw * 4, [IntPtr]($data.Scan0.ToInt64() + $y * $data.Stride), $dw * 4)
        }
    } finally { $diffImage.UnlockBits($data) }
    $diffImage.Save($diffPng, [System.Drawing.Imaging.ImageFormat]::Png)
} finally { $diffImage.Dispose() }

$total = $r[0] + $r[3]
$mismatch = if ($total -gt 0) { 100.0 * ($r[1] + $r[3]) / $total } else { 0.0 }
$summary = [ordered]@{
    target            = $Target
    url               = $url
    viewport          = "$width x $height"
    full_page         = [bool]$FullPage
    reference         = $ReferencePath
    reference_profile = if ($ReferenceProfile) { $ReferenceProfile } else { "(empty)" }
    reference_settle  = $ReferenceSettleMs
    hummingbird_size  = "$($a.Width) x $($a.Height)"
    reference_size    = "$($b.Width) x $($b.Height)"
    tolerance         = $Tolerance
    pixels_compared   = $r[0]
    pixels_mismatched = $r[1]
    pixels_outside    = $r[3]
    mismatch_percent  = [Math]::Round($mismatch, 3)
    max_channel_delta = $r[2]
    hummingbird_exit  = $hbExit
    hummingbird_said  = $hbSays
    reference_exit    = $refExit
    run_dir           = $runDir
}
$summary | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $runDir "summary.json")
$lines = $summary.GetEnumerator() | ForEach-Object { "{0,-18} {1}" -f $_.Key, $_.Value }
$lines | Set-Content -Encoding UTF8 (Join-Path $runDir "summary.txt")
if ($a.Width -ne $b.Width -or $a.Height -ne $b.Height) {
    Write-Warning "Screenshot sizes differ ($($a.Width)x$($a.Height) vs $($b.Width)x$($b.Height)); the non-overlap is counted as mismatch and drawn magenta."
}
Write-Host ("mismatch {0:N2}% of {1} pixels over tolerance {2} (max channel delta {3})" -f $mismatch, $total, $Tolerance, $r[2])
Write-Host "run: $runDir"
