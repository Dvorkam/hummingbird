<#
.SYNOPSIS
    Regenerates src/core/utils/UnicodeCaseData.h from the Unicode Character
    Database's case mappings.

.DESCRIPTION
    `text-transform` changed only ASCII letters, byte by byte: seznam.cz printed
    "SVěT" and "NeděLe" (T-TEXT-TRANSFORM-UNICODE-1). Nothing in the engine knew
    a single non-ASCII case pair. This table is the data half of the fix; the
    lookup lives in src/core/utils and the consumer in layout.

    Two upstream files feed it:

      * UnicodeData.txt -- the SIMPLE (one code point to one code point)
        uppercase, lowercase and titlecase mappings, fields 12, 13 and 14. An
        empty titlecase field means "same as uppercase" (UAX #44).

      * SpecialCasing.txt -- the FULL mappings that change length: German
        "ß" uppercases to "SS", the "ﬁ" ligature to "FI". Only the
        UNCONDITIONAL entries are emitted. Conditional ones (Final_Sigma and the
        language-specific Turkish, Azeri and Lithuanian rules) depend on context
        or on the element's language, which a code-point table cannot express;
        their count is recorded in the header so nobody mistakes the omission
        for an oversight.

    Bundled at build time, never fetched at runtime (same reason as the public
    suffix list and the entity table). Pinned by Unicode VERSION, whose files
    are immutable once published, and by content hash, so a changed download is
    an error rather than an update. No generation timestamp: -Check must
    reproduce the file byte for byte.

.PARAMETER Version
    Unicode version directory to fetch (default: the one recorded in the
    header, or 16.0.0 for a first run). Changing it is an upgrade; read what
    moved before committing.

.PARAMETER Check
    Regenerate and fail if the committed header differs.

.EXAMPLE
    scripts/update_unicode_case.ps1
    scripts/update_unicode_case.ps1 -Version 17.0.0
    scripts/update_unicode_case.ps1 -Check
#>
[CmdletBinding()]
param(
    [string]$Version,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'lib/WebRetry.ps1')
$WebRetry = Get-WebRetryArgs
$OutputPath = Join-Path $RepoRoot 'src/core/utils/UnicodeCaseData.h'

function Get-RecordedValue([string]$name) {
    if (-not (Test-Path $OutputPath)) { return $null }
    $match = Select-String -Path $OutputPath -Pattern "$name\s*=\s*`"([^`"]+)`"" | Select-Object -First 1
    if (-not $match) { return $null }
    return $match.Matches[0].Groups[1].Value
}

function Get-UpstreamBytes([string]$url) {
    # Hash the bytes the server sent, not a re-encoding of pwsh's decoded
    # string: SpecialCasing.txt has a non-ASCII comment line, and a charset
    # guess would change the hash without the data changing.
    $response = Invoke-WebRequest -Uri $url -Headers @{ 'User-Agent' = 'hummingbird-unicode-updater' } @WebRetry
    return $response.RawContentStream.ToArray()
}

function Get-Sha256([byte[]]$bytes) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        return (($sha.ComputeHash($bytes) | ForEach-Object { '{0:x2}' -f $_ }) -join '')
    } finally {
        $sha.Dispose()
    }
}

function Write-TextFile([string]$path, [string]$text) {
    $stream = [System.IO.StreamWriter]::new($path, $false, [System.Text.UTF8Encoding]::new($false))
    $stream.NewLine = "`n"
    $stream.Write(($text -replace "`r`n", "`n"))
    $stream.Close()
}

function Get-Lines([byte[]]$raw) {
    return ([System.Text.Encoding]::UTF8.GetString($raw) -split "`n") |
        ForEach-Object { ($_ -replace '#.*$', '').Trim() } |
        Where-Object { $_ -ne '' }
}

function Format-Cp([int]$cp) { return '0x{0:X4}' -f $cp }

# A full mapping is at most three code points (UAX #44); unused slots are 0.
function Format-Seq([string]$field) {
    $cps = @($field.Trim() -split '\s+' | Where-Object { $_ -ne '' } | ForEach-Object { [Convert]::ToInt32($_, 16) })
    if ($cps.Count -lt 1 -or $cps.Count -gt 3) { throw "Unexpected full mapping length: '$field'" }
    $padded = @($cps) + @(0) * (3 - $cps.Count)
    return '{' + (($padded | ForEach-Object { Format-Cp $_ }) -join ', ') + '}'
}

function Build-Header([byte[]]$dataRaw, [string]$dataSha, [byte[]]$specialRaw, [string]$specialSha, [string]$version) {
    # Keyed by code point and emitted in key order: UnicodeData.txt is ordered
    # upstream, SpecialCasing.txt is grouped by topic and is NOT, and the C++
    # side binary-searches both.
    $simple = [System.Collections.Generic.SortedDictionary[int, string]]::new()
    foreach ($line in Get-Lines $dataRaw) {
        $f = $line -split ';'
        if ($f.Count -ne 15) { throw "UnicodeData.txt line has $($f.Count) fields: $line" }
        $cp = [Convert]::ToInt32($f[0], 16)
        $upper = if ($f[12]) { [Convert]::ToInt32($f[12], 16) } else { $cp }
        $lower = if ($f[13]) { [Convert]::ToInt32($f[13], 16) } else { $cp }
        $title = if ($f[14]) { [Convert]::ToInt32($f[14], 16) } else { $upper }
        if ($upper -eq $cp -and $lower -eq $cp -and $title -eq $cp) { continue }
        $simple.Add($cp, "    {$(Format-Cp $cp), $(Format-Cp $upper), $(Format-Cp $lower), $(Format-Cp $title)},")
    }
    if ($simple.Count -lt 2500) { throw "Only $($simple.Count) simple mappings parsed; the upstream format probably changed" }

    $full = [System.Collections.Generic.SortedDictionary[int, string]]::new()
    $conditional = 0
    foreach ($line in Get-Lines $specialRaw) {
        $f = @($line -split ';' | ForEach-Object { $_.Trim() })
        # code; lower; title; upper; [condition_list;] -- the trailing ';' leaves an empty last field.
        if ($f.Count -ge 5 -and $f[4] -ne '') { $conditional++; continue }
        if ($f.Count -lt 4) { throw "SpecialCasing.txt line has too few fields: $line" }
        $cp = [Convert]::ToInt32($f[0], 16)
        $full.Add($cp, "    {$(Format-Cp $cp), $(Format-Seq $f[1]), $(Format-Seq $f[2]), $(Format-Seq $f[3])},")
    }
    if ($full.Count -lt 80) { throw "Only $($full.Count) unconditional special casings parsed; the upstream format probably changed" }

    $sb = [System.Text.StringBuilder]::new()
    [void]$sb.Append(@"
// clang-format off
//
// GENERATED FILE -- DO NOT EDIT BY HAND.
//
// Regenerate with scripts/update_unicode_case.ps1. CI checks that this file
// matches what the generator produces.
//
// Source: Unicode Character Database $version, UnicodeData.txt (simple case
// mappings) and SpecialCasing.txt (unconditional full case mappings).
// Licence: Unicode License v3 (see THIRD_PARTY_NOTICES.md).
//
// $($simple.Count) code points with a simple mapping; $($full.Count) unconditional full
// mappings. $conditional CONDITIONAL entries of SpecialCasing.txt are deliberately
// absent: Final_Sigma depends on the surrounding letters and the rest on the
// element's language (tr, az, lt), so the consumer has to decide them, not a
// per-code-point table.
//
// Both tables are sorted by code point for binary search. A full mapping takes
// precedence over the simple one for the same code point and direction.

#pragma once

#include <cstddef>
#include <string_view>

namespace Hummingbird::Core::UnicodeCaseData {

inline constexpr std::string_view kUnicodeVersion = "$version";
inline constexpr std::string_view kUnicodeDataSha256 = "$dataSha";
inline constexpr std::string_view kSpecialCasingSha256 = "$specialSha";

struct SimpleCase {
    char32_t code_point;
    char32_t upper;
    char32_t lower;
    char32_t title;
};

// Each sequence holds one to three code points; unused slots are 0.
struct FullCase {
    char32_t code_point;
    char32_t lower[3];
    char32_t title[3];
    char32_t upper[3];
};

inline constexpr SimpleCase kSimpleCases[] = {

"@)
    foreach ($row in $simple.Values) { [void]$sb.Append("$row`n") }
    [void]$sb.Append(@"
};

inline constexpr std::size_t kSimpleCaseCount = sizeof(kSimpleCases) / sizeof(kSimpleCases[0]);

inline constexpr FullCase kFullCases[] = {

"@)
    foreach ($row in $full.Values) { [void]$sb.Append("$row`n") }
    [void]$sb.Append(@"
};

inline constexpr std::size_t kFullCaseCount = sizeof(kFullCases) / sizeof(kFullCases[0]);

}  // namespace Hummingbird::Core::UnicodeCaseData
"@)
    return $sb.ToString()
}

$recordedVersion = Get-RecordedValue 'kUnicodeVersion'
if (-not $Version) { $Version = if ($recordedVersion) { $recordedVersion } else { '16.0.0' } }
$base = "https://www.unicode.org/Public/$Version/ucd"

Write-Host "Fetching $base/UnicodeData.txt and SpecialCasing.txt ..."
$dataRaw = Get-UpstreamBytes "$base/UnicodeData.txt"
$specialRaw = Get-UpstreamBytes "$base/SpecialCasing.txt"
$dataSha = Get-Sha256 $dataRaw
$specialSha = Get-Sha256 $specialRaw

# Published UCD versions are immutable, so for the recorded version a changed
# hash means a corrupted or substituted download, never an update.
if ($recordedVersion -eq $Version) {
    foreach ($pair in @(@('kUnicodeDataSha256', $dataSha), @('kSpecialCasingSha256', $specialSha))) {
        $recorded = Get-RecordedValue $pair[0]
        if ($recorded -and $recorded -ne $pair[1]) {
            throw "Unicode $Version download does not match the recorded $($pair[0]) ($recorded, fetched $($pair[1]))."
        }
    }
}

$header = Build-Header $dataRaw $dataSha $specialRaw $specialSha $Version

if ($Check) {
    if (-not (Test-Path $OutputPath)) { throw "$OutputPath does not exist" }
    $current = [System.IO.File]::ReadAllText($OutputPath) -replace "`r`n", "`n"
    if ($current -ne ($header -replace "`r`n", "`n")) {
        throw "$OutputPath does not match the generator's output. Run scripts/update_unicode_case.ps1 and commit the result."
    }
    Write-Host "OK: $OutputPath matches its generated form (Unicode $Version)."
    exit 0
}

Write-TextFile $OutputPath $header
Write-Host "Wrote $OutputPath (Unicode $Version)."
