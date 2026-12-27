# Shared by the update_*.ps1 scripts, which each fetch a pinned upstream file.
#
# One 503 from the server ("Backend.max_conn reached", 2026-12-24) turned the
# daily public-suffix refresh red although nothing was wrong on our side. An
# upstream fetch is the one step of those scripts that can fail for reasons
# that pass by themselves, so it is the one step that is tried again.
#
# PowerShell 7 can retry a failed request itself; Windows PowerShell 5.1 has
# no such parameters, so there the request is made once, as before.
function Get-WebRetryArgs {
    if ($PSVersionTable.PSVersion.Major -ge 7) {
        return @{ MaximumRetryCount = 4; RetryIntervalSec = 15 }
    }
    return @{}
}
