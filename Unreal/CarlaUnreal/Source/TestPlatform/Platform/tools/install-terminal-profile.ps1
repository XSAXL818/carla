#requires -Version 7.0
<#
.SYNOPSIS
    Install the CARLA test platform profiles into Windows Terminal.

.DESCRIPTION
    Copies the fragment shipped in this repository
    (tools\windows-terminal\carla-testplatform\carla-testplatform.json) into the
    per-user Windows Terminal Fragments directory, so Windows Terminal merges the
    two profiles into its profile list.

    Windows Terminal reads Fragments only at startup: the new profiles appear
    after it is restarted (close every Windows Terminal window, or use
    "设置 → 关于 → 重启"). This script cannot make a running Terminal reload them.

    The copy is idempotent: the destination is rewritten from the source every
    time, and the script reports whether the content actually changed.

    The repository paths inside the fragment are rewritten to wherever this
    repository actually lives, so a moved checkout installs correctly instead of
    leaving a profile that points at a stale directory.

.PARAMETER FragmentsRoot
    Override the Fragments directory (default: %LOCALAPPDATA%\Microsoft\Windows Terminal\Fragments).
    Used for verification against a temporary directory.

.PARAMETER Uninstall
    Remove the installed fragment instead of installing it.

.EXAMPLE
    pwsh -NoProfile -File install-terminal-profile.ps1
    pwsh -NoProfile -File install-terminal-profile.ps1 -Uninstall
#>
[CmdletBinding()]
param(
    [string]$FragmentsRoot = '',
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

function Write-Step([string]$Text) { Write-Host "== $Text" -ForegroundColor Cyan }
function Write-Ok([string]$Text) { Write-Host "   $Text" -ForegroundColor Green }
function Write-Info([string]$Text) { Write-Host "   $Text" -ForegroundColor DarkGray }
function Write-Note([string]$Text) { Write-Host "   $Text" -ForegroundColor Yellow }

$fragmentName = 'carla-testplatform'
$sourceFile = Join-Path $PSScriptRoot "windows-terminal\$fragmentName\$fragmentName.json"

# The repository root is what the fragment's paths have to point at: the
# directory holding PythonAPI/ and Unreal/ (same detection as run-platform.ps1).
function Find-RepoRoot {
    $dir = $PSScriptRoot
    for ($i = 0; $i -lt 8 -and -not [string]::IsNullOrEmpty($dir); $i++) {
        if ((Test-Path (Join-Path $dir 'PythonAPI')) -and (Test-Path (Join-Path $dir 'Unreal'))) {
            return $dir
        }
        $parent = Split-Path $dir -Parent
        if ($parent -eq $dir) { break }
        $dir = $parent
    }
    return $null
}

if ([string]::IsNullOrWhiteSpace($FragmentsRoot)) {
    $FragmentsRoot = Join-Path $env:LOCALAPPDATA 'Microsoft\Windows Terminal\Fragments'
}
$destinationDir = Join-Path $FragmentsRoot $fragmentName
$destinationFile = Join-Path $destinationDir "$fragmentName.json"

if ($Uninstall) {
    Write-Step "卸载 Windows Terminal 片段"
    if (Test-Path -LiteralPath $destinationFile) {
        Remove-Item -LiteralPath $destinationFile -Force
        Write-Ok "已删除 $destinationFile"
    } else {
        Write-Ok "本来就没安装（$destinationFile 不存在）"
    }
    if ((Test-Path -LiteralPath $destinationDir) -and
        @(Get-ChildItem -LiteralPath $destinationDir -Force).Count -eq 0) {
        Remove-Item -LiteralPath $destinationDir -Force
        Write-Info "已删除空目录 $destinationDir"
    }
    Write-Note 'Windows Terminal 需要重启才会去掉这两个 profile。'
    exit 0
}

if (-not (Test-Path -LiteralPath $sourceFile)) {
    throw "缺少片段源文件：$sourceFile"
}

$repoRoot = Find-RepoRoot
if ([string]::IsNullOrWhiteSpace($repoRoot)) {
    throw "找不到 CARLA 仓库根（从 $PSScriptRoot 向上没有同时含 PythonAPI 与 Unreal 的目录）"
}

Write-Step '安装 Windows Terminal 片段'
Write-Info "源：$sourceFile"
Write-Info "目标：$destinationFile"

$content = Get-Content -LiteralPath $sourceFile -Raw

# The fragment ships with __CARLA_ROOT__ instead of a machine path, so a clone on
# any drive installs profiles that point at the code that is actually here. The
# replacement value is JSON-escaped because it is substituted before parsing.
if ($content.Contains('__CARLA_ROOT__')) {
    $escapedRoot = $repoRoot.Replace('\', '\\').Replace('"', '\"')
    $content = $content.Replace('__CARLA_ROOT__', $escapedRoot)
    Write-Info "已把片段里的 __CARLA_ROOT__ 替换为 $repoRoot"
}

# Fail loudly rather than installing a profile whose target is not there.
try {
    $parsed = $content | ConvertFrom-Json -ErrorAction Stop
} catch {
    throw "片段 JSON 非法：$($_.Exception.Message)"
}
$profileList = @($parsed.profiles)
if ($profileList.Count -eq 0) {
    throw "片段里没有任何 profile：$sourceFile"
}
foreach ($profile in $profileList) {
    if ([string]::IsNullOrWhiteSpace($profile.name)) { throw "片段里有 profile 缺少 name：$sourceFile" }
    if ([string]::IsNullOrWhiteSpace($profile.guid)) { throw "profile「$($profile.name)」缺少 guid" }
    # commandline is "<exe> <args...>"; the -File argument is the script to check.
    $match = [regex]::Match($profile.commandline, '-File\s+"([^"]+)"')
    if ($match.Success) {
        $target = $match.Groups[1].Value
        if (-not (Test-Path -LiteralPath $target)) {
            throw "profile「$($profile.name)」指向的脚本不存在：$target"
        }
    } else {
        Write-Note "profile「$($profile.name)」的 commandline 里没有 -File 参数，跳过存在性检查"
    }
}

New-Item -ItemType Directory -Force -Path $destinationDir | Out-Null
$previous = if (Test-Path -LiteralPath $destinationFile) { Get-Content -LiteralPath $destinationFile -Raw } else { $null }
if ($previous -eq $content) {
    Write-Ok '内容没有变化，已经是最新（重复执行安全）'
} else {
    Set-Content -LiteralPath $destinationFile -Value $content -Encoding utf8 -NoNewline
    Write-Ok "已写入 $destinationFile"
}

Write-Host ''
foreach ($profile in $profileList) {
    Write-Host "   $($profile.name)   $($profile.guid)" -ForegroundColor White
}
Write-Host ''
Write-Note 'Windows Terminal 只在启动时读取片段：请完全关闭所有 Windows Terminal 窗口后重开，'
Write-Note '新 profile 才会出现在“新建标签页”的下拉菜单里。'
