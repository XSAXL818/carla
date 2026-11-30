# Shared path resolution for the CARLA test platform scripts.
#
# Dot-source from a script that sits in Platform\tools:
#     . (Join-Path $PSScriptRoot 'lib\resolve-config.ps1')
# and from Platform\backend:
#     . (Join-Path $PSScriptRoot '..\tools\lib\resolve-config.ps1')
#
# Every resolver follows the same shape:
#
#   explicit command-line value  >  environment variable  >  platform.config.json
#   >  discovery (repository layout, registry, conda)  >  the caller's last resort
#
# A layer that supplies a value "wins": if that value does not exist on disk the
# resolver reports Exists=$false and names the layer. It never quietly moves on to
# a valid path from a lower layer -- a typo in the config must fail loudly instead
# of running against something the operator did not ask for.
#
# Nothing here contains a machine-specific literal path. Every location is either
# computed from $PSScriptRoot, read from configuration, or discovered.

function Get-PlatformRepoRoot {
    <#
    .SYNOPSIS
        First ancestor of $StartDir that holds both PythonAPI\ and Unreal\.
    #>
    param([Parameter(Mandatory)][string]$StartDir)

    $dir = $StartDir
    for ($i = 0; $i -lt 10 -and -not [string]::IsNullOrEmpty($dir); $i++) {
        if ((Test-Path -LiteralPath (Join-Path $dir 'PythonAPI')) -and
            (Test-Path -LiteralPath (Join-Path $dir 'Unreal'))) {
            return (Resolve-Path -LiteralPath $dir).Path
        }
        $parent = Split-Path -Path $dir -Parent
        if ([string]::IsNullOrEmpty($parent) -or $parent -eq $dir) { break }
        $dir = $parent
    }
    return $null
}

function Get-PlatformConfigInfo {
    <#
    .SYNOPSIS
        Locate platform.config.json: TESTPLATFORM_CONFIG wins, else <repo>\platform.config.json.
    .DESCRIPTION
        Returns Path (may be $null), Exists, Source and Explicit. An explicit
        TESTPLATFORM_CONFIG that points at a missing file is meant to be an error;
        the caller decides how to report it.
    #>
    param([string]$RepoRoot = '')

    $override = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CONFIG')
    if (-not [string]::IsNullOrWhiteSpace($override)) {
        $path = $override.Trim()
        return [pscustomobject]@{
            Path     = $path
            Exists   = (Test-Path -LiteralPath $path -PathType Leaf)
            Source   = 'from TESTPLATFORM_CONFIG'
            Explicit = $true
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($RepoRoot)) {
        $path = Join-Path $RepoRoot 'platform.config.json'
        return [pscustomobject]@{
            Path     = $path
            Exists   = (Test-Path -LiteralPath $path -PathType Leaf)
            Source   = 'repo root'
            Explicit = $false
        }
    }
    return [pscustomobject]@{ Path = $null; Exists = $false; Source = 'not found'; Explicit = $false }
}

function Read-PlatformConfig {
    <#
    .SYNOPSIS
        Read and parse platform.config.json, or return $null when it is absent.
    .DESCRIPTION
        Throws a one-line error for invalid JSON so the caller can turn it into a
        PASS/FAIL row or a clean exit. Never returns an empty object for a file
        that exists but does not parse.
    #>
    param($Info)

    if ($null -eq $Info -or [string]::IsNullOrWhiteSpace($Info.Path)) { return $null }
    if (-not $Info.Exists) {
        if ($Info.Explicit) {
            throw "platform config not found: $($Info.Path) ($($Info.Source))"
        }
        return $null
    }
    try {
        return (Get-Content -LiteralPath $Info.Path -Raw -Encoding UTF8 | ConvertFrom-Json -ErrorAction Stop)
    } catch {
        throw "platform config is not valid JSON: $($Info.Path) ($($_.Exception.Message))"
    }
}

function Get-PlatformConfigValue {
    <#
    .SYNOPSIS
        One non-empty string field of a parsed platform.config.json, else $null.
    #>
    param($Config, [Parameter(Mandatory)][string]$Key)

    if ($null -eq $Config) { return $null }
    $prop = $Config.PSObject.Properties[$Key]
    if ($null -eq $prop -or $null -eq $prop.Value) { return $null }
    $value = [string]$prop.Value
    if ([string]::IsNullOrWhiteSpace($value)) { return $null }
    return $value.Trim()
}

function Join-PlatformPath {
    <#
    .SYNOPSIS
        Join two path fragments without Join-Path's drive-existence check.
    .DESCRIPTION
        Join-Path throws "Cannot find drive" when the base names a drive that is
        not mounted. A configured bogus path must become Exists=$false, not an
        exception, so this concatenates instead.
    #>
    param([string]$Base, [string]$Child)
    if ([string]::IsNullOrWhiteSpace($Base)) { return $Child }
    if ([string]::IsNullOrWhiteSpace($Child)) { return $Base }
    return ($Base.TrimEnd('\', '/')) + '\' + ($Child.TrimStart('\', '/'))
}

function ConvertTo-EngineRootAndExe {
    <#
    .SYNOPSIS
        Accept either an engine root or an UnrealEditor.exe path.
    #>
    param([Parameter(Mandatory)][string]$Value)

    # Normalise separators so a registry value written with forward slashes
    # (G:/Epic/...) resolves to the same string as a config value with backslashes.
    $trimmed = $Value.Trim().TrimEnd('\', '/').Replace('/', '\')
    if ($trimmed -match '(?i)UnrealEditor\.exe$') {
        $win64 = Split-Path -Path $trimmed -Parent          # ...\Engine\Binaries\Win64
        $binaries = Split-Path -Path $win64 -Parent          # ...\Engine\Binaries
        $engine = Split-Path -Path $binaries -Parent         # ...\Engine
        $root = Split-Path -Path $engine -Parent             # <engine root>
        return [pscustomobject]@{ Root = $root; Executable = $trimmed }
    }
    return [pscustomobject]@{
        Root       = $trimmed
        Executable = (Join-PlatformPath $trimmed 'Engine\Binaries\Win64\UnrealEditor.exe')
    }
}

function Get-UprojectEngineAssociation {
    param([string]$Uproject)
    if ([string]::IsNullOrWhiteSpace($Uproject) -or
        -not (Test-Path -LiteralPath $Uproject -PathType Leaf)) { return $null }
    try {
        $json = Get-Content -LiteralPath $Uproject -Raw -Encoding UTF8 | ConvertFrom-Json -ErrorAction Stop
        if ($json.PSObject.Properties['EngineAssociation']) { return [string]$json.EngineAssociation }
    } catch { }
    return $null
}

function Get-EngineFromRegistry {
    <#
    .SYNOPSIS
        Resolve an engine root from the per-user Epic "Builds" registry.
    .DESCRIPTION
        The .uproject EngineAssociation is a GUID on source builds and a version
        string on launcher builds. The GUID names a value under
        HKCU\SOFTWARE\Epic Games\Unreal Engine\Builds whose data is the engine
        root -- the only reliable way to pick the CARLA fork over stock UE. When
        the association is absent or unknown, every registered build is considered
        and a path containing "Carla" is preferred.
    #>
    param([string]$Association)

    $key = 'HKCU:\SOFTWARE\Epic Games\Unreal Engine\Builds'
    if (-not (Test-Path -LiteralPath $key)) { return $null }
    try { $props = Get-ItemProperty -Path $key -ErrorAction Stop } catch { return $null }

    if (-not [string]::IsNullOrWhiteSpace($Association)) {
        if ($Association -match '^[A-Za-z]:[\\/]') {
            return $Association
        }
        $prop = $props.PSObject.Properties[$Association]
        if ($null -ne $prop -and -not [string]::IsNullOrWhiteSpace([string]$prop.Value)) {
            return [string]$prop.Value
        }
    }

    $candidates = @()
    foreach ($prop in @($props.PSObject.Properties)) {
        if ($prop.Name -like 'PS*') { continue }
        $value = [string]$prop.Value
        if ([string]::IsNullOrWhiteSpace($value)) { continue }
        $location = ConvertTo-EngineRootAndExe -Value $value
        if (Test-Path -LiteralPath $location.Executable -PathType Leaf) {
            $candidates += [pscustomobject]@{ Root = $location.Root; Name = $prop.Name }
        }
    }
    if ($candidates.Count -eq 0) { return $null }
    $carla = $candidates | Where-Object { $_.Root -match '(?i)carla' } | Select-Object -First 1
    if ($null -ne $carla) { return $carla.Root }
    return $candidates[0].Root
}

function Get-EngineFromInstalledDirs {
    <#
    .SYNOPSIS
        Common install locations, tried only after configuration and the registry.
    #>
    param([string]$Version = '5.8')

    $roots = @()
    if (-not [string]::IsNullOrWhiteSpace($env:ProgramFiles)) {
        $roots += (Join-Path $env:ProgramFiles "Epic Games\UE_$Version")
        $roots += (Join-Path $env:ProgramFiles "Epic Games\UE_${Version}_Carla")
    }
    if (-not [string]::IsNullOrWhiteSpace($env:SystemDrive)) {
        $roots += (Join-Path $env:SystemDrive "Epic Games\UE_$Version")
    }
    foreach ($root in $roots) {
        $location = ConvertTo-EngineRootAndExe -Value $root
        if (Test-Path -LiteralPath $location.Executable -PathType Leaf) { return $location.Root }
    }

    # Launcher installs also record InstalledDirectory under HKLM.
    foreach ($hive in @('HKLM:\SOFTWARE\EpicGames\Unreal Engine',
                        'HKLM:\SOFTWARE\WOW6432Node\EpicGames\Unreal Engine')) {
        $key = Join-Path $hive $Version
        if (-not (Test-Path -LiteralPath $key)) { continue }
        try {
            $installed = (Get-ItemProperty -Path $key -ErrorAction Stop).InstalledDirectory
        } catch { continue }
        if ([string]::IsNullOrWhiteSpace($installed)) { continue }
        $location = ConvertTo-EngineRootAndExe -Value $installed
        if (Test-Path -LiteralPath $location.Executable -PathType Leaf) { return $location.Root }
    }
    return $null
}

function Resolve-PlatformEngine {
    <#
    .SYNOPSIS
        Resolve UnrealEditor.exe through every layer, without a machine literal.
    .DESCRIPTION
        Three layers are authoritative: -EnginePath, TESTPLATFORM_UE_ENGINE, and
        platform.config.json's enginePath. A value from one of them that has no
        UnrealEditor.exe is final -- it never falls through to another engine.

        CARLA_UNREAL_ENGINE_PATH and UE_ROOT are CMake's engine-source variables.
        They are used only when they point at a runnable editor; otherwise they are
        recorded in Skipped and discovery continues. On a machine whose CMake
        variable names an unbuilt UE source checkout, registry discovery still
        finds the built fork.
    #>
    param(
        [string]$CliPath = '',
        [string]$RepoRoot = '',
        [string]$Uproject = '',
        $Config = $null,
        [switch]$PreferConfig
    )

    $skipped = [System.Collections.Generic.List[string]]::new()
    function New-EngineResult([bool]$Supplied, $Location, [string]$Source, [bool]$Exists, [bool]$Discovered) {
        return [pscustomobject]@{
            Supplied   = $Supplied
            Root       = $Location.Root
            Executable = $Location.Executable
            Source     = $Source
            Exists     = $Exists
            Discovered = $Discovered
            Skipped    = @($skipped)
        }
    }

    $configValue = Get-PlatformConfigValue $Config 'enginePath'
    $envOwn = [Environment]::GetEnvironmentVariable('TESTPLATFORM_UE_ENGINE')

    # Authoritative layers: platform override, then the file.
    $hard = [System.Collections.Generic.List[object]]::new()
    function Add-HardLayer([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $hard.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($CliPath)) { Add-HardLayer '-EnginePath' $CliPath }
    Add-HardLayer 'env TESTPLATFORM_UE_ENGINE' $envOwn
    Add-HardLayer 'platform.config.json (enginePath)' $configValue

    foreach ($layer in $hard) {
        $location = ConvertTo-EngineRootAndExe -Value $layer.Value
        $exists = Test-Path -LiteralPath $location.Executable -PathType Leaf
        return New-EngineResult $true $location $layer.Name $exists $false
    }

    # CMake hints: usable only when they actually contain the editor.
    foreach ($hint in @(
        @{ Name = 'env CARLA_UNREAL_ENGINE_PATH'; Value = [Environment]::GetEnvironmentVariable('CARLA_UNREAL_ENGINE_PATH') },
        @{ Name = 'env UE_ROOT'; Value = [Environment]::GetEnvironmentVariable('UE_ROOT') }
    )) {
        if ([string]::IsNullOrWhiteSpace($hint.Value)) { continue }
        $location = ConvertTo-EngineRootAndExe -Value $hint.Value
        if (Test-Path -LiteralPath $location.Executable -PathType Leaf) {
            return New-EngineResult $true $location $hint.Name $true $false
        }
        $skipped.Add(("{0} = {1} has no Engine\Binaries\Win64\UnrealEditor.exe" -f $hint.Name, $location.Root))
    }

    # Discovery: the .uproject association first, then any registered build, then
    # the common launcher locations.
    $association = Get-UprojectEngineAssociation -Uproject $Uproject
    if (-not [string]::IsNullOrWhiteSpace($association)) {
        $root = Get-EngineFromRegistry -Association $association
        if (-not [string]::IsNullOrWhiteSpace($root)) {
            $location = ConvertTo-EngineRootAndExe -Value $root
            if (Test-Path -LiteralPath $location.Executable -PathType Leaf) {
                return New-EngineResult $false $location "registry (EngineAssociation $association)" $true $true
            }
        }
    }
    $root = Get-EngineFromRegistry -Association ''
    if (-not [string]::IsNullOrWhiteSpace($root)) {
        $location = ConvertTo-EngineRootAndExe -Value $root
        if (Test-Path -LiteralPath $location.Executable -PathType Leaf) {
            return New-EngineResult $false $location 'registry (HKCU Unreal Engine Builds)' $true $true
        }
    }
    $root = Get-EngineFromInstalledDirs
    if (-not [string]::IsNullOrWhiteSpace($root)) {
        $location = ConvertTo-EngineRootAndExe -Value $root
        return New-EngineResult $false $location 'common install directory' $true $true
    }
    $empty = [pscustomobject]@{ Root = ''; Executable = '' }
    return New-EngineResult $false $empty 'not found' $false $false
}

function Get-CondaInfoBase {
    <#
    .SYNOPSIS
        `conda info --base`, when conda is on PATH; $null otherwise.
    #>
    $conda = Get-Command 'conda.exe' -ErrorAction SilentlyContinue
    if ($null -eq $conda) {
        $conda = Get-Command 'conda' -ErrorAction SilentlyContinue
    }
    if ($null -eq $conda) { return $null }
    try {
        $base = (& $conda.Source info --base 2>$null | Select-Object -First 1)
        if (-not [string]::IsNullOrWhiteSpace($base) -and (Test-Path -LiteralPath $base.Trim())) {
            return $base.Trim()
        }
    } catch { }
    return $null
}

function Get-CondaEnvironmentDirs {
    <#
    .SYNOPSIS
        Environment directories recorded by conda, with no hard-coded root.
    .DESCRIPTION
        Reads %USERPROFILE%\.conda\environments.txt (conda maintains it), and
        expands an environment root into its envs\* children. Runtime scripts use
        this only when no explicit interpreter/conda layer was supplied.
    #>
    $dirs = [System.Collections.Generic.List[string]]::new()
    $seen = @{}
    function Add-Dir([string]$Path) {
        if ([string]::IsNullOrWhiteSpace($Path)) { return }
        $full = $Path.Trim()
        if ($seen.ContainsKey($full.ToLowerInvariant())) { return }
        $seen[$full.ToLowerInvariant()] = $true
        $dirs.Add($full)
    }

    $envFile = $null
    if (-not [string]::IsNullOrWhiteSpace($env:USERPROFILE)) {
        $envFile = Join-Path $env:USERPROFILE '.conda\environments.txt'
    }
    if (-not [string]::IsNullOrWhiteSpace($envFile) -and (Test-Path -LiteralPath $envFile)) {
        foreach ($line in @(Get-Content -LiteralPath $envFile -ErrorAction SilentlyContinue)) {
            $line = "$line".Trim()
            if ($line -eq '' -or $line.StartsWith('#')) { continue }
            Add-Dir $line
            $envsDir = Join-Path $line 'envs'
            if (Test-Path -LiteralPath $envsDir -PathType Container) {
                foreach ($child in @(Get-ChildItem -LiteralPath $envsDir -Directory -ErrorAction SilentlyContinue)) {
                    Add-Dir $child.FullName
                }
            }
        }
    }

    $base = Get-CondaInfoBase
    if (-not [string]::IsNullOrWhiteSpace($base)) {
        Add-Dir $base
        $envsDir = Join-Path $base 'envs'
        if (Test-Path -LiteralPath $envsDir -PathType Container) {
            foreach ($child in @(Get-ChildItem -LiteralPath $envsDir -Directory -ErrorAction SilentlyContinue)) {
                Add-Dir $child.FullName
            }
        }
    }
    return @($dirs)
}

function Get-CarlaClientVersion {
    <#
    .SYNOPSIS
        Version of the `carla` distribution importable by $Python, or $null.
    .DESCRIPTION
        carla has no __version__; importlib.metadata reads the installed
        distribution. A 0.10 client against a 1.0 server connects and then dies
        silently, so callers must check the major version.
    #>
    param([Parameter(Mandatory)][string]$Python)

    if (-not (Test-Path -LiteralPath $Python -PathType Leaf)) { return $null }
    try {
        $out = & $Python -c "import importlib.metadata as m; print(m.version('carla'))" 2>$null
        if ($LASTEXITCODE -ne 0) { return $null }
        $text = (@($out) | Where-Object { $_ -match '^\s*\d+(\.\d+)*' } | Select-Object -First 1)
        if ([string]::IsNullOrWhiteSpace($text)) { return $null }
        return [version]$text.Trim()
    } catch {
        return $null
    }
}

function Get-PythonFromCondaPair {
    param([string]$Root, [string]$EnvName)

    if ([string]::IsNullOrWhiteSpace($Root)) { return $null }
    if (-not [string]::IsNullOrWhiteSpace($EnvName)) {
        return [pscustomobject]@{
            Python = (Join-PlatformPath (Join-PlatformPath (Join-PlatformPath $Root 'envs') $EnvName) 'python.exe')
            Root   = $Root
            Env    = $EnvName
        }
    }
    return [pscustomobject]@{
        Python = (Join-PlatformPath $Root 'python.exe')
        Root   = $Root
        Env    = ''
    }
}

function Resolve-PlatformPython {
    <#
    .SYNOPSIS
        Resolve an interpreter and (when it is a conda env) the root/env it came from.
    .DESCRIPTION
        Explicit interpreter layers first (CLI > env > config), then an explicit
        conda pair (config/env), then discovery: conda's own environment list and
        PATH. Discovery prefers an environment whose client reports carla 1.x,
        because a 0.10 client against a 1.0 server fails only at runtime.
    .PARAMETER PreferConfig
        setup.ps1 passes this so its config file is authoritative over a stale env.
    .PARAMETER ProbeInstalledCarla
        setup.ps1 passes this to allow scanning every conda environment. Runtime
        scripts skip it unless no explicit layer exists.
    #>
    param(
        [string]$CliPath = '',
        [string]$CliCondaRoot = '',
        [string]$CliCondaEnv = '',
        $Config = $null,
        [switch]$PreferConfig,
        [switch]$ProbeInstalledCarla
    )

    $configPython = Get-PlatformConfigValue $Config 'pythonExe'
    $configRoot = Get-PlatformConfigValue $Config 'condaRoot'
    $configEnv = Get-PlatformConfigValue $Config 'condaEnv'
    $envPython = [Environment]::GetEnvironmentVariable('TESTPLATFORM_PYTHON')
    $envRoot = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CONDA_ROOT')
    $envEnv = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CONDA_ENV')
    $activePrefix = [Environment]::GetEnvironmentVariable('CONDA_PREFIX')
    $activeName = [Environment]::GetEnvironmentVariable('CONDA_DEFAULT_ENV')

    # --- explicit interpreter -------------------------------------------------
    $pythonLayers = [System.Collections.Generic.List[object]]::new()
    function Add-PythonLayer([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $pythonLayers.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($CliPath)) { Add-PythonLayer '-Python/-PythonExe' $CliPath }
    if ($PreferConfig) {
        Add-PythonLayer 'platform.config.json (pythonExe)' $configPython
        Add-PythonLayer 'env TESTPLATFORM_PYTHON' $envPython
    } else {
        Add-PythonLayer 'env TESTPLATFORM_PYTHON' $envPython
        Add-PythonLayer 'platform.config.json (pythonExe)' $configPython
    }
    foreach ($layer in $pythonLayers) {
        return [pscustomobject]@{
            Supplied = $true; Value = $layer.Value; Source = $layer.Name
            Exists = (Test-Path -LiteralPath $layer.Value -PathType Leaf)
            Version = $null; CondaRoot = ''; CondaEnv = ''; Discovered = $false
        }
    }

    # --- explicit conda pair ---------------------------------------------------
    $rootLayers = [System.Collections.Generic.List[object]]::new()
    $envLayers = [System.Collections.Generic.List[object]]::new()
    function Add-RootLayer([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $rootLayers.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    function Add-EnvLayer([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $envLayers.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($CliCondaRoot)) { Add-RootLayer '-CondaRoot' $CliCondaRoot }
    if (-not [string]::IsNullOrWhiteSpace($CliCondaEnv)) { Add-EnvLayer '-CondaEnv' $CliCondaEnv }
    if ($PreferConfig) {
        Add-RootLayer 'platform.config.json (condaRoot)' $configRoot
        Add-RootLayer 'env TESTPLATFORM_CONDA_ROOT' $envRoot
        Add-EnvLayer 'platform.config.json (condaEnv)' $configEnv
        Add-EnvLayer 'env TESTPLATFORM_CONDA_ENV' $envEnv
    } else {
        Add-RootLayer 'env TESTPLATFORM_CONDA_ROOT' $envRoot
        Add-RootLayer 'platform.config.json (condaRoot)' $configRoot
        Add-EnvLayer 'env TESTPLATFORM_CONDA_ENV' $envEnv
        Add-EnvLayer 'platform.config.json (condaEnv)' $configEnv
    }
    if ($envLayers.Count -eq 0 -and -not [string]::IsNullOrWhiteSpace($activeName) -and
        $activeName -ne 'base') {
        Add-EnvLayer 'env CONDA_DEFAULT_ENV' $activeName
    }
    if ($rootLayers.Count -eq 0 -and -not [string]::IsNullOrWhiteSpace($activePrefix)) {
        Add-RootLayer 'env CONDA_PREFIX' $activePrefix
    }

    if ($rootLayers.Count -gt 0 -or $envLayers.Count -gt 0) {
        $root = if ($rootLayers.Count -gt 0) { $rootLayers[0].Value } else { '' }
        $rootSource = if ($rootLayers.Count -gt 0) { $rootLayers[0].Name } else { '' }
        $envName = if ($envLayers.Count -gt 0) { $envLayers[0].Value } else { '' }
        $envSource = if ($envLayers.Count -gt 0) { $envLayers[0].Name } else { '' }

        if ([string]::IsNullOrWhiteSpace($root)) {
            # An env name without a root: derive the root from conda discovery.
            $root = Get-CondaInfoBase
            $rootSource = 'discovered conda base'
        }
        if ([string]::IsNullOrWhiteSpace($root)) {
            return [pscustomobject]@{
                Supplied = $true; Value = ''; Source = "$rootSource / $envSource"
                Exists = $false; Version = $null; CondaRoot = ''; CondaEnv = $envName; Discovered = $false
            }
        }
        $pair = Get-PythonFromCondaPair -Root $root -EnvName $envName
        $source = @($rootSource, $envSource) | Where-Object { $_ -ne '' }
        return [pscustomobject]@{
            Supplied = $true; Value = $pair.Python; Source = ('conda ' + ($source -join ' + '))
            Exists = (Test-Path -LiteralPath $pair.Python -PathType Leaf)
            Version = $null; CondaRoot = $pair.Root; CondaEnv = $pair.Env; Discovered = $false
        }
    }

    # --- discovery -------------------------------------------------------------
    # Every candidate, plus the conda env it came from when it is one.
    $candidates = [System.Collections.Generic.List[object]]::new()
    $seen = @{}
    function Add-Candidate([string]$Python, [string]$Root, [string]$Env, [string]$Source) {
        if ([string]::IsNullOrWhiteSpace($Python)) { return }
        $key = $Python.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { return }
        $seen[$key] = $true
        $candidates.Add([pscustomobject]@{ Python = $Python; Root = $Root; Env = $Env; Source = $Source })
    }

    if ($ProbeInstalledCarla) {
        foreach ($dir in @(Get-CondaEnvironmentDirs)) {
            $python = Join-Path $dir 'python.exe'
            $envName = ''
            $root = $dir
            if ((Split-Path -Path $dir -Parent) -and
                ((Split-Path -Path (Split-Path -Path $dir -Parent) -Leaf) -eq 'envs')) {
                $envName = Split-Path -Path $dir -Leaf
                $root = Split-Path -Path (Split-Path -Path $dir -Parent) -Parent
            }
            Add-Candidate $python $root $envName 'conda environment list'
        }
    }
    $onPath = Get-Command 'python.exe' -ErrorAction SilentlyContinue
    if ($null -ne $onPath) { Add-Candidate $onPath.Source '' '' 'PATH' }

    $firstExisting = $null
    foreach ($candidate in $candidates) {
        if (-not (Test-Path -LiteralPath $candidate.Python -PathType Leaf)) { continue }
        if ($null -eq $firstExisting) { $firstExisting = $candidate }
        if ($ProbeInstalledCarla) {
            $version = Get-CarlaClientVersion -Python $candidate.Python
            if ($null -ne $version -and $version.Major -eq 1) {
                return [pscustomobject]@{
                    Supplied = $false; Value = $candidate.Python; Source = $candidate.Source
                    Exists = $true; Version = $version
                    CondaRoot = $candidate.Root; CondaEnv = $candidate.Env; Discovered = $true
                }
            }
        }
    }
    if ($null -ne $firstExisting) {
        return [pscustomobject]@{
            Supplied = $false; Value = $firstExisting.Python; Source = $firstExisting.Source
            Exists = $true; Version = (Get-CarlaClientVersion -Python $firstExisting.Python)
            CondaRoot = $firstExisting.Root; CondaEnv = $firstExisting.Env; Discovered = $true
        }
    }
    return [pscustomobject]@{
        Supplied = $false; Value = ''; Source = 'not found'; Exists = $false
        Version = $null; CondaRoot = ''; CondaEnv = ''; Discovered = $false
    }
}

function Resolve-PlatformContentDir {
    <#
    .SYNOPSIS
        The UE project's Content directory: config > env > discovery (uproject).
    #>
    param([string]$CliPath = '', $Config = $null, [string]$Uproject = '')

    $layers = [System.Collections.Generic.List[object]]::new()
    function Add-ContentLayer([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $layers.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    Add-ContentLayer '-ContentDir' $CliPath
    Add-ContentLayer 'env TESTPLATFORM_CONTENT_DIR' ([Environment]::GetEnvironmentVariable('TESTPLATFORM_CONTENT_DIR'))
    Add-ContentLayer 'platform.config.json (contentDir)' (Get-PlatformConfigValue $Config 'contentDir')
    foreach ($layer in $layers) {
        return [pscustomobject]@{
            Supplied = $true; Value = $layer.Value; Source = $layer.Name
            Exists = (Test-Path -LiteralPath $layer.Value -PathType Container); Discovered = $false
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($Uproject)) {
        $content = Join-Path (Split-Path -Path $Uproject -Parent) 'Content'
        return [pscustomobject]@{
            Supplied = $false; Value = $content; Source = 'project layout'
            Exists = (Test-Path -LiteralPath $content -PathType Container); Discovered = $true
        }
    }
    return [pscustomobject]@{ Supplied = $false; Value = ''; Source = 'not found'; Exists = $false; Discovered = $false }
}

function Resolve-PlatformCarlaRoot {
    <#
    .SYNOPSIS
        The CARLA checkout that holds PythonAPI/carla for the navigation agents.
    #>
    param([string]$CliPath = '', $Config = $null, [string]$RepoRoot = '')

    $layers = [System.Collections.Generic.List[object]]::new()
    function Add-RootLayer2([string]$Name, [string]$Value) {
        if (-not [string]::IsNullOrWhiteSpace($Value)) {
            $layers.Add([pscustomobject]@{ Name = $Name; Value = $Value.Trim() })
        }
    }
    Add-RootLayer2 '-CarlaRoot' $CliPath
    Add-RootLayer2 'env CARLA_ROOT' ([Environment]::GetEnvironmentVariable('CARLA_ROOT'))
    Add-RootLayer2 'platform.config.json (carlaRoot)' (Get-PlatformConfigValue $Config 'carlaRoot')
    foreach ($layer in $layers) {
        return [pscustomobject]@{
            Supplied = $true; Value = $layer.Value; Source = $layer.Name
            Exists = (Test-Path -LiteralPath $layer.Value -PathType Container); Discovered = $false
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($RepoRoot) -and
        (Test-Path -LiteralPath (Join-Path $RepoRoot 'PythonAPI\carla') -PathType Container)) {
        return [pscustomobject]@{
            Supplied = $false; Value = $RepoRoot; Source = 'repository layout'
            Exists = $true; Discovered = $true
        }
    }
    return [pscustomobject]@{ Supplied = $false; Value = ''; Source = 'not found'; Exists = $false; Discovered = $false }
}

function Find-PlatformUproject {
    <#
    .SYNOPSIS
        The project's .uproject under <repo>\Unreal, discovered rather than named.
    #>
    param([string]$RepoRoot = '')

    if ([string]::IsNullOrWhiteSpace($RepoRoot)) { return $null }
    $unreal = Join-Path $RepoRoot 'Unreal'
    if (-not (Test-Path -LiteralPath $unreal -PathType Container)) { return $null }
    # Shallow first: Unreal\*\*.uproject covers the normal layout without walking
    # the hundreds of thousands of files under Content.
    foreach ($child in @(Get-ChildItem -LiteralPath $unreal -Directory -ErrorAction SilentlyContinue)) {
        $hit = Get-ChildItem -LiteralPath $child.FullName -Filter '*.uproject' -File -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($null -ne $hit) { return $hit.FullName }
    }
    $known = Get-ChildItem -LiteralPath $unreal -Recurse -Depth 3 -Filter '*.uproject' -File -ErrorAction SilentlyContinue |
        Sort-Object -Property FullName | Select-Object -First 1
    if ($null -ne $known) { return $known.FullName }
    return $null
}

# --------------------------------------------------------------------------- #
# map names (shared by run-editor-lowquality.ps1 and run-platform.ps1)
#
# The -Map value and the +EntryMaps whitelist can be written three ways: a short
# name (L_TestPlatformEntry), an object path with the asset suffix
# (/Game/.../L_TestPlatformEntry.L_TestPlatformEntry), or a plain package path.
# These helpers normalise all of them once so the two launch scripts cannot
# classify the same map differently.
# --------------------------------------------------------------------------- #
function ConvertTo-MapPackageName {
    <#
    .SYNOPSIS
        Drop an object path's trailing ".AssetName"; keep a package path as-is.
    #>
    param([string]$Value)
    $text = "$Value".Trim()
    if ($text -eq '') { return '' }
    $dot = $text.LastIndexOf('.')
    if ($dot -gt $text.LastIndexOf('/')) { $text = $text.Substring(0, $dot) }
    return $text
}

function Get-MapShortName {
    <#
    .SYNOPSIS
        The leaf of a map name/package path (L_TestPlatformEntry for /Game/.../L_TestPlatformEntry).
    #>
    param([string]$Value)
    $package = ConvertTo-MapPackageName $Value
    if ($package -eq '') { return '' }
    $slash = $package.LastIndexOf('/')
    if ($slash -ge 0) { return $package.Substring($slash + 1) }
    return $package
}

function Get-EntryMaps {
    <#
    .SYNOPSIS
        The +EntryMaps whitelist from <ProjectRoot>\Config\DefaultGame.ini.
    .DESCRIPTION
        Falls back to the built-in entry level when the file or the key is
        absent so callers always have something to compare against.
    #>
    param([string]$ProjectRoot)

    $maps = @()
    if (-not [string]::IsNullOrWhiteSpace($ProjectRoot)) {
        $ini = Join-Path $ProjectRoot 'Config\DefaultGame.ini'
        if (Test-Path -LiteralPath $ini) {
            $maps = @(Select-String -Path $ini -Pattern '^\s*\+EntryMaps\s*=\s*(\S.*?)\s*$' |
                ForEach-Object { $_.Matches[0].Groups[1].Value })
        }
    }
    if ($maps.Count -eq 0) { $maps = @('/Game/TestPlatform/Maps/L_TestPlatformEntry') }
    return $maps
}

function Get-MapComparisonKey {
    <#
    .SYNOPSIS
        A map short name reduced to what entry-map comparison treats as equal.
    .DESCRIPTION
        The engine's panel gate (FTestPlatformModule::IsEntryMap) is decided from
        the world that actually loaded, not from the -Map string: a -Map UE cannot
        resolve is reverted to the Default URL, which is the entry level
        (GameDefaultMap), so the panel still comes up. The all-lowercase,
        separator-dropped spelling "ltestplatformentry" is the concrete case -- the
        launcher classified it "not an entry map" while the engine showed the
        panel. Folding case and separators here makes the two verdicts agree.
    #>
    param([string]$Value)
    $short = Get-MapShortName $Value
    if ($short -eq '') { return '' }
    return ($short -replace '[_\- ]', '').ToLowerInvariant()
}

function Resolve-EntryMapPackage {
    <#
    .SYNOPSIS
        The full package path a -Map value names, resolved against +EntryMaps.
    .DESCRIPTION
        A short name (L_TestPlatformEntry) is expanded to the matching whitelist
        entry (/Game/TestPlatform/Maps/L_TestPlatformEntry); a package path and
        an object path (with a trailing ".AssetName") are normalised to their
        package form. Anything that matches no entry is returned normalised but
        unchanged. This is the "normalise the short name to the full package
        path, then compare" step: callers compare the *result* with the
        whitelist instead of comparing a leaf name with a full path.
    #>
    param([string]$Name, [string[]]$EntryMaps)

    $package = ConvertTo-MapPackageName $Name
    if ($package -eq '') { return '' }
    $short = Get-MapShortName $package
    foreach ($entry in @($EntryMaps)) {
        $candidate = ConvertTo-MapPackageName $entry
        if ($candidate -eq '') { continue }
        if ([string]::Equals($candidate, $package, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $candidate
        }
        if ([string]::Equals((Get-MapShortName $candidate), $short, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $candidate
        }
        # Same short name once case and separators are folded: "ltestplatformentry"
        # == "L_TestPlatformEntry". This is the spelling the engine still lands on
        # (via Default URL fallback), so the classifier must agree.
        $candidateKey = Get-MapComparisonKey $candidate
        if ($candidateKey -ne '' -and $candidateKey -eq (Get-MapComparisonKey $package)) {
            return $candidate
        }
        # A -Map value may already carry extra folders before the whitelisted
        # package (/Game/TestPlatform/Maps/L_TestPlatformEntry vs a longer path
        # ending in it); accept that suffix form too.
        if ($package.Length -gt $candidate.Length -and
            $package.EndsWith($candidate, [System.StringComparison]::OrdinalIgnoreCase) -and
            $package[$package.Length - $candidate.Length - 1] -eq '/') {
            return $candidate
        }
    }
    return $package
}

function Test-EntryMapName {
    <#
    .SYNOPSIS
        True when a -Map value names one of the entry maps.
    .DESCRIPTION
        The name is first normalised to a full package path against the
        whitelist (Resolve-EntryMapPackage), so "-Map L_TestPlatformEntry"
        becomes "/Game/TestPlatform/Maps/L_TestPlatformEntry" and matches
        "+EntryMaps=/Game/TestPlatform/Maps/L_TestPlatformEntry".
    #>
    param([string]$Name, [string[]]$EntryMaps)

    if ([string]::IsNullOrWhiteSpace($Name)) { return $false }
    $resolved = Resolve-EntryMapPackage -Name $Name -EntryMaps $EntryMaps
    if ($resolved -eq '') { return $false }
    foreach ($entry in @($EntryMaps)) {
        $candidate = ConvertTo-MapPackageName $entry
        if ($candidate -eq '') { continue }
        if ([string]::Equals($candidate, $resolved, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $true
        }
        $candidateKey = Get-MapComparisonKey $candidate
        if ($candidateKey -ne '' -and $candidateKey -eq (Get-MapComparisonKey $resolved)) {
            return $true
        }
    }
    return $false
}
