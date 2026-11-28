# Runbook — vertical pan fix + route overlay (pan-and-route)

Prepared while the editor singleton was held by `vehicle-art-fix`. Every step
below is copy-pasteable so nothing has to be worked out under time pressure.

## 0. Preconditions

```powershell
# no editor may live: Build.bat fails on the locked DLL
Get-Process UnrealEditor,UnrealEditor-Cmd,CarlaUnreal -ErrorAction SilentlyContinue
foreach($p in 2000,2001,2002,8765){ $r=Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue
  if($r){"$p LISTEN pid=$($r.OwningProcess -join ',')"}else{"$p free"} }
```

`vehicle-art-fix` hands the singleton over by message. Do not kill its editor.

## 1. Build — a real compile of the changed TU

The known trap is the shared UBT log: move stale `Log*.txt` /
`Trace-backup-*.uba` aside first, or `IOException ... BackupLogFile` aborts it.

```powershell
$ubt = "$env:LOCALAPPDATA\UnrealBuildTool"
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
New-Item -ItemType Directory -Force "$ubt\stale-$stamp" | Out-Null
Get-ChildItem $ubt -Filter 'Log*.txt'        | Move-Item -Destination "$ubt\stale-$stamp" -Force
Get-ChildItem $ubt -Filter 'Trace-backup-*.uba' | Move-Item -Destination "$ubt\stale-$stamp" -Force

# force a real compile of the changed TU: "up to date" is not evidence
Remove-Item "C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Intermediate\Build\Win64\x64\UnrealEditor\Development\TestPlatform\PreviewCameraRig.cpp.obj" -Force -ErrorAction SilentlyContinue

& "G:\Epic\EpicApps\UE_5.8_Carla\Engine\Build\BatchFiles\Build.bat" `
    CarlaUnrealEditor Win64 Development `
    -Project="C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" `
    -WaitMutex -MaxParallelActions=6
```

Evidence to keep: the log must contain a `[x/y] Compile ... PreviewCameraRig.cpp`
line (not just "up to date"), plus the final `Build succeeded`. Record the DLL:

```powershell
Get-Item "C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Binaries\Win64\UnrealEditor-TestPlatform.dll" |
    Select-Object Name,Length,LastWriteTime
```

## 2. Shared launch (vehicle-art-fix starts it)

```powershell
& "G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe" `
  "C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" `
  -game -windowed -ResX=1600 -ResY=900 -nosound -nologtimes `
  -TestPlatformBackend=http://127.0.0.1:8765 `
  -ABSLOG="C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\Logs\verify-pan-route.log" `
  -ExecCmds="sg.ViewDistanceQuality 0,sg.ShadowQuality 0,sg.PostProcessQuality 0,sg.TextureQuality 0,sg.EffectsQuality 0,sg.FoliageQuality 0,sg.ShadingQuality 0,sg.AntiAliasingQuality 0,r.DynamicGlobalIlluminationMethod 0,r.ReflectionMethod 0,r.Shadow.Virtual.Enable 0,r.AntiAliasingMethod 0,r.SSR.Quality 0,r.AmbientOcclusionLevels 0,r.BloomQuality 0,r.MotionBlurQuality 0,r.DepthOfFieldQuality 0,r.ScreenPercentage 50"
```

Backend (if not already up), from the repo's documented interpreter:

```powershell
Start-Process -FilePath 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' `
  -ArgumentList 'run.py' `
  -WorkingDirectory 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend' `
  -WindowStyle Hidden
```

## 3. Route captures (two presets + hide/show)

```powershell
cd "C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\evidence-pan-route"
$pid_ = (Get-Process UnrealEditor | Select-Object -First 1).Id
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' capture_presets.py $pid_ .
```

Produces `route-loop.png`, `route-cross.png`, `route-hidden.png`,
`route-shown-again.png`, `capture-summary.json`.

Then quantify "obvious" instead of asserting it — count overlay-coloured
pixels, using the same idea as evidence-19's `count_route_pixels.py` but with
the new magenta target:

```powershell
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' count_overlay_pixels.py route-loop.png route-cross.png route-hidden.png
```

## 4. Drag check

The real drag cannot be driven from here (no synthetic mouse into the Slate
catcher that also proves what the user sees), so the honest evidence is:

```powershell
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' verify_offline.py
```

which reads the sign out of the C++ source and pushes the four drag directions
through the same arithmetic. **Report it as reasoned, not observed.**

## 5. Cleanup

```powershell
Get-Process UnrealEditor,UnrealEditor-Cmd,CarlaUnreal -ErrorAction SilentlyContinue | Stop-Process -Force
Get-CimInstance Win32_Process -Filter "Name='python.exe'" |
  Where-Object { $_.CommandLine -like '*TestPlatform*run.py*' } |
  ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
# then confirm 2000/2001/2002/8765 free; 8899 may be the Docs http.server, leave it
```

## 6. Commit (once, Chinese)

```powershell
git -C "C:\GameProject\CarlaUE5\carla" add Unreal/CarlaUnreal/Source/TestPlatform/Private/PreviewCameraRig.cpp `
    Unreal/CarlaUnreal/Source/TestPlatform/Platform/backend/app/session_runner.py
git -C "C:\GameProject\CarlaUE5\carla" commit -m "..."
git -C "C:\GameProject\CarlaUE5\carla" show --stat --oneline
git -C "C:\GameProject\CarlaUE5\carla" status --porcelain
```

`CarlaUnreal.uproject` is modified by someone else — do not stage it.
