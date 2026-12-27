<#
.SYNOPSIS
    Regenerates src/html/HtmlEntityData.h from the WHATWG named character
    reference table.

.DESCRIPTION
    HTML defines 2231 named character references. This engine shipped 32
    hand-picked ones, so every accented Latin name -- &eacute; &aacute; &uuml;
    &ntilde; &scaron; &zcaron; -- rendered as its own literal source text. That
    is invisible on English pages and disfiguring on French, Czech, German and
    Spanish ones.

    The table is BUNDLED at build time, never fetched at runtime, for the same
    reason as the public suffix list: a browser that must reach the network
    before it can decode text has a bootstrap problem on its first offline
    start.

    Two properties of the upstream table are worth knowing:

      * 106 of the 2231 names have NO trailing semicolon (`&amp`, `&nbsp`,
        `&copy`). They are legacy, they are frozen, and real pages still use
        them. They are why matching is longest-first rather than "read up to the
        next semicolon".

      * 93 names decode to TWO code points, not one (`&NotEqualTilde;` is
        U+2242 U+0338). Entries therefore store a UTF-8 STRING, not a scalar.

    WHATWG states the table is closed -- no new references will ever be added --
    so it is pinned by CONTENT HASH rather than by an upstream commit. There is
    no git path to pin: entities.json is published as a spec artifact, not as a
    source file in a repository.

    Deliberately NO generation timestamp is written: -Check must produce a
    byte-identical file from the same source, every time.

.PARAMETER Latest
    Fetch upstream and regenerate against whatever it now contains, recording
    the new content hash. Without this, regeneration verifies the download
    against the hash already recorded in the generated header and fails if it
    has changed -- so a silent upstream edit is an error, not an update.

.PARAMETER Check
    Regenerate and fail if the committed header differs. Catches hand-edits to a
    generated file, which the next regeneration would otherwise silently revert.

.EXAMPLE
    scripts/update_html_entities.ps1
    scripts/update_html_entities.ps1 -Latest
    scripts/update_html_entities.ps1 -Check
#>
[CmdletBinding()]
param(
    [switch]$Latest,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'lib/WebRetry.ps1')
$WebRetry = Get-WebRetryArgs
$OutputPath = Join-Path $RepoRoot 'src/html/HtmlEntityData.h'
$UpstreamUrl = 'https://html.spec.whatwg.org/entities.json'

function Get-RecordedSha256 {
    if (-not (Test-Path $OutputPath)) { return $null }
    $match = Select-String -Path $OutputPath -Pattern 'kUpstreamSha256\s*=\s*"([0-9a-f]{64})"' | Select-Object -First 1
    if (-not $match) { return $null }
    return $match.Matches[0].Groups[1].Value
}

function Get-UpstreamBytes {
    $response = Invoke-WebRequest -Uri $UpstreamUrl -Headers @{ 'User-Agent' = 'hummingbird-entities-updater' } @WebRetry
    if ($response.Content -is [byte[]]) { return $response.Content }
    return [System.Text.Encoding]::UTF8.GetBytes($response.Content)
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

# Emits a C++ string literal with EVERY byte escaped. Entity replacements are
# arbitrary Unicode, and embedding them as UTF-8 text would make the generated
# header depend on the compiler's execution charset -- MSVC without /utf-8
# re-encodes narrow literals into the local codepage, which silently corrupts
# exactly the accented characters this table exists to deliver. Escaping every
# byte also means no literal hex digit can extend a preceding \x escape.
function Format-CppBytes([string]$text) {
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($text)
    $escaped = ($bytes | ForEach-Object { '\x{0:x2}' -f $_ }) -join ''
    return "`"$escaped`""
}

function Build-Header([byte[]]$raw, [string]$sha256) {
    # -AsHashtable, not the default PSCustomObject: entity names are
    # case-SENSITIVE and property names are not, so `&DownArrow;` and
    # `&Downarrow;` -- two genuinely different characters -- collide and the
    # conversion fails outright. A case-sensitive dictionary is the only correct
    # container for this data, and the same reason drives the ordinal sort below.
    $json = [System.Text.Encoding]::UTF8.GetString($raw) | ConvertFrom-Json -AsHashtable
    $entries = [System.Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)

    $names = New-Object System.Collections.Generic.List[string]
    foreach ($key in $json.Keys) {
        # Upstream keys carry the leading '&'; the table is keyed without it,
        # because the decoder has already consumed the ampersand when it looks.
        if (-not $key.StartsWith('&')) { throw "Unexpected upstream key without '&': $key" }
        $name = $key.Substring(1)
        if ($name -cnotmatch '^[A-Za-z][A-Za-z0-9]*;?$') { throw "Unexpected entity name shape: $key" }
        if ($entries.ContainsKey($name)) { throw "Duplicate entity name after normalization: $name" }
        $entries[$name] = $json[$key]['characters']
        $names.Add($name)
    }
    $replacements = $entries

    if ($names.Count -lt 2000) { throw "Only $($names.Count) entities parsed; the upstream format probably changed" }
    $withoutSemicolon = ($names | Where-Object { -not $_.EndsWith(';') }).Count
    $maxNameLength = ($names | Measure-Object -Property Length -Maximum).Maximum

    # Ordinal sort: the C++ side binary-searches these and entity names are
    # case-SENSITIVE (`&Aacute;` and `&aacute;` are different characters), so
    # byte order is the only correct order here.
    $sorted = [string[]]$names
    [Array]::Sort($sorted, [StringComparer]::Ordinal)

    $sb = [System.Text.StringBuilder]::new()
    [void]$sb.Append(@"
// clang-format off
//
// Formatting is disabled for the whole file: it is generated, and a fully
// byte-escaped replacement is a single string literal that clang-format cannot
// usefully wrap. Keeping the directive in the generated output rather than
// excluding the path in CI means the rule travels with the file.
//
// GENERATED FILE -- DO NOT EDIT BY HAND.
//
// Regenerate with scripts/update_html_entities.ps1. CI checks that this file
// matches what the generator produces, so a hand edit here is reverted by the
// next refresh and will fail the build first.
//
// Source: $UpstreamUrl
// Licence: the table is part of the HTML Standard, published by WHATWG under
// CC BY 4.0 (see THIRD_PARTY_NOTICES.md).
//
// $($names.Count) names, of which $withoutSemicolon have NO trailing semicolon
// (`&amp`, `&nbsp`, `&copy`). Those are legacy and frozen, but real pages still
// use them, which is why the decoder matches longest-first instead of reading
// up to the next semicolon.
//
// Replacements are UTF-8 and 93 of them are TWO code points rather than one
// (`&NotEqualTilde;` is U+2242 U+0338), so an entry stores a string.
//
// Sorted in byte order for binary search. Entity names are case-SENSITIVE:
// `&Aacute;` and `&aacute;` are different characters.

#pragma once

#include <cstddef>
#include <string_view>

namespace Hummingbird::Html::EntityData {

// The SHA-256 of the upstream file these entries were generated from.
// Deliberately the only provenance recorded: a timestamp would make
// regeneration non-reproducible and break the CI check that this file matches
// its source. WHATWG has closed the table to new additions, so this hash is
// expected to be stable indefinitely -- if it changes, that is worth reading
// before accepting.
inline constexpr std::string_view kUpstreamSha256 = "$sha256";

struct NamedEntity {
    std::string_view name;  // without the leading '&', with ';' where upstream has one
    std::string_view utf8;
};

// The longest name in the table (`CounterClockwiseContourIntegral;`). The
// decoder needs it to bound how far ahead of an '&' it is worth looking.
inline constexpr std::size_t kMaxEntityNameLength = $maxNameLength;

inline constexpr NamedEntity kNamedEntities[] = {

"@)

    foreach ($name in $sorted) {
        [void]$sb.Append("    {`"$name`", $(Format-CppBytes $replacements[$name])},`n")
    }

    [void]$sb.Append(@"
};

inline constexpr std::size_t kNamedEntityCount = sizeof(kNamedEntities) / sizeof(kNamedEntities[0]);

}  // namespace Hummingbird::Html::EntityData
"@)
    return $sb.ToString()
}

$recorded = Get-RecordedSha256
Write-Host "Fetching $UpstreamUrl ..."
$raw = Get-UpstreamBytes
$sha256 = Get-Sha256 $raw

if (-not $Latest -and $recorded -and $sha256 -ne $recorded) {
    throw @"
Upstream entities.json has changed.
  recorded: $recorded
  fetched:  $sha256
WHATWG has closed this table to new additions, so a change is worth reading
before accepting. Re-run with -Latest to pin the new content.
"@
}

$header = Build-Header $raw $sha256

if ($Check) {
    if (-not (Test-Path $OutputPath)) { throw "$OutputPath does not exist" }
    $current = [System.IO.File]::ReadAllText($OutputPath) -replace "`r`n", "`n"
    if ($current -ne ($header -replace "`r`n", "`n")) {
        throw "$OutputPath does not match the generator's output. Run scripts/update_html_entities.ps1 and commit the result."
    }
    Write-Host "OK: $OutputPath matches its generated form (upstream sha256 $sha256)."
    exit 0
}

Write-TextFile $OutputPath $header
Write-Host "Wrote $OutputPath (upstream sha256 $sha256)."
