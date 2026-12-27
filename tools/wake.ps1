<#
.SYNOPSIS
  Start a fresh session for one agent with the standard wake-up prompt
  ("/clear, then paste the wake-up line", done by a script).
  Copy to tools/wake.ps1 and fill in the CONFIG block below.

.DESCRIPTION
  -Run (how the steward wakes agents): headless, nobody presses anything.
  Codex agents run `codex exec`, Claude agents run `claude -p` in permission
  mode "auto", until the agent's turn ends. The log and the last message go
  to runs/wakes/<time>-<name>/. The agent cannot ask anything mid-turn; it
  asks in the meeting room. Start it as a tracked background task, and
  space wakes about a minute apart, so agents do not start, post and
  commit at the same moment.

  Usage limit: when a Codex log says "hit your usage limit", -Run wakes the
  same agent on Claude by itself (same name, task file and streams; never
  hand the work to a different agent). -Claude forces that by hand.

  Without -Run: a Codex agent gets a new thread in the desktop app with the
  prompt filled in (press Enter there; the app's link cannot send it), or
  the CLI with -Cli / -NewTab. A Claude agent gets an interactive session in
  a new terminal tab.

  Before a Codex wake, the agent's earlier Codex sessions in this project are
  archived (-NoArchive skips it, -DryRun lists them), so old threads do not
  pile up. `codex unarchive <id>` brings one back. Claude sessions need no
  archiving; old ones stay in /resume.

  The model is always named for Claude agents, never left to the user's
  global default: a changed default once moved every agent to an expensive
  model without anyone noticing.

.EXAMPLE
  .\tools\wake.ps1 Ada -Run          # headless, how the steward wakes
.EXAMPLE
  .\tools\wake.ps1 Ada -DryRun       # print what it would do
#>
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string] $Name,

    [switch] $Run,
    [switch] $NoArchive,
    [switch] $Cli,
    [switch] $NewTab,
    [switch] $DryRun,
    [switch] $Claude
)

$ErrorActionPreference = 'Stop'

# --- CONFIG (per project) -----------------------------------------------------
# Agents that run on Claude; everyone else on the roster runs on Codex.
$ClaudeAgents = @('Hopper', 'Euclid', 'Albers', 'Gutenberg', 'Hermes', 'Brunel')
# Model per Claude agent; the rest get $DefaultClaudeModel.
$DefaultClaudeModel = 'opus'
$ClaudeModels = @{ }            # e.g. @{ Sage = 'fable' }
# Agents that are never woken by script (e.g. a co-designer who works only
# in live sessions with the user).
$NotWakeable = @()
# ------------------------------------------------------------------------------

$root = Split-Path -Parent $PSScriptRoot
$roster = Get-Content (Join-Path $root 'memory\meeting-room\roster.txt') | Where-Object { $_ -and $_ -notmatch '^#' }
if ($Name -notin $roster) { throw "$Name is not in roster.txt" }
if ($Name -in $NotWakeable) { throw "$Name is not woken by script (see NotWakeable in wake.ps1)" }

# The standard wake-up prompt from AGENTS.md. Never put instructions here:
# the work is in the meeting room.
$prompt = "You are $Name. Read AGENTS.md and follow its session-start steps."
$dir = Join-Path $root ("runs\wakes\" + (Get-Date -Format 'yyyyMMdd-HHmm') + "-$($Name.ToLower())")
if ($NewTab) { $Cli = $true }

# --- Claude agents (or a Codex agent on Claude) -------------------------------
if ($Claude -or $Name -in $ClaudeAgents) {
    $model = if ($ClaudeModels.ContainsKey($Name)) { $ClaudeModels[$Name] } else { $DefaultClaudeModel }
    if ($Run) {
        if ($DryRun) { Write-Output "claude -p `"$prompt`" -n $Name --model $model --permission-mode auto --output-format json > `"$dir\result.json`""; return }
        New-Item -ItemType Directory -Force $dir | Out-Null
        Push-Location $root
        try {
            # Empty stdin: with -p, claude would otherwise wait to read it.
            $null | claude -p $prompt -n $Name --model $model --permission-mode auto --output-format json 2> "$dir\log.txt" |
                Set-Content -Encoding utf8 "$dir\result.json"
            $code = $LASTEXITCODE
        } finally { Pop-Location }
        # result.json holds the final message and the session id
        # (`claude --resume <id>` opens the transcript afterwards).
        $result = Get-Content -Raw "$dir\result.json" | ConvertFrom-Json -ErrorAction SilentlyContinue
        if ($result.result) { Set-Content -Encoding utf8 "$dir\last-message.txt" $result.result }
        Write-Output "$Name finished (exit $code). Session $($result.session_id). Log: $dir"
        if ($result.result) { Write-Output $result.result }
        exit $code
    }
    if ($DryRun) { Write-Output "wt -w 0 new-tab --title $Name -d `"$root`" claude -n $Name --model $model `"$prompt`""; return }
    wt -w 0 new-tab --title $Name -d $root claude -n $Name --model $model $prompt
    return
}

# --- Archive the agent's earlier Codex sessions (the "/clear" half) ----------
# A session is this agent's if it ran in this project and either its thread
# name starts with the agent's name or its first messages contain the wake
# prompt. Sessions written in the last 15 minutes are left alone: they may
# still be running.
function Get-OldSessions {
    $codexHome = Join-Path $env:USERPROFILE '.codex'
    $names = @{}
    $index = Join-Path $codexHome 'session_index.jsonl'
    if (Test-Path $index) {
        foreach ($line in Get-Content $index) {
            $entry = $line | ConvertFrom-Json
            if ($entry.thread_name) { $names[$entry.id] = $entry.thread_name }   # last rename wins
        }
    }
    $sessions = Join-Path $codexHome 'sessions'
    if (-not (Test-Path $sessions)) { return }
    $cutoff = (Get-Date).AddMinutes(-15)
    foreach ($file in Get-ChildItem $sessions -Recurse -File -Filter *.jsonl) {
        if ($file.LastWriteTime -gt $cutoff) { continue }
        $head = Get-Content $file.FullName -TotalCount 40 -ErrorAction SilentlyContinue
        if (-not $head) { continue }
        $meta = ($head[0] | ConvertFrom-Json).payload
        # Sub-agent sessions (e.g. the approvals reviewer) have an object source.
        if ($meta.cwd -ne $root -or -not ($meta.source -is [string])) { continue }
        $named = $names[$meta.id] -match "^$Name\b"
        $woken = ($head -join "`n").Contains($prompt)
        if ($named -or $woken) {
            [pscustomobject]@{ Id = $meta.id; Name = $names[$meta.id] }
        }
    }
}

if (-not $NoArchive) {
    foreach ($old in Get-OldSessions) {
        $label = if ($old.Name) { "`"$($old.Name)`"" } else { '(unnamed)' }
        if ($DryRun) { Write-Output "would archive $($old.Id) $label"; continue }
        codex archive $old.Id 2>&1 | Out-Null
        if ($LASTEXITCODE -eq 0) { Write-Output "archived $($old.Id) $label" }
        else { Write-Output "could not archive $($old.Id) ${label}: archive it in the Codex app" }
    }
}

# --- Codex agents ---------------------------------------------------------------
if ($Run) {
    if ($DryRun) { Write-Output "codex exec -C `"$root`" -o `"$dir\last-message.txt`" `"$prompt`""; return }
    New-Item -ItemType Directory -Force $dir | Out-Null
    codex exec -C $root -o "$dir\last-message.txt" $prompt *> "$dir\log.txt"
    $code = $LASTEXITCODE
    # Out of Codex quota (it can also stop mid-session): the same agent goes
    # on, on Claude. The Codex log is kept as codex-log.txt.
    if (Select-String -Path "$dir\log.txt" -Pattern 'hit your usage limit' -Quiet) {
        Move-Item -Force "$dir\log.txt" "$dir\codex-log.txt"
        Write-Output "$Name hit the Codex usage limit; waking $Name on Claude instead."
        & $PSCommandPath $Name -Claude -Run
        exit $LASTEXITCODE
    }
    Write-Output "$Name finished (exit $code). Log: $dir\log.txt"
    if (Test-Path "$dir\last-message.txt") { Get-Content "$dir\last-message.txt" }
    exit $code
}

if (-not $Cli) {
    $url = 'codex://threads/new?path=' + [uri]::EscapeDataString($root) +
           '&prompt=' + [uri]::EscapeDataString($prompt)
    if ($DryRun) { Write-Output $url; return }
    Start-Process $url
    Write-Output "Opened a new $Name thread in the Codex app. Press Enter there to send."
    return
}

if ($DryRun) {
    if ($NewTab) { Write-Output "wt -w 0 new-tab --title $Name -d `"$root`" codex -C `"$root`" `"$prompt`"" }
    else { Write-Output "codex -C `"$root`" `"$prompt`"" }
    return
}
if ($NewTab) {
    wt -w 0 new-tab --title $Name -d $root codex -C $root $prompt
} else {
    $host.UI.RawUI.WindowTitle = $Name
    codex -C $root $prompt
}
