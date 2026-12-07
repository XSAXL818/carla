# Install the repository's git hooks.
#
# git does not version .git/hooks, so the hook itself lives in .githooks/ and
# this script points git at it. Run it once per clone; setup.ps1 does that for
# you, and this file exists for the case where you want to re-arm the hook
# without running the whole checker.
#
# Why the gate exists: an acceptance report is the only record that something
# other than the implementer looked at the change. Remembering to ask for one is
# a rule that lives in a prompt, and prompts get skipped when the implementer's
# own report looks convincing. This one answers to git instead.

[CmdletBinding()]
param(
    [switch]$Check
)

$ErrorActionPreference = 'Stop'

# Resolve the repository root rather than assuming the caller's cwd.
$root = & git rev-parse --show-toplevel 2>$null
if (-not $root) {
    Write-Error "not inside a git repository"
    exit 1
}
Push-Location $root
try {
    $hooksDir = Join-Path $root '.githooks'
    $hookFile = Join-Path $hooksDir 'pre-commit'

    if (-not (Test-Path $hookFile)) {
        Write-Error "missing $hookFile -- the hook is part of the repository, not of your clone"
        exit 1
    }

    $current = & git config --get core.hooksPath 2>$null
    $wanted = '.githooks'

    if ($Check) {
        if ($current -eq $wanted) {
            Write-Host "git hooks: armed (core.hooksPath = $current)"
            exit 0
        }
        Write-Host "git hooks: NOT armed (core.hooksPath = '$current', want '$wanted')"
        Write-Host "run: pwsh -File $($MyInvocation.MyCommand.Path)"
        exit 1
    }

    if ($current -eq $wanted) {
        Write-Host "git hooks: already armed (core.hooksPath = $current)"
        exit 0
    }

    & git config core.hooksPath $wanted
    if ($LASTEXITCODE -ne 0) {
        Write-Error "git config core.hooksPath failed"
        exit 1
    }

    Write-Host "git hooks: armed (core.hooksPath = $wanted)"
    Write-Host "  pre-commit refuses product-code commits without a PASS acceptance report (agent mode)."
    Write-Host "  commit-msg appends the Acceptance-Mode: human trailer in human mode."
    Write-Host "  Bypass for one commit with: git commit --no-verify"
    exit 0
}
finally {
    Pop-Location
}
