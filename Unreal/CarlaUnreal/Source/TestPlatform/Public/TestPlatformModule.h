#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Modules/ModuleInterface.h"
#include "PreviewCameraRig.h"
#include "TestPlatformApi.h"
#include "UObject/StrongObjectPtr.h"

class STestPlatformUI;
class FTestPlatformHoloHost;
class SWindow;
class FJsonObject;
class ACameraActor;
class APlayerController;
class APawn;
class ARouteHintActor;
class ARacingLineActor;
class AActor;
class UGameViewportClient;
class UGameInstance;
class USceneCaptureComponent2D;
class UTexture2D;
class UTextureRenderTarget2D;
class UWorld;

/**
 * Runtime module of the CARLA test platform (ships in packaged builds).
 *
 * Hosts the native configuration UI on the game viewport, owns the runtime
 * camera actor, starts the Python backend in a window the operator can watch and
 * close, and turns session state changes into the continuous camera move from the
 * map overview into the driving ego.
 */
class FTestPlatformModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	/**
	 * FWorldDelegates::OnPIEEnded. The engine marks every PIE object as garbage
	 * right after this delegate and then asserts when one of them is still
	 * referenced, so whatever this module holds strongly against the session
	 * has to be released here -- no ticker runs in between.
	 */
	void OnPIEEnded(UGameInstance* EndedInstance);

	/**
	 * Asynchronously preloads the target CARLA map package (.umap + hard
	 * dependencies) via LoadPackageAsync on UE's async loading thread before
	 * asking Python to call client.load_world(). Keeps the UI responsive
	 * during disk I/O and shortens the final OpenLevel hitch.
	 */
	void PreloadMapPackageAsync(const FString& MapId, TFunction<void(bool /*bPreloaded*/)> OnDone);
	float GetMapPreloadProgress() const { return MapPreloadProgress; }
	bool IsMapPreloading() const { return bMapPreloading; }

	void ShowPanel();
	void HidePanel();
	void TogglePanel();
	bool IsPanelShown() const;

	/**
	 * TestPlatform.UiImpl: push the cvar's value into the panel's weather block
	 * (Slate cards or the UMG cards). A no-op while no panel exists; the value is
	 * applied again when one is created.
	 */
	void ApplyWeatherUiImpl();
	/**
	 * TestPlatform.SelectWeather <id>: select a weather preset exactly as a chip
	 * click does. Needs a panel. The launch-line form (-TestPlatformWeather=) is
	 * what an unattended run uses, because a 0.5 fps -game window does not take
	 * typed console input (see Docs/UE-PLAYBOOK.md).
	 */
	void SelectWeatherFromConsole(const FString& WeatherId);

	/**
	 * TestPlatform.HoloAction <Action> [Args]: invoke a holographic cockpit
	 * hotspot exactly as clicking it does, then dump the cockpit's live text to
	 * the log. Needs the cockpit up. Same reason as TestPlatform.RunLayout and
	 * TestPlatform.RouteHint: a game window takes no synthetic mouse input from
	 * another process, so without this the cockpit's buttons could not be
	 * exercised by automation at all.
	 */
	void HoloActionFromConsole(const TArray<FString>& Args);

	/** Backend root URL; resolves -TestPlatformBackend= (see FTestPlatformApi::RootUrl). */
	static FString GetPanelUrl();

private:
	bool TickRuntime(float DeltaTime);
	bool TickSessionPoll(float DeltaTime);

	void EnsureUI(UGameViewportClient* ViewportClient);
	/**
	 * Takes whichever widget is currently on the viewport (the holographic
	 * cockpit's shell, or the native panel) off it.
	 */
	void RemoveUIWidgetFrom(UGameViewportClient* ViewportClient);
	/** Is this the map that hosts the holographic cockpit? Short name, PIE prefix stripped. */
	bool IsHoloMap(const FString& InMapId) const;
	/** True only for empty shell entry maps (L_HoloConfigUi / L_TestPlatformEntry), not real towns. */
	bool IsEmptyEntryMap(const FString& InMapId) const;
	/**
	 * Pins the game viewport's own window to its current size.
	 *
	 * SWindow::ShouldPreserveAspectRatio has no setter and the PIE window is built
	 * with SizingRule(UserSized), so a ratio cannot be asked for after the fact.
	 * FWindowSizeLimits can: WM_GETMINMAXINFO reads GetSizeLimitsForWindow on every
	 * sizing message, so min == max makes the window immovable. Only applied to a
	 * window of the game's own -- locking the editor's main window (Play in Viewport)
	 * would freeze the whole editor.
	 */
	void LockViewportWindow(UGameViewportClient* ViewportClient);
	/**
	 * Takes the panel off the game viewport and hands the input back to the map.
	 *
	 * MapId/Reason are the verdict the map gate just reached (TickRuntime passes
	 * the same two values it logs): the removal is the line an operator greps
	 * after the panel vanished, so it names the map it happened in and why,
	 * instead of only saying "removed from the game viewport". Both default to
	 * empty for a caller that has no verdict; the log then falls back to the
	 * viewport's own world and says no reason was recorded.
	 */
	void RemovePanelFromViewport(const FString& InMapId = FString(), const FString& InReason = FString());
	void EnsureCamera(UWorld* World, APlayerController* PlayerController);
	APawn* ResolveLiveEgoPawn(UWorld* World);
	void UpdateLiveFollowCameraPose(UWorld* World);
	void ApplyCameraPose();
	void UpdateEvalReportCamera(float DeltaTime);
	void EnsureSensorRig(UWorld* World);
	void DestroySensorRig(bool bNotifyBackend = true);
	void TickRuntimeSensors(UWorld* World, APawn* EgoPawn);
	void TickLidarOverlay(UWorld* World, APawn* EgoPawn);
	void TickSegCapture(UWorld* World, APawn* EgoPawn);
	void SetBackendLidarEnabled(bool bEnable);
	void PollBackendLidarPoints();
	void ApplyInputMode(bool bUICaptured);

	/**
	 * Map gate. The panel only exists in an entry-map run: the whitelist comes
	 * from UTestPlatformSettings (DefaultGame.ini), -TestPlatformForceUI forces
	 * it on everywhere, and an explicit TestPlatform.Panel is a manual override.
	 */
	bool IsEntryMap(const FString& MapId) const;
	/**
	 * Map package name of a world, with the PIE instance id stripped from the
	 * last path segment (see StripPiePrefix). Full package path, not a short
	 * name: the gate compares it against the whitelist and logs it.
	 */
	static FString WorldMapId(const UWorld* World);
	/** True when MapId is the town the panel itself asked the backend to load. */
	bool IsBackendPreviewMap(const FString& MapId) const;
	/**
	 * Forgets ExpectedPreviewMap when its request can no longer deliver a world
	 * change (the request failed, or the session ended in error), so a later
	 * manual load of exactly that town is not mistaken for the live preview.
	 */
	void ClearExpectedPreview(const TCHAR* Why);
	/** Forgets the per-run gate state when the game/PIE session is gone. */
	void ResetGateForNewSession();

	void TryStartBackend(bool bImmediate = false);

	/**
	 * Is the unattended backend start allowed? Both switches, as one answer: the
	 * project setting (UTestPlatformSettings::BackendAutoStart) is the master and
	 * the cvar (TestPlatform.BackendAutoStart) can only switch an already-on start
	 * further off. The panel's gate asks this before it promises a launch, so the
	 * two paths cannot disagree about whether a process may be opened.
	 */
	bool BackendAutoStartEnabled() const;

	/**
	 * Where the backend's own output goes, as a sentence for the panel's
	 * 「日志位置」 line: the backend prints into the terminal window SpawnBackend
	 * opens and writes no log file, so the honest answer is the window title, the
	 * directory and the command, not a path to a file that does not exist.
	 */
	FString BackendLogLocation() const;

	/**
	 * Starts the backend on an explicit user request (the gate's 「重试」 /
	 * 「手动启动」 buttons and the `TestPlatform.StartBackend` console command).
	 * Probes /health first, so a backend that is already answering is never
	 * duplicated; unlike the automatic path it bypasses the one-shot latch and the
	 * 8 s rate limit. Returns false (and OutError) only when the request cannot be
	 * issued at all.
	 */
	bool StartBackendNow(FString& OutError);

	/** Completion of the GET /health probe that decides whether run.py is needed. */
	void OnBackendProbeResponse(FHttpRequestPtr Request,
		FHttpResponsePtr Response, bool bConnectedSuccessfully);
	/** bExplicit is the user-requested launch: it bypasses latch and rate limit. */
	bool SpawnBackend(const FString& Host, int32 Port, bool bExplicit = false);

	// ---- backend launch configuration (see TestPlatformSettings.h) ----
	/**
	 * Where the backend comes from, after every layer has been consulted:
	 * command line, Saved/TestPlatform/backend.json, environment, the repo-root
	 * platform.config.json, UTestPlatformSettings, the built-in defaults. Every
	 * field also records which layer supplied it, so the log line and the JSON
	 * handed to launch.ps1 say where each value came from instead of presenting a
	 * fallback as configuration.
	 */
	struct FBackendLaunch
	{
		FString BackendRoot;
		FString BackendRootSource;
		FString PythonExe;
		FString PythonExeSource;
		/**
		 * False when PythonExe was derived from CondaRoot + CondaEnv instead of
		 * being configured. WriteBackendConfigFile uses this: a derived path is
		 * never written into the config file as `pythonExe`, because that key
		 * outranks condaRoot+condaEnv both here and in launch.ps1, so persisting
		 * it would freeze the environment name the operator chose -- the F1
		 * defect of round 19.
		 */
		bool bPythonExeDerived = false;
		FString CondaRoot;
		FString CondaRootSource;
		FString CondaEnv;
		FString CondaEnvSource;
		/**
		 * What the backend reads the CARLA content and source tree from. These
		 * travel to launch.ps1 as carlaRoot / carlaMapsDir and it exports them as
		 * CARLA_ROOT / CARLA_MAPS_DIR, which is what app/paths.py consumes.
		 * Without them a relocated backend kept reading this machine's project.
		 */
		FString CarlaRoot;
		FString CarlaRootSource;
		FString CarlaMapsDir;
		FString CarlaMapsDirSource;
		/**
		 * Which layer produced each value: 6 command line, 5 runtime config file,
		 * 4 environment, 3 Project Settings, 2 platform.config.json, 1 built-in
		 * default, 0 unset. WriteBackendConfigFile only rewrites a key when the
		 * resolved rank is *above* the file (i.e. the user spelled it on the
		 * command line) -- so a value the operator wrote into the file is never
		 * replaced by this module's own derivation.
		 */
		int32 BackendRootRank = 0;
		int32 PythonExeRank = 0;
		int32 CondaRootRank = 0;
		int32 CondaEnvRank = 0;
		int32 CarlaRootRank = 0;
		int32 CarlaMapsDirRank = 0;

		FString Host;
		FString Port;

		bool IsValid() const { return !BackendRoot.IsEmpty() && !PythonExe.IsEmpty(); }
	};

	/** Range of the rank field above, see FBackendLaunch::BackendRootRank. */
	static constexpr int32 RankUnset = 0;
	static constexpr int32 RankDefault = 1;
	static constexpr int32 RankPlatformConfig = 2;
	static constexpr int32 RankProjectSettings = 3;
	static constexpr int32 RankEnv = 4;
	static constexpr int32 RankConfigFile = 5;
	static constexpr int32 RankCommandLine = 6;

	/** Resolve the launch configuration once per start attempt (never cached across edits). */
	FBackendLaunch ResolveBackendLaunch() const;
	/**
	 * Checks that a backend root can actually be started before a window is
	 * opened for it: run.py, launch.ps1, and the `tools/` directory the backend
	 * imports from (app/preview.py does `import render_map_preview`, which lives
	 * in tools/). Copying only `backend/` elsewhere therefore used to satisfy
	 * every check the client made and then die on ModuleNotFoundError inside the
	 * terminal window. False fills OutError with a message naming the missing
	 * path, the layer that supplied the root, and what the directory must contain.
	 */
	bool ValidateBackendRoot(const FBackendLaunch& Launch, FString& OutError) const;
	/**
	 * Writes the resolved configuration to Saved/TestPlatform/backend.json -- the
	 * file launch.ps1 reads. Returns false and OutError when the directory or file
	 * cannot be written, which is a launch failure worth reporting in the panel.
	 */
	bool WriteBackendConfigFile(const FBackendLaunch& Launch, FString& OutError) const;
	/** Path of that runtime config file (also what launch.ps1 is pointed at). */
	static FString BackendConfigPath();
	/** Directory that holds run.py: BackendRoot, or the shipped project layout. */
	FString BackendDir() const;
	/** launch.ps1 inside BackendDir; empty when it is not there. */
	FString LaunchScriptPath() const;
	/** pwsh.exe: the shell launch.ps1 needs; empty when PowerShell 7 is absent. */
	FString PowerShellExe() const;

	/** wt.exe (or the -TestPlatformBackendLauncher= override) for the visible
	 *  backend window; empty when no usable launcher exists. */
	FString TerminalLauncher() const;

	void RequestSessionState();
	void OnSessionStateResponse(FHttpRequestPtr Request,
		FHttpResponsePtr Response, bool bConnectedSuccessfully);
	void HandleSessionState(const FString& State, const TSharedPtr<FJsonObject>& Root);
	/**
	 * Put the panel into (or out of) its run layout.
	 *
	 * A run no longer takes the panel off the screen: it collapses the config area
	 * and shows the run bar, which is the only place the 停止 verb exists. So
	 * "hidden for a run" here means "in run mode", and it is the latch the stop
	 * path restores from -- see HandleSessionState.
	 */
	void SetPanelRunMode(bool bRunning);

	// ---- route hint (see ARouteHintActor) ----
	/**
	 * Spawns the route hint actor for `World` and keeps it fed.
	 *
	 * The hint replaces the backend's world.debug lines with ground-hugging
	 * geometry. Everything it shows comes from what the panel already polls:
	 * /sessions/{id}/plan.json for the geometry, and route.width_* / ego.{x,y,z}
	 * from /sessions/current for the width and the part the ego has eaten. The
	 * plan is refetched whenever the backend's point count changes, so selecting
	 * another route in the config screen redraws immediately instead of waiting
	 * for the world to be entered.
	 */
	void EnsureRouteHint(UWorld* World);
	void TickRouteHint(UWorld* World, float DeltaSeconds);
	/**
	 * Spawns ARacingLineActor for `World` and keeps it alive for that world only.
	 *
	 * A renderer of its own (backend `renderer == "racing"`), not a rewrite of
	 * the hint: the hint's geometry/chevrons/pac-man behaviour stays exactly as
	 * it is, and only one of the two is ever visible. See RacingLineActor.h for
	 * the 0..1 UV convention this renderer's material expects.
	 */
	void EnsureRacingLine(UWorld* World);
	void RequestRoutePlan();
	void OnRoutePlanResponse(const FString& SessionId, bool bOk,
		const TArray<FVector>& PointsCm, const FString& Error);
	/** Records the route/ego fields of the latest /sessions/current answer. */
	void ApplySessionRouteState(const TSharedPtr<FJsonObject>& Root);
	/**
	 * Shows or hides the hint. bPostToBackend also tells the backend, so its
	 * run config remembers the choice (and the debug lines it still draws agree
	 * while both exist).
	 */
	void SetRouteHintVisible(bool bVisible, bool bPostToBackend);
	bool IsRouteHintVisible() const { return bRouteHintVisible; }
	/**
	 * Which renderer paints the route: true = the mesh actor above, false = the
	 * backend's original world.debug.draw_line overlay. The backend owns the
	 * setting (`renderer` in /route/width); this mirrors what it last answered and
	 * hides the mesh when the debug overlay is the one drawing.
	 */
	bool IsRouteRendererMesh() const { return bRouteRendererIsMesh; }

	TSharedPtr<STestPlatformUI> UI;
	/**
	 * The holographic cockpit's host, alive only while the run started on
	 * L_HoloConfigUi. The native panel above stays alive too, headless.
	 */
	TSharedPtr<FTestPlatformHoloHost> HoloHost;
	/** This run shows the holographic cockpit instead of the native panel. */
	bool bHoloMode = false;
	/** The window whose size is already pinned, so the pin is applied once. */
	TWeakPtr<SWindow> LockedWindow;
	/** -TestPlatformWeather=: selected once the panel's catalog has arrived. */
	FString StartupWeatherId;
	TWeakObjectPtr<ACameraActor> CameraActor;
	TWeakObjectPtr<APlayerController> PlayerControllerPtr;
	TWeakObjectPtr<UGameViewportClient> CachedViewportClient;
	FTSTicker::FDelegateHandle RuntimeHandle;
	FTSTicker::FDelegateHandle PollHandle;
	/** FWorldDelegates::OnPIEEnded, unbound in ShutdownModule. */
	FDelegateHandle PIEEndedHandle;
	/** FCoreUObjectDelegates::PreLoadMap / PostLoadMapWithWorld for MoviePlayer & preload cleanup. */
	FDelegateHandle PreLoadMapHandle;
	FDelegateHandle PostLoadMapHandle;
	FDelegateHandle PrepareLoadingScreenHandle;

	FString ResolveMapPackagePath(const FString& MapId) const;
	void OnPrepareStartupLoadingScreen();
	void OnPreLoadMap(const FString& MapName);
	void OnPostLoadMapWithWorld(UWorld* LoadedWorld);
	void EnsureStartupBarrier(UGameViewportClient* ViewportClient);
	void UpdateStartupBarrier(UGameViewportClient* ViewportClient);
	void DismissStartupBarrier(UGameViewportClient* ViewportClient, const TCHAR* Reason);

	uint64 MapPreloadSerial = 0;
	bool bMapPreloading = false;
	FString MapPreloadingId;
	FString MapPreloadingPackagePath;
	float MapPreloadProgress = 0.f;
	TStrongObjectPtr<UPackage> PreloadedMapPackage;

	// ---- Lyra CommonLoadingScreen-style startup readiness barrier ----
	/** Top-most ZOrder=10000 overlay holding the loading screen until backend + preview are ready. */
	TSharedPtr<SWidget> StartupBarrierOverlay;
	TSharedPtr<class STextBlock> StartupBarrierStatusText;
	bool bStartupBarrierDismissed = false;
	double StartupBarrierShownAt = 0.0;

	FPreviewCameraRig CameraRig;
	FString LastSessionState = TEXT("none");
	bool bPollInFlight = false;
	/**
	 * HTTP timeout for GET /sessions/current, in seconds.
	 *
	 * The answer is built on the game thread and can only be produced while the
	 * simulator ticks. On a heavy map the panel measures ~0.5 fps, i.e. 2 s per
	 * tick and several ticks per answer; a fixed 2 s budget expired against a
	 * perfectly healthy backend and every retry expired the same way, so the
	 * poll never delivered again. Starts at the floor, doubles when a request
	 * misses (bounded by the ceiling), resets on a good answer.
	 */
	float SessionPollTimeoutSeconds = 20.0f;
	/** when the current poll went out, for the recovery log line */
	double PollStartedAt = 0.0;
	/** Minimum interval (s) between consecutive GET /sessions/current polls (B12b). */
	static constexpr double kSessionPollMinIntervalSeconds = 0.5;
	/** Timestamp of the most recent GET /sessions/current dispatch (FPlatformTime::Seconds). */
	double LastSessionPollAt = 0.0;
	bool bPanelAdded = false;
	bool bUICaptured = false;
	bool bUICapturedUIOnly = false;
	/**
	 * The session state at which the panel entered its run layout.
	 *
	 * F2 root cause 1: `stop()` sets state="stopping" and joins the tick thread
	 * (up to 5 s) before it reaches "stopped", so a 0.2 s poll almost always sees
	 * "stopping" first. Restoring only when Previous ∈ {running, preview} then
	 * missed the transition and the panel never came back. The latch below is the
	 * fix: remember what the panel was doing, and restore on the way out of a run
	 * whatever the intermediate state was.
	 */
	bool bRunLayoutActive = false;
	/** The session state the last HandleSessionState() saw, for one log line per change. */
	FString RunLayoutState;
	/**
	 * The session is in `error`. The panel has to stay on screen while that is
	 * true: it is the only place the error is reported, so removing it hides the
	 * failure. Cleared when a new session starts or the gate resets for a new run.
	 *
	 * F2 root cause 2 was the opposite reading -- an error was allowed to make
	 * `bAllowed` false, which took the panel off the viewport for the rest of the
	 * run (see the map gate in TickRuntime).
	 */
	bool bSessionErrored = false;

	// ---- map gate (see IsEntryMap / UTestPlatformSettings) ----
	/** Whitelist read once at startup from UTestPlatformSettings. */
	TArray<FString> EntryMaps;
	/** The map the gate last ruled on, for one log line per map instead of per frame. */
	FString LastGatedMapId;
	/** Last gate verdict; starts true so the first frame logs its decision. */
	bool bPanelAllowed = true;
	/** -TestPlatformForceUI on the command line: the panel ignores the gate. */
	bool bForceUI = false;
	/**
	 * The map of this game/PIE session's first world. Set once and never
	 * rewritten: it is the only map that can arm the panel, so a stray
	 * load_world into an entry map later in the run cannot arm it.
	 */
	FString RunStartMapId;
	/** Map package of the runtime world seen on the previous tick (world-change detection). */
	FString LastRuntimeMapId;
	/** This run started on an entry map and has not left the entry flow. */
	bool bEntryMapArmed = false;
	/** The start map was seen, so the gate has decided for this run. */
	bool bGateDecided = false;
	/** The run's arm was dropped by a world change that was not a backend preview. */
	bool bEntryFlowLeft = false;
	/**
	 * The map that ended the entry flow (the first world change the panel did
	 * not request); set once with bEntryFlowLeft and never rewritten, so the
	 * per-map log line names it instead of whatever map the run is on now.
	 */
	FString EntryFlowLeftMapId;
	/**
	 * Map the panel asked the backend to load (STestPlatformUI::OnPreviewRequest).
	 * That world change is the one exception an entry run keeps its panel through;
	 * it is cleared once the matching world change has been observed.
	 */
	FString ExpectedPreviewMap;
	/**
	 * The session the pending preview request created: the id the POST's answer
	 * carries (POST /sessions/preview_map destroys the old session and creates
	 * the new one inside the same request, and reports the new one). Empty
	 * until that answer arrives, and empty again once the expectation is
	 * dropped.
	 *
	 * B8: POST /sessions/preview_map destroys the old session and creates the new
	 * one inside the same request (see sessions_api.py), so until manager.create()
	 * has swapped `current_id`, GET /sessions/current keeps answering with the
	 * *old* session -- and destroy() leaves a session that ended in `error` in
	 * that state. Such an answer can reach HandleSessionState after
	 * OnPreviewRequest armed the expectation, and clearing it there disarms a
	 * preview that is being served at that very moment: the world change that
	 * follows then looks like a load nobody requested and the panel is taken off
	 * the viewport.
	 *
	 * An error is a verdict on this request only when it belongs to the session
	 * this request created. Every other error is about a session that is not
	 * this request's business -- the one it replaced dies in `error` as part of
	 * the request, not as its verdict -- so the expectation stays armed. While
	 * the request is still in flight its session is not known yet, and an error
	 * in that window cannot be about it either.
	 */
	FString PreviewSessionId;
	/**
	 * When the expectation was armed (the click), for the staleness guard: a
	 * request whose world change never arrives must not keep the expectation
	 * armed for the rest of the run.
	 */
	double ExpectedPreviewArmedAt = 0.0;
	/** The id the latest poll saw (empty when /sessions/current reports no session). */
	FString LastPolledSessionId;
	/** TestPlatform.Panel 1: an explicit request outranks the gate until Panel 0. */
	bool bPanelManuallyShown = false;
	double LastBackendAttempt = -100.0;
	double RuntimeSeconds = 0.0;
	double LastInputAssert = 0.0;
	bool bBackendSpawnAttempted = false;
	bool bBackendProbeInFlight = false;
	/** the in-flight probe belongs to an explicit start (spawns on "no answer") */
	bool bBackendProbeIsManual = false;
	/**
	 * The in-flight probe only checks whether a backend is already running, and
	 * must not spawn on "no answer": the automatic start is switched off
	 * (UTestPlatformSettings::BackendAutoStart or TestPlatform.BackendAutoStart).
	 * The probe survives the switch because a backend the user started by hand
	 * (or one already running from an earlier session) has to be adopted, not
	 * duplicated; only the launch is suppressed.
	 */
	bool bBackendProbeAdoptOnly = false;
	/** the "auto-start disabled" line is logged once, not once per tick. */
	bool bAutoStartDisabledLogged = false;
	FProcHandle BackendProcess;
	TSharedPtr<TAtomic<bool>> ModuleAlive;
	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> PollRequest;
	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> BackendProbeRequest;
	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> LidarPollRequest;

	// ---- frame rate readout (top bar chip) ----
	/**
	 * Smoothed frame interval, in seconds, measured from the delta of
	 * FPlatformTime::Seconds() at the very top of TickRuntime -- before any early
	 * return, so an idle editor (no game viewport, no session) still reports the
	 * real frame rate of the process. An exponential moving average with a ~0.5 s
	 * time constant: raw per-frame deltas are too noisy to read.
	 */
	double SmoothedFrameSeconds = 0.0;
	/** FPlatformTime::Seconds() at the previous TickRuntime; 0 until the first. */
	double LastFrameTimeSeconds = 0.0;
	/**
	 * Pushes the smoothed frame time to the UI. Called from TickRuntime only when
	 * the displayed text would change (fps rounded to an integer, or the ms value
	 * by a tenth), so a steady frame rate costs one comparison per frame and no
	 * widget work.
	 */
	void PushFrameRateToUI();
	/** Last values pushed, so the UI is only touched when the text changes. */
	int32 LastPushedFps = -1;
	int32 LastPushedFrameTenthsMs = -1;
	bool bLastPushedFpsVisible = true;

	// ---- route hint (ARouteHintActor) ----
	TWeakObjectPtr<ARouteHintActor> RouteHintActor;
	// ---- racing line (ARacingLineActor) ----
	TWeakObjectPtr<ARacingLineActor> RacingLineActor;
	/**
	 * `route.racing_width_m` as last polled, in centimetres. The racing line is
	 * a *world* width (a racing line is a physical band on the road), unlike the
	 * hint's screen-pixel width, so it is clamped exactly once, here, to
	 * [50, 2000] cm -- no further floors anywhere else.
	 */
	float PolledRacingWidthCm = 350.f;
	/**
	 * `route.racing_width_mode` as last polled: "racing_width" (the metres above
	 * are the authority -- the default, and what the user asked for) or
	 * "lane_ratio" (lane_ratio * lane width, only when an operator explicitly
	 * asked for a lane-relative band). It is a field of its own because the
	 * shared `width_mode` describes the *hint* band and defaults to lane_ratio;
	 * reading that one here is what made racing_width_m inert at the shipped
	 * default (0.98 m band instead of 3.5 m).
	 */
	FString PolledRacingWidthMode = TEXT("racing_width");
	/**
	 * Overview-only screen-space floor for the racing band, in pixels.
	 *
	 * The config screen shows the whole route from 676 m. There a 3.5 m band is
	 * 4.97 px wide (focal 960 px at 1920, depth 676 m) -- and because the material
	 * feathers its outer 18 % on each side, the bright core measured only 2 px
	 * (median) in round 12's capture: a hairline, i.e. "no route on the map",
	 * which is the state the original requirement is about. This floor lifts the
	 * band to at least 6 px in the overview (~4.1 m at that depth), which measures
	 * back as a 4 px core.
	 *
	 * It reaches the actor through ARacingLineActor::SetOverviewFloorCm and is
	 * therefore a screen-space fallback for the 676 m view only: the chase view
	 * passes 0, the operator's racing_width_m is untouched, and the geometry log
	 * keeps printing `width N cm` (the world width) with `overview floor N cm`
	 * beside it, so the two can never be mistaken for each other.
	 *
	 * 10 px, not the 6 px of round 12: 6 px of *geometry* measured back as a 4 px
	 * bright core (the material feathers its edges), which is still "a hairline"
	 * in the panel's map area. The floor is decided by the *camera depth* (over
	 * 150 m), not by whether an ego exists -- the config screen has no ego and is
	 * exactly the state the requirement is about, so "no ego" used to mean "no
	 * floor" there. See TestPlatformModule.cpp's kOverviewFloorMinDepthCm.
	 */
	float RacingOverviewMinPx = 10.f;
	/**
	 * `route.racing_overview_floor_px` as last polled: the overview floor in
	 * pixels, clamped to [0, 40] (0 = no floor: the band is then painted at the
	 * operator's world width in the overview too). Default 10, the value above.
	 */
	float PolledRacingOverviewFloorPx = 10.f;
	/** True once the backend has actually sent racing_overview_floor_px. */
	bool bPolledRacingOverviewFloorKnown = false;
	/** Route points of the current plan, pushed to the racing line on arrival. */
	TArray<FVector> RacingLineRouteCm;
	/** Own API instance for the plan fetch, so the panel's one stays untouched. */
	TSharedPtr<FTestPlatformApi> RouteHintApi;
	/**
	 * Carries the panel's free-rect reports (POST /route/view_rect). Separate
	 * from RouteHintApi because they answer different questions and must not
	 * share pending-request bookkeeping: the hint poll is a per-second loop, this
	 * fires only when the panel's layout actually moved.
	 */
	TSharedPtr<FTestPlatformApi> RouteViewRectApi;
	/** Session the hint's current geometry was fetched for. */
	FString RouteHintSessionId;
	/** True while a plan fetch is in flight (one at a time, per backend). */
	bool bRoutePlanInFlight = false;
	/** Point count the fetched geometry has, compared against the polled count. */
	int32 RouteHintPointCount = 0;
	/** When the last plan fetch went out, so a mismatch cannot spin. */
	double LastRoutePlanAttempt = -100.0;
	/** The switch's current state -- the backend's show_route is its identity. */
	bool bRouteHintVisible = true;
	/**
	 * When our own switch went out. The next polls still carry the previous
	 * value, so they are ignored for a few seconds instead of flipping the hint
	 * back and forth.
	 */
	double LastRouteToggleTime = -100.0;
	/** Last polled /sessions/current route + ego fields (see ApplySessionRouteState). */
	FString PolledSessionState = TEXT("none");
	int32 PolledRoutePoints = 0;
	bool bPolledRouteVisible = false;
	bool bPolledRouteVisibleKnown = false;
	/**
	 * `route.from_last_run`: the backend kept the polyline of the run that just
	 * ended, so the configuration screen can still draw it. It is *not* a live
	 * plan -- there is no ego and no pac-man cut -- but it is also not "no
	 * route", so a poll that carries it must never wipe the band (round 17: the
	 * band vanished the moment a run was stopped, because points==0 was taken as
	 * "there is no route").
	 */
	bool bPolledRouteFromLastRun = false;
	/** `route.renderer` as last polled: "mesh", "racing" or "debug". */
	FString PolledRouteRenderer = TEXT("mesh");
	/** Route colour as "#RRGGBB", shared by the mesh band and the debug line. */
	FLinearColor PolledRouteColor = FLinearColor(0.05f, 0.85f, 1.f, 1.f);
	bool bPolledRouteColorKnown = false;
	/** Material asset for the band, "" for the actor's own default. Polled so a
	 *  run can compare materials without a rebuild (see /route/width). */
	FString PolledRouteMaterial;
	bool bRouteRendererIsMesh = true;
	/** The third renderer: `renderer == "racing"` (ARacingLineActor paints). */
	bool bRouteRendererIsRacing = false;
	/**
	 * Previous frame's "this session is a run". The rising edge is a new run and
	 * resets the racing line's pac-man cut; without it a second run starts with
	 * the previous run's progress and the whole band is already eaten.
	 */
	bool bRouteWasRunning = false;
	/** Session id the racing line's progress was last reset for. */
	FString RouteProgressSessionId;
	float PolledRouteWidthOverviewPx = 4.f;
	float PolledRouteWidthFollowPx = 26.f;
	FString PolledRouteWidthMode = TEXT("pixels");
	float PolledRouteWidthLaneRatio = 1.f;
	float PolledRouteLaneWidthCm = 350.f;
	FVector PolledEgoCm = FVector::ZeroVector;
	bool bPolledEgoValid = false;
	TWeakObjectPtr<APawn> CachedLiveEgoPawn;
	int32 ActiveRuntimeCameraMode = 0; // 0=3RD, 1=1ST, 2=BEV, 3=4CH, 4=LiDAR, 5=SEG
	int32 ActiveBevOrient = 0;         // 0=Up, 1=Right, 2=Down, 3=Left
	bool bRunCameraInputLocked = false;
	float DesiredCameraFov = 90.f;
	bool bEvalCameraActive = false;
	bool bHasEvalCamPose = false;
	FVector EvalCamLocCm = FVector::ZeroVector;
	FRotator EvalCamRot = FRotator(-89.5f, 0.f, 0.f);
	FVector EvalRouteCenterCm = FVector::ZeroVector;
	TWeakObjectPtr<AActor> SensorRigActor;
	TWeakObjectPtr<USceneCaptureComponent2D> PipCaptures[4];
	TWeakObjectPtr<USceneCaptureComponent2D> SegCapture;
	TStrongObjectPtr<UTextureRenderTarget2D> PipRenderTargets[4];
	TStrongObjectPtr<UTextureRenderTarget2D> SegRenderTarget;
	TStrongObjectPtr<UTexture2D> SegColorTexture;
	TArray<FColor> SegReadBuffer;
	int32 PipCaptureCursor = 0;
	int32 LastPushedSensorCameraMode = INDEX_NONE;
	int32 LastPushedLidarPointCount = INDEX_NONE;
	int32 LastPushedLidarTotalPoints = INDEX_NONE;
	double LastPipCaptureAt = 0.0;
	double LastSegCaptureAt = 0.0;
	double LastLidarScanAt = 0.0;
	double LastLidarPollAt = 0.0;
	bool bLidarBackendEnabled = false;
	bool bLidarPollInFlight = false;
	TArray<FVector4f> CachedLidarWorldPoints;
	int32 LastLidarPointCount = 0;
	int32 LastLidarTotalPoints = 0;
	/** Geometry length of what the actor holds, for the log line (cm). */
	float RouteHintLengthCm = 0.f;
	double LastRouteHintLogTime = -100.0;
	/** Throttle for the five-second camera/actor diagnostic line. */
	double LastRouteHintDiagTime = -100.0;
};



