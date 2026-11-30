# Acceptance review — `-Map <short name>` must actually load the entry level

- **Verdict: PASS**
- Reviewer role: independent acceptance reviewer (read-only on product code; wrote only under `acceptance/`).
- Project: `C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal` (CARLA 1.0 / UE 5.8 fork, Windows, PowerShell 7).
- Tree under review: HEAD `ce4e7fe45`, uncommitted changes:
  ```
   M ../../CHANGELOG.md
   M Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1
   M Source/TestPlatform/Platform/tools/run-platform.ps1
  ```
  (`git status --short` re-checked after every launch: unchanged, plus the untracked `acceptance/` directory I created. No product file was modified by the review.)
- Review UTC time: 2026-11-30T13:32:53Z.

## 1. Requirements I derived from the task statement (no PM/implementer input used)

| # | Requirement |
|---|---|
| R1 | `-Map ltestplatformentry` on `run-editor-lowquality.ps1` must make the engine load `/Game/TestPlatform/Maps/L_TestPlatformEntry` **because of the argument**, not because `GameDefaultMap` happens to be that map. |
| R2 | The same must hold for `run-platform.ps1` (the daily entry point). |
| R3 | For four inputs — empty, short name, a name the engine provably cannot resolve (`town03`), and a full `/Game/...` package path — what the script **prints** must agree with what the engine **actually loads**, on both scripts. |
| R4 | For a name the engine cannot resolve, the script must say **before launching** that this run is not the map the operator named. |
| R5 | The prior failure signatures must be gone from the real launch of the short name: `SearchForPackageOnDisk … failed to resolve ltestplatformentry`, `Can't Find URL: ltestplatformentry … reverting to Default URL`, `Failed to enter …L_TestPlatformEntry`. |
| R6 | The entry level must still come up (`Bringing World …L_TestPlatformEntry… up for play`) and the panel must still be added (`test platform UI added`), i.e. no regression; the later `Town10HD_Opt` load is the designed backend-preview swap and is not judged. |

## 2. Method

Every case was executed for real, one UE editor at a time (no other `UnrealEditor`/`CarlaUnreal` process, ports 2000/8765 free before each start), from
`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools`, with the backend stopped via `run-platform.ps1 -Stop` between runs.
Raw stdout was tee'd per case; each engine log was copied into `acceptance/evidence/` and grepped with line numbers (`NN-<case>-markers.txt`). Nine engine runs (5 × `run-editor-lowquality.ps1`, 4 × `run-platform.ps1`), one deliberate control run, plus a `-ResolveOnly` / `-Check` matrix.

Judged on the engine log, never on script output alone.

## 3. R1 / R5 / R6 — short name on `run-editor-lowquality.ps1` (the exact case that failed before)

Command (evidence `01-editor-short-launch.log`, `01-editor-short-launch-markers.txt`, `launch-editor-short-stdout.txt`):

```powershell
pwsh -NoProfile -File .\run-editor-lowquality.ps1 -Map ltestplatformentry
```

Script stdout:

```
launching CARLA (editor/game path) 1280x720 screen=70 map=ltestplatformentry -> /Game/TestPlatform/Maps/L_TestPlatformEntry panel=expected
UI is up (pid 33456); session state: preview_loading map: Town10HD
```

Engine log (`Saved\Logs\CarlaUnreal.log`, copied verbatim, 2538 lines) — the argument reaches the engine:

```
516: LogInit: Command Line: -windowed -ResX=1280 -ResY=720 -nosound -nologtimes -TestPlatformBackend=http://127.0.0.1:8765 /Game/TestPlatform/Maps/L_TestPlatformEntry -ExecCmds=sg.ViewDistanceQuality 0,…,t.MaxFPS 30,stat fps,stat unit,r.ScreenPercentage 70 -game
1698: LogLoad: LoadMap: /Game/TestPlatform/Maps/L_TestPlatformEntry?Name=Player
1709: LogWorld: Bringing World /Game/TestPlatform/Maps/L_TestPlatformEntry.L_TestPlatformEntry up for play (max tick rate 0) at 2026.11.30-20.58.07
1890: LogTestPlatform: map /Game/TestPlatform/Maps/L_TestPlatformEntry: config panel enabled (entry map)
1891: LogTestPlatform: test platform UI added to the game viewport
```

Whole-log counts for this run: `Can't Find URL` = **0**, `failed to resolve` = **0**, `Failed to enter` = **0**, `test platform UI added` = **1**.

Line 516 is the decisive one: the command line handed to the engine carries the **full package path**, not the bare token `ltestplatformentry`, and line 1698/1709 show that exact package being loaded and brought up for play. The default map is therefore not the mechanism — the argument is. R1, R5 and R6 are satisfied.

The only other world load in the same log is the documented preview swap:

```
1947: LogLoad: LoadMap: ../../../CarlaUnreal/Content/Carla/Maps/Town10HD_Opt.umap
2533: LogWorld: Bringing World /Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt up for play (max tick rate 0) at 2026.11.30-20.59.04
```

…which is the pre-existing backend-session preview behaviour named in the task statement, not the launcher.

## 4. R2 — short name on `run-platform.ps1`

Command (evidence `05-runplatform-short-*`):

```powershell
pwsh -NoProfile -File .\run-platform.ps1 -Client editor -Map ltestplatformentry
```

stdout:

```
日志：C:\…\CarlaUnreal\Saved\Logs\platform-launch-20261130-210209.log
map=ltestplatformentry -> /Game/TestPlatform/Maps/L_TestPlatformEntry panel=expected (entry map)
已启动 pid 33064
客户端就绪（日志里出现：LogWorld: Bringing World .* up for play）
```

that `-ABSLOG` log:

```
516: LogInit: Command Line: … -TestPlatformBackend=http://127.0.0.1:8765 -ABSLOG=C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\Logs\platform-launch-20261130-210209.log /Game/TestPlatform/Maps/L_TestPlatformEntry -ExecCmds=sg.ViewDistanceQuality 0,…,r.ScreenPercentage 70 -game
1704: LogWorld: Bringing World /Game/TestPlatform/Maps/L_TestPlatformEntry.L_TestPlatformEntry up for play (max tick rate 0) at 2026.11.30-21.02.21
1885: LogTestPlatform: map /Game/TestPlatform/Maps/L_TestPlatformEntry: config panel enabled (entry map)
1886: LogTestPlatform: test platform UI added to the game viewport
```

Counts: `Can't Find URL` = 0, `failed to resolve …ltestplatformentry` = 0, `test platform UI added` = 1. The preview swap is again present and labelled by the product itself:

```
2529: LogWorld: Bringing World /Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt up for play … at 2026.11.30-21.03.20
2636: LogTestPlatform: map /Game/Carla/Maps/Town10HD_Opt: config panel enabled (backend preview load in a run that started on an entry map)
```

R2 satisfied.

## 5. R4 — unresolvable short name: does the script warn *before* launching, and does it predict what the engine does?

`town03` is genuinely unresolvable in this project: `Content\Carla\Maps` holds `Town03_Opt`/…, `Content\TestPlatform\Maps` holds `L_TestPlatformEntry`, and `+EntryMaps` lists only `/Game/TestPlatform/Maps/L_TestPlatformEntry` (`Config\DefaultGame.ini:15`).

### 5a. `run-editor-lowquality.ps1 -Map town03` (evidence `03-editor-town03-*`)

stdout, in this order — the warnings are printed **before** the launch line:

```
WARNING: -Map 'town03' is not a package path (/Game/...) and matches no +EntryMaps entry.
WARNING: the engine cannot resolve that name - it logs "Can't Find URL" and reverts to the project default map (/Game/TestPlatform/Maps/L_TestPlatformEntry), so this run will NOT be on 'town03'.
WARNING: usable names: '/Game/TestPlatform/Maps/L_TestPlatformEntry' (or any full /Game/... package path).
launching CARLA (editor/game path) 1280x720 screen=70 map=town03 (unresolvable -> engine reverts to /Game/TestPlatform/Maps/L_TestPlatformEntry) panel=expected (via fallback to the default map)
UI is up (pid 6080)
```

The engine then did exactly what was promised:

```
516: LogInit: Command Line: -windowed -ResX=1280 -ResY=720 -nosound -nologtimes -TestPlatformBackend=http://127.0.0.1:8765 town03 -ExecCmds=sg.ViewDistanceQuality 0,…,r.ScreenPercentage 70 -game
1692: LogPackageName: SearchForPackageOnDisk took   3.153s, but failed to resolve town03.
1693: LogLongPackageNames: Warning: Can't Find URL: town03: . Invalidating and reverting to Default URL.
1694: LogLoad: Error: Failed to enter /Game/TestPlatform/Maps/L_TestPlatformEntry: . Please check the log for errors.
1708: LogWorld: Bringing World /Game/TestPlatform/Maps/L_TestPlatformEntry.L_TestPlatformEntry up for play (max tick rate 0) at 2026.11.30-21.00.39
1890: LogTestPlatform: map /Game/TestPlatform/Maps/L_TestPlatformEntry: config panel enabled (entry map)
1891: LogTestPlatform: test platform UI added to the game viewport
```

The stdout says the run will be on the fallback map; the log shows the fallback map loading. Printed == actual.

### 5b. `run-platform.ps1 -Client editor -Map town03` (evidence `06-runplatform-town03-*`)

Same three `WARNING:` lines, then:

```
map=town03 (unresolvable -> engine reverts to /Game/TestPlatform/Maps/L_TestPlatformEntry) panel=expected (via fallback to the default map)
```

Engine log:

```
516: LogInit: Command Line: -windowed … -TestPlatformBackend=http://127.0.0.1:8765 -ABSLOG=…\Saved\Logs\platform-launch-20261130-210541.log town03 -ExecCmds=sg.ViewDistanceQuality 0,… -game
1692: LogPackageName: SearchForPackageOnDisk took   3.262s, but failed to resolve town03.
1693: LogLongPackageNames: Warning: Can't Find URL: town03: . Invalidating and reverting to Default URL.
1694: LogLoad: Error: Failed to enter /Game/TestPlatform/Maps/L_TestPlatformEntry: . Please check the log for errors.
1708: LogWorld: Bringing World /Game/TestPlatform/Maps/L_TestPlatformEntry.L_TestPlatformEntry up for play … at 2026.11.30-21.06.00
1890/1891: config panel enabled (entry map) / test platform UI added to the game viewport
```

R4 satisfied on both scripts. Note the honest part: the script does **not** pretend it will load `town03`; it keeps the operator's token on the command line (so the engine's own failure stays visible in the log) and states the outcome up front.

## 6. R3 — printed vs actually loaded, all four inputs, both scripts

### 6a. Real launches (engine log is the arbiter)

| Script | `-Map` | script printed | engine actually did (log line) |
|---|---|---|---|
| `run-editor-lowquality.ps1` | *(empty)* `07-editor-default-*` | `map=project default (entry level) panel=expected` | `516` no map arg → `1783: Bringing World …L_TestPlatformEntry… at 21.09.54`; `1933/1934` panel+UI ✅ |
| | `ltestplatformentry` `01-*` | `map=ltestplatformentry -> /Game/TestPlatform/Maps/L_TestPlatformEntry panel=expected` | `516` full package → `1709: Bringing World …L_TestPlatformEntry… 20.58.07` ✅ |
| | `town03` `03-*` | `map=town03 (unresolvable -> …) panel=expected (via fallback to the default map)` | `1692-1694` resolve failure → `1708: Bringing World …L_TestPlatformEntry… 21.00.39` ✅ |
| | `/Game/TestPlatform/Maps/L_TestPlatformEntry` `08-*` | `map=/Game/TestPlatform/Maps/L_TestPlatformEntry panel=expected` | `516` same path → `1704: Bringing World …L_TestPlatformEntry… 21.10.55` ✅ |
| `run-platform.ps1` | *(empty)* `09-*` | `map=project default (/Game/TestPlatform/Maps/L_TestPlatformEntry) panel=expected (entry map)` | `516` no map arg → `1783: Bringing World … 21.12.14`; `1935: test platform UI added` ✅ |
| | `ltestplatformentry` `05-*` | `map=ltestplatformentry -> /Game/…/L_TestPlatformEntry panel=expected (entry map)` | `516` full package → `1704: Bringing World … 21.02.21` ✅ |
| | `town03` `06-*` | `map=town03 (unresolvable -> engine reverts to …) panel=expected (via fallback to the default map)` | `1692-1694` → `1708: Bringing World … 21.06.00` ✅ |
| | `/Game/TestPlatform/Maps/L_TestPlatformEntry` `10-*` | `map=/Game/TestPlatform/Maps/L_TestPlatformEntry panel=expected (entry map)` | `516` same path → `1704: Bringing World … 21.16.25` ✅ |

No cell disagrees.

### 6b. Dry preflight matrix — `run-editor-lowquality.ps1 -ResolveOnly` and `run-platform.ps1 -Check` (evidence `11-dry-matrix.txt`, captured 2026-11-30T13:20:33Z with `UE procs: 0`, all cases EXIT 0)

```
[editor]  -Map (none)                                   MAPRESOLVE map='project default (entry level)' package='' panel=expected ready='test platform UI added' engineArg='none'
[editor]  -Map ltestplatformentry                        MAPRESOLVE map='ltestplatformentry' package='/Game/TestPlatform/Maps/L_TestPlatformEntry' panel=expected ready='test platform UI added' engineArg='/Game/TestPlatform/Maps/L_TestPlatformEntry'
[editor]  -Map town03                                    <3 WARNING lines> MAPRESOLVE map='town03' package='town03' panel=expected (via fallback to the default map) ready='test platform UI added' engineArg='town03'
[editor]  -Map /Game/TestPlatform/Maps/L_TestPlatformEntry MAPRESOLVE map='/Game/TestPlatform/Maps/L_TestPlatformEntry' package='/Game/TestPlatform/Maps/L_TestPlatformEntry' panel=expected ready='test platform UI added' engineArg='/Game/TestPlatform/Maps/L_TestPlatformEntry'
[editor]  -Map /Game/Carla/Maps/Town05_Opt (extra)       MAPRESOLVE map='/Game/Carla/Maps/Town05_Opt' … panel=off (not an entry map) ready='LogWorld: Bringing World .* up for play' engineArg='/Game/Carla/Maps/Town05_Opt'

[platform] -Map (none)                                   map     project default (/Game/TestPlatform/Maps/L_TestPlatformEntry) / engineArg none                  / panel   expected (entry map)
[platform] -Map ltestplatformentry                        map     ltestplatformentry -> /Game/TestPlatform/Maps/L_TestPlatformEntry / engineArg /Game/TestPlatform/Maps/L_TestPlatformEntry / panel   expected (entry map)
[platform] -Map town03                                   <3 WARNING lines> map     town03 (unresolvable -> engine reverts to /Game/TestPlatform/Maps/L_TestPlatformEntry) / engineArg town03 / panel   expected (via fallback to the default map)
[platform] -Map /Game/TestPlatform/Maps/L_TestPlatformEntry map  /Game/TestPlatform/Maps/L_TestPlatformEntry / engineArg /Game/TestPlatform/Maps/L_TestPlatformEntry / panel   expected (entry map)
[platform] -Map /Game/Carla/Maps/Town05_Opt (extra)       map/engineArg /Game/Carla/Maps/Town05_Opt / panel   off (not an entry map)
```

The dry preflight `engineArg` matches line 516 of the corresponding real launch in every case, and the only case where the preflight's `package` is not a `/Game/...` path (`town03`) is the case that is warned about and whose `panel` text stops claiming the entry map directly.

## 7. Control run — is the map argument actually load-bearing at all?

To rule out "the entry level loads no matter what", one run pointed the editor at a *real* package that is **not** `GameDefaultMap`
(evidence `13-editor-town05-control-*`):

```powershell
pwsh -NoProfile -File .\run-editor-lowquality.ps1 -Map /Game/Carla/Maps/Town05_Opt
```

stdout:

```
launching CARLA (editor/game path) 1280x720 screen=70 map=/Game/Carla/Maps/Town05_Opt panel=off (not an entry map)
map is up (pid 34844); the config panel is off on this map (not an entry map)
```

log:

```
516: LogInit: Command Line: -windowed … -TestPlatformBackend=http://127.0.0.1:8765 /Game/Carla/Maps/Town05_Opt -ExecCmds=sg.ViewDistanceQuality 0,… -game
2928: LogWorld: Bringing World /Game/Carla/Maps/Town05_Opt.Town05_Opt up for play (max tick rate 0) at 2026.11.30-21.22.38
```

counts in that log: `Bringing World /Game/TestPlatform/Maps/L_TestPlatformEntry` = **0**, `test platform UI added` = **0** — matching the script's `panel=off (not an entry map)`. So the command line does govern the loaded world, and the panel neither appears where it should not nor stays silent on the entry map (run 01/05 `panel=expected` → `test platform UI added` present). This also shows the change did not break the "non-entry map" branch.

## 8. Why the printed text can be trusted now (code reading, cross-checked against the runs)

- `Source\TestPlatform\Platform\tools\run-editor-lowquality.ps1:148`
  `$resolvedMap = if ($Map -eq '') { '' } else { Resolve-EntryMapPackage -Name $Map -EntryMaps $entryMaps }`
  `:149 $mapIsPackagePath = $resolvedMap -ne '' -and $resolvedMap.StartsWith('/')`
  `:179-191` the three `WARNING:` lines; `:203-209` the `panel` text (`expected (via fallback to the default map)` / `off (fallback map is not an entry map)`); `:211-221` the `MAPRESOLVE` line incl. `engineArg`; `:282-284` the engine launch uses the resolved path:
  ```
  # Forward the resolved package path, not the raw -Map token: …
  if ($resolvedMap -ne '') { $arguments += $resolvedMap }
  ```
- `Source\TestPlatform\Platform\tools\run-platform.ps1:566-567` same resolution; `:601-613` the warnings; `:637-651` the `-Check` block; `:759` and `:771` `if ($resolvedMap -ne '') { $arguments += $resolvedMap }` in the editor and package branches; `:789` readiness markers.
- `…\tools\lib\resolve-config.ps1` (unmodified): `Get-EntryMaps` (`:743`) reads `+EntryMaps` from `Config\DefaultGame.ini`; `Test-EntryMapName`/`Resolve-EntryMapPackage` (`:830`/`:784`) compare with `Get-MapComparisonKey`, which lowercases and strips `[_\- ]` — which is why `ltestplatformentry` matches `L_TestPlatformEntry`.
- Product side, for context only: `Source\TestPlatform\Private\TestPlatformModule.cpp:432-464 IsEntryMap` decides the panel from the world that actually loaded; `:393` logs `test platform UI added to the game viewport`. The gate being world-derived is why launcher honesty is the right place to fix.
- `CHANGELOG.md` gains one bullet describing exactly this behaviour: `` * **`run-editor-lowquality.ps1 -Map` and `run-platform.ps1 -Map` now forward the resolved map, so a short name actually loads.** `` — consistent with the measurements above (not used as evidence).

## 9. Unverified

- **`run-platform.ps1 -Client package` (packaged client) was not verified end to end.** `pwsh -NoProfile -File .\run-platform.ps1 -Client package -Map ltestplatformentry` printed the right line — `map=ltestplatformentry -> /Game/TestPlatform/Maps/L_TestPlatformEntry` (evidence `14-runplatform-package-check.txt` and `15-runplatform-package-short-stdout.txt`, which shows `可执行文件：…\Build\Package\Carla-1.0-Win64-Shipping\CarlaUnreal.exe`) — and a `CarlaUnreal-Win64-Shipping` process did start and run (8 GB, 472 s CPU, listening on port 2000), but the `-ABSLOG` path the script names (`…\Platform\runs\launcher\client-20261130-212415.log`) was never created, and no `*.log` exists anywhere under `Build\Package\Carla-1.0-Win64-Shipping`. The script itself timed out with `等了 300 秒仍没在日志里看到就绪标记`. **Without an engine log there is no evidence of which map the packaged client loaded**, so I do not claim it. This branch is outside the stated requirement (R1/R2 name the two launcher invocations `-Map ltestplatformentry`, exercised here through the `editor` client path that both scripts own); the code path is the same `if ($resolvedMap -ne '') { $arguments += $resolvedMap }` as the verified editor branch (`run-platform.ps1:759` / `:771`), but that is code reading, not evidence.
- I did not test `-Map` with an explicit `.Asset` suffix (`/Game/.../L_TestPlatformEntry.L_TestPlatformEntry`) against the live engine; only the dry preflight normalisation exists. Not required by the task statement.

## 10. Reproduction

```powershell
# setup
Set-Location C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools
Get-Process UnrealEditor,CarlaUnreal -ErrorAction SilentlyContinue   # must be empty
Get-NetTCPConnection -LocalPort 2000,8765 -State Listen -ErrorAction SilentlyContinue  # must be empty

# dry matrix (no engine started)
pwsh -NoProfile -File .\run-editor-lowquality.ps1 -Map ltestplatformentry -ResolveOnly
pwsh -NoProfile -File .\run-editor-lowquality.ps1 -Map town03 -ResolveOnly
pwsh -NoProfile -File .\run-platform.ps1 -Client editor -Map ltestplatformentry -Check
pwsh -NoProfile -File .\run-platform.ps1 -Client editor -Map town03 -Check

# the failing case, for real
pwsh -NoProfile -File .\run-editor-lowquality.ps1 -Map ltestplatformentry     # then read Saved\Logs\CarlaUnreal.log
Select-String -Path ..\..\..\..\..\Saved\Logs\CarlaUnreal.log -Pattern 'LogInit: Command Line|Bringing World .* up for play|test platform UI added|Can.t Find URL|failed to resolve|Failed to enter'
# expect: Command Line carries /Game/TestPlatform/Maps/L_TestPlatformEntry, "Bringing World …L_TestPlatformEntry… up for play",
#         "test platform UI added", and zero "Can't Find URL / failed to resolve ltestplatformentry / Failed to enter"
pwsh -NoProfile -File .\run-platform.ps1 -Stop
```

Environment used: engine `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe` (from `platform.config.json (enginePath)`), project `…\CarlaUnreal\CarlaUnreal.uproject`, backend `http://127.0.0.1:8765`. After the review: `UE procs: 0`, `port 2000 listening: 0`, `port 8765 listening: 0` (`16-stop-backend-final2.txt`, which also shows `已停止 pid 36048（python）` / `端口 8765 已释放`).

## 11. Evidence index (`acceptance/evidence/`)

| file | content |
|---|---|
| `01-editor-short-launch.log` / `-markers.txt` / `launch-editor-short-stdout.txt` | `run-editor-lowquality.ps1 -Map ltestplatformentry`: full engine log, marker grep with line numbers, script stdout |
| `03-editor-town03-stdout.txt` / `-launch.log` / `-markers.txt` | same script, `-Map town03`: warnings, resolve failure, fallback |
| `05-runplatform-short-stdout.txt` / `-launch.log` / `-markers.txt` | `run-platform.ps1 -Client editor -Map ltestplatformentry` |
| `06-runplatform-town03-stdout.txt` / `-launch.log` / `-markers.txt` | `run-platform.ps1 -Client editor -Map town03` |
| `07-…`, `08-…` | editor script: empty `-Map`, full `/Game/...` path |
| `09-…`, `10-…` | platform script: empty `-Map`, full `/Game/...` path |
| `11-dry-matrix.txt` | all `-ResolveOnly` / `-Check` cases with timestamps and exit codes |
| `13-editor-town05-control-*` | control run on a real non-entry package |
| `14-runplatform-package-check.txt`, `15-runplatform-package-short-stdout.txt` | packaged-client preflight and its timed-out launch (see §9) |
| `02-`, `04-`, `12-`, `16-stop-backend*.txt` | backend stop receipts incl. final port check |
| `pre-existing-CarlaUnreal-20261130T125647Z.log` | copy of the pre-existing editor log taken before I ran anything, so no previous test's log was destroyed |
| `dry-editor-lowquality.txt`, `dry-run-platform.txt` | raw first-pass dry-run transcripts |

## 12. Verdict

**PASS.** Each of R1–R6 has direct, reproduced evidence: the short name reaches line 516 of the engine command line as `/Game/TestPlatform/Maps/L_TestPlatformEntry`, the engine brings that world up for play and adds the panel, and the prior failure strings are absent from the short-name logs on **both** scripts. Inputs that cannot resolve are named as such before the launch and their stated outcome matches the log. The one gap — the packaged-client branch — is recorded as `unverified` in §9 and does not touch R1–R6 as stated.
