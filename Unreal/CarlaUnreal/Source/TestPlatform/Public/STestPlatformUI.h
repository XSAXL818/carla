#pragma once

#include "CoreMinimal.h"
// Complete type on purpose: the two weather cards are held in
// TStrongObjectPtr members below, whose default constructor static_asserts
// that the type derives from UObject.
#include "ConfigPageWidget.h"
#include "TestPlatformApi.h"
#include "TestPlatformBackendStartState.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/DeclarativeSyntaxSupport.h"

class SVerticalBox;
class SWrapBox;
class SUniformGridPanel;
class STextBlock;
class SBox;
class SEditableTextBox;
class SScrollBox;
class SBorder;
struct FSlateBrush;

/**
 * Native configuration UI, laid out like the HTML prototype:
 *
 *   +--------------------------------------------------------------+
 *   | brand   [server][state][backend][sync]        [preset][enter] |  62 px
 *   +---------+--------------------------------------+-------------+
 *   | (1)地图 |  (3)主车路线 chips                  | (5)智驾算法 |
 *   | thumbs  |                                      | (6)运行设置 |
 *   | cards   |      live 3D world (nothing drawn)    | 本次配置    |
 *   |         |  (2)主车类型  (4)天气                 |             |
 *   +---------+--------------------------------------+-------------+
 *   | status hint                                    [enter world]  |
 *   +--------------------------------------------------------------+
 *
 * The middle is intentionally empty: the engine's render shows through.
 */
class STestPlatformUI : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(STestPlatformUI)
	{}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/**
	 * Is the panel on screen at all? While a session runs this is still true: the
	 * panel keeps a minimal state (top bar + run bar) instead of disappearing, so
	 * the run can be stopped from the UI (see MakeRunBar).
	 */
	void SetUIVisible(bool bVisible);
	bool IsUIVisible() const { return bUIVisible; }
	void SetSessionStatus(const FSessionStatus& Status);
	/**
	 * The route hint's two switches, mirrored down from the module (which is what
	 * reads the backend: show_route and route.renderer). The panel only shows them
	 * and posts changes; it never decides on its own, so the config screen, the run
	 * bar and the backend cannot disagree.
	 */
	void SetRouteHintVisible(bool bVisible);
	void MarkRouteHintLocalChange(double GuardSeconds = 1.5);
	void MarkRouteRendererLocalChange(double GuardSeconds = 1.5);
	/**
	 * Which renderer the backend says is painting: "mesh", "racing" or "debug".
	 *
	 * The panel's chip cycles mesh -> racing -> debug -> mesh and posts the next
	 * value; it never decides on its own. The bool setter is kept as the
	 * mesh/debug-only form (racing maps to "not mesh") for callers that predate
	 * the third renderer.
	 */
	void SetRouteRenderer(const FString& Renderer);
	void SetRouteRendererIsMesh(bool bMesh);
	/**
	 * The racing line's width, mirrored down from the module (which polls
	 * `route.racing_width_m` / `route.racing_width_mode`). Shown as an editable
	 * metres field plus a 世界尺寸 / 按车道比例 chip pair; a committed value posts
	 * POST /route/width and the backend stays the authority.
	 */
	void SetRacingLineWidth(float WidthM, const FString& Mode);
	/** "世界尺寸" = racing_width (the metres field decides), "车道比例" = lane_ratio. */
	const FString& GetRacingWidthMode() const { return RacingWidthMode; }
	bool IsRouteHintVisible() const { return bShowRoute; }
	bool IsRouteRendererMesh() const { return RendererValue == TEXT("mesh"); }
	/** The renderer string last shown ("mesh" / "racing" / "debug"). */
	const FString& GetRouteRenderer() const { return RendererValue; }
	/**
	 * Live frame rate for the top bar chip. The module measures it (see
	 * FTestPlatformModule::TickRuntime) and calls this only when the displayed
	 * text changes, so this is a SetText, not a rebuild.
	 *
	 * FrameSeconds is the smoothed wall-clock frame interval in seconds; bVisible
	 * is TestPlatform.Fps != 0 and hides the chip entirely for clean captures.
	 * MaxFpsClamp is the engine's t.MaxFPS (0 or less = uncapped), passed in so the
	 * tooltip can say whether the number is the machine's limit or an imposed one;
	 * the UI does not read the engine itself.
	 */
	void SetFrameRate(float FrameSeconds, bool bVisible, float MaxFpsClamp);
	/**
	 * The session entered or left its running state. Running does **not** hide the
	 * panel any more: it collapses the config area (left/right columns and the
	 * mid-lower cards) and shows the run bar, so the run can be stopped from the
	 * UI instead of only through the HTTP API.
	 */
	void SetSessionRunning(bool bRunning);
	/** A stop request is in flight: the run bar says 停止中… and its buttons are dead. */
	void SetSessionStopping(bool bStopping);
	bool IsRunMode() const { return bRunMode; }
	/**
	 * During a run: re-show the config region (true) or collapse it back (false).
	 * Exactly what the run bar's 「返回配置」 / 「收起配置」 button calls, so the
	 * console command `TestPlatform.RunLayout` can exercise the same layout change
	 * without a click (see the registration in TestPlatformModule.cpp).
	 */
	void SetRunExpanded(bool bExpanded);
	bool IsRunExpanded() const { return bRunExpanded; }
	/**
	 * Is a map load in flight according to the backend? GET /sessions/current
	 * reports state=preview_loading for the whole 30-90 s a load_world blocks the
	 * simulator, which is the window in which GET /health cannot answer honestly.
	 * The backend sets it, so a real answer clears it; a missed poll leaves it
	 * alone (the chip falls back to 未知 while /health is silent anyway).
	 */
	void SetSessionLoadInFlight(bool bInFlight);
	void ReloadCatalog();
	bool IsBackendReady() const;
	/** GET /health is currently answering: the backend process is up. */
	bool IsBackendReachable() const;
	/**
	 * The OS says something is bound to the backend's port: the process is there
	 * and may only be slow. This is the fact /health alone cannot give -- a
	 * request still in flight looks identical whether the process is gone or
	 * merely not answering, so wording derived from the timeout must consult this
	 * before it claims the process is absent.
	 */
	bool IsBackendPortListening() const;
	bool IsLoadingMap() const { return bLoadingMap; }

	/**
	 * Which implementation draws the weather block (TestPlatform.UiImpl):
	 * false = the Slate cards, true = the UMG cards in Content/TestPlatform/UI.
	 * Switching rebuilds that region in place, so both can be compared in one
	 * session; a missing WBP asset falls back to Slate and says so in the log.
	 */
	void SetWeatherUiImpl(bool bUmg);
	bool UsesUmgWeather() const { return bUseUmgWeather; }
	/**
	 * Drops every UObject this panel holds strongly whose outer belongs to a
	 * world or a game instance (the UMG weather cards). Called when a PIE
	 * session ends: a TStrongObjectPtr outlives the world, so a card created
	 * with that world as its outer would keep it -- and its game instance --
	 * from being collected, and the editor asserts on exactly that.
	 */
	void ReleaseWorldObjects();
	/**
	 * Select a weather preset exactly as clicking its chip does: a named preset
	 * drops the custom block, 自定义 seeds the schema defaults, and a live
	 * session gets the choice posted. Exposed so the console command
	 * TestPlatform.SelectWeather can exercise the same path without a click.
	 */
	void SelectWeather(const FString& WeatherId);
	/**
	 * A preset to select as soon as the catalog is there (-TestPlatformWeather=).
	 * Unattended evidence runs cannot click, and the console cannot reach a
	 * 0.5 fps -game window, so the launch line is the only way into that state.
	 */
	void SetStartupWeather(const FString& WeatherId);

	FPlatformSelection& Selection() { return Config; }

	/** True when the backend is reachable, catalog is loaded, and initial Town10HD preview is ready. */
	bool IsInitialPreviewReady() const
	{
		return bInitialMapLoaded && Session.bValid && Session.State == TEXT("preview");
	}
	/** True when the backend startup gate has entered its red failure state. */
	bool IsBackendGateFailed() const { return bGateFailed; }
	/** Live status line shown on the startup readiness barrier while waiting for handshake. */
	FString GetStartupBarrierSubtitle() const
	{
		if (!Api.IsValid() || !IsBackendReachable())
		{
			return TEXT("场景已就绪，正在等待仿真后端启动与握手…");
		}
		if (!Api->IsReady())
		{
			return TEXT("后端已连接，正在同步地图与车辆目录…");
		}
		if (!Api->IsCarlaConnected())
		{
			return TEXT("后端已连接，正在建立 CARLA RPC 通道…");
		}
		return TEXT("正在附着当前世界、生成主车与计算俯视镜头…");
	}

	/** Overview camera control, bound by the module to the camera rig. */
	TFunction<void(FVector2D)> OnPan;
	TFunction<void(float)> OnZoom;
	TFunction<void()> OnResetView;
	/** Called when the vehicle customizer enters/exits 360° ego orbit mode. */
	TFunction<void(bool /*bInspecting*/)> OnVehicleInspectMode;
	/** Runtime camera switch from the HUD: 0=Follow, 1=Overview, 2=Orbit. */
	TFunction<void(int32 /*CameraMode*/)> OnRuntimeCameraMode;
	TFunction<void(int32 /*OrientIndex*/)> OnBevOrientChanged;
	/**
	 * Called just before the panel asks the backend to load this map
	 * (POST /sessions/.../preview_map, i.e. client.load_world). The module uses
	 * it to tell the backend's own preview load from a stray load_world when the
	 * map gate decides whether an entry run keeps its panel.
	 */
	TFunction<void(const FString& /*MapId*/)> OnPreviewRequest;
	/**
	 * The request above failed: no load of that map is coming, so the module
	 * must drop it as the expected preview (see FTestPlatformModule::ClearExpectedPreview).
	 */
	TFunction<void()> OnPreviewFailed;
	/**
	 * The backend answered the preview request. The answer names the session
	 * the request created (POST /sessions/preview_map destroys the old session
	 * and creates the new one inside the same request, and reports the new
	 * one), and that id is the only thing that tells an error of *this* request
	 * from the late error of the session it replaced -- see
	 * FTestPlatformModule::PreviewSessionId.
	 */
	TFunction<void(const FSessionStatus& /*Status*/)> OnPreviewSessionAck;
	/**
	 * Starts the Python backend on the user's explicit request (the gate's
	 * 「重试」 / 「手动启动」 buttons). Bound by the module to the same launch path
	 * the automatic start uses. Returns false and fills OutError when the launch
	 * cannot even be requested; success means "the request was issued", not
	 * "python is up" — the panel then waits for /health and the catalog.
	 */
	TFunction<bool(FString& /*OutError*/)> OnStartBackend;
	/**
	 * Is the unattended backend start switched on? Two switches gate it (the
	 * project setting UTestPlatformSettings::BackendAutoStart and the cvar
	 * TestPlatform.BackendAutoStart) and the module owns both, so the gate asks
	 * instead of reading them itself: with it off the gate still opens, but it
	 * waits for a backend the user starts by hand instead of launching one.
	 */
	TFunction<bool()> IsBackendAutoStartEnabled;
	/**
	 * Where the backend's own output goes, for the gate's 「日志位置」 line. The
	 * backend prints to the terminal window the launcher opens and writes no log
	 * file, so this is a sentence (window title + backend directory + the command
	 * to run by hand), not a path the panel could hand to Explorer.
	 */
	TFunction<FString()> GetBackendLogLocation;
	/**
	 * True when the runtime UE world is still on an entry map (e.g. L_HoloConfigUi
	 * or L_Entry). Used by startup default-map reconciliation so a stale backend
	 * session from a previous UE run never stops Town10HD from loading.
	 */
	TFunction<bool()> IsOnEntryMap;
	/**
	 * Asynchronously preloads the target CARLA map package via LoadPackageAsync
	 * before issuing POST /sessions/preview_map. Keeps UI 60 FPS responsive
	 * during disk I/O and allows instant cancellation if the user picks another map.
	 */
	TFunction<void(const FString& /*MapId*/, TFunction<void(bool)> /*OnDone*/)> OnPreloadMapAsync;
	/** Current async map preload progress in [0..1]. */
	TFunction<float()> GetMapPreloadProgress;
	/**
	 * The 3D area the operator can actually SEE, in normalized screen space, plus
	 * the viewport it was measured in.
	 *
	 * The map overview camera is chosen by the backend from the route's bounding
	 * box, and it used to be centred on the *screen* -- which on the
	 * configuration screen is 60 % opaque vehicle cards. The route was therefore
	 * drawn, complete and correct, underneath the card and the operator saw an
	 * empty map (round 13: 676 m render showed a continuous cyan loop with
	 * arrows; the same frame with the panel up showed nothing).
	 *
	 * The panel is the only party that knows where its opaque cards are, so it
	 * reports the one rectangle it owns that is *not* covered: the SViewportCatcher
	 * slot (the middle column's FillHeight row, between the route chips and the
	 * legend). This is measurement, not layout: no card moves, no size changes.
	 * The module forwards it to POST /route/view_rect and the backend frames the
	 * route inside it.
	 *
	 * Rect is (X, Y, W, H) normalized 0..1, origin top-left; ViewportPx is the
	 * measured size in slate units, which the backend needs because the fit is
	 * computed in pixels (a normalized width alone does not say how many pixels
	 * it is).
	 */
	TFunction<void(const FVector4& /*Rect*/, const FVector2D& /*ViewportPx*/)> OnViewRectChanged;

	/**
	 * The holographic cockpit's host drives this panel headless: it calls the
	 * private actions below (map load, session start, the parameter setters)
	 * and reads the private state the cockpit prints. It adds no member and
	 * changes no layout -- the exception buys one implementation of "load this
	 * map" instead of a second one written against the same HTTP API. See
	 * TestPlatformHoloHost.h.
	 */
	friend class FTestPlatformHoloHost;

private:
	// ---- construction
	TSharedRef<SWidget> MakeTopBar();
	TSharedRef<SWidget> MakeLeftColumn();
	TSharedRef<SWidget> MakeRightColumn();
	TSharedRef<SWidget> MakeCenterOverlays();
	TSharedRef<SWidget> MakeBottomBar();
	/**
	 * The compact bar that replaces the config screen while a session runs.
	 *
	 * It carries the only two run-time verbs, and they are deliberately distinct:
	 * 「返回配置」 re-shows the full panel and keeps the session running, while
	 * 「停止」 stops the session. Before this bar existed the panel
	 * collapsed as a whole (the 停止 button went with it), and the one reachable
	 * button was labelled 「运行中 · 返回配置」 while it actually destroyed the
	 * session -- a data-loss trap that only looked harmless because the panel was
	 * unreachable at the time.
	 */
	TSharedRef<SWidget> MakeRunBar();
	/** 运行中 · 配置已锁定 — shown with the full panel while a session runs. */
	TSharedRef<SWidget> MakeRunLockHint();
	TSharedRef<SWidget> MakeLoadingOverlay();
	TSharedRef<SWidget> MakeViewportCatcher();
	/**
	 * The gate the config page hides behind.
	 *
	 * Every list on the config page comes from the backend's catalog (maps,
	 * routes, vehicles, algorithms), so a config page shown before the catalog is
	 * there is a page full of wrong information — empty lists that look like an
	 * empty project. The gate replaces the whole config area (top bar excepted,
	 * it carries fps and the health chip, which is what you look at when things
	 * are broken) from the first frame until /health answers *and* the catalog is
	 * loaded, and it starts the backend itself instead of waiting to be asked.
	 */
	TSharedRef<SWidget> MakeBackendGate();

	/** EVisibility for a region of the panel, in the three layouts it has. */
	EVisibility ConfigVisibility() const;
	EVisibility RunBarVisibility() const;
	/** 运行中 · 配置已锁定 while the full panel is shown during a run. */
	EVisibility RunLockHintVisibility() const;
	/**
	 * The bottom bar is the config screen's footer and collapses during a run: the
	 * run bar already carries the status line and both run-time verbs, so leaving
	 * this bar up printed the stop verb and 「运行中 · …」 twice in two formats.
	 */
	EVisibility BottomBarVisibility() const;
	/** True while the config controls must be read-only (session running). */
	bool IsConfigLocked() const { return bRunMode; }

	/** 「停止」: first click arms a 3 s confirmation, the second stops. */
	void OnStopClicked();
	void TickStopConfirm();
	FText StopLabel() const;
	FText ReturnLabel() const;
	/** 运行中 · <speed> km/h · <mm:ss> · <n> 事件 — from FSessionStatus, no new data. */
	FString RunStatusLine() const;

	TSharedRef<SWidget> NumberedTitle(const FString& Number, const FString& Title,
		const FString& Aside = FString());
	TSharedRef<SWidget> Card(TSharedRef<SWidget> Body);
	TSharedRef<SWidget> Chip(const FString& Text, bool bSelected, TFunction<void()> OnClicked,
		const FString& Tooltip = FString());
	TSharedRef<SWidget> MapCard(const FMapInfo& Map, bool bSelected, TFunction<void()> OnClicked);
	TSharedRef<SWidget> VehicleCard(const FVehicleInfo& Vehicle, bool bSelected,
		TFunction<void()> OnClicked);
	/**
	 * One algorithm parameter, rendered from its schema entry alone. Dispatches
	 * on FAlgoParam::Type: enum -> chip row, number -> slider (or a numeric row
	 * when the schema declared no range), bool -> checkbox row, anything else ->
	 * read-only row plus one log line. No parameter key is special-cased here,
	 * so a new algorithm or parameter needs no C++ change.
	 */
	TSharedRef<SWidget> AlgoParamRow(const FAlgoParam& Param);
	TSharedRef<SWidget> EnumParamRow(const FAlgoParam& Param);
	TSharedRef<SWidget> NumberParamRow(const FAlgoParam& Param);
	TSharedRef<SWidget> BoolParamRow(const FAlgoParam& Param);
	TSharedRef<SWidget> UnknownParamRow(const FAlgoParam& Param);
	/** The value the row shows and the config will carry: the user's if they
	 *  touched it, the schema default otherwise. */
	FAlgoParamValue ResolvedParam(const FAlgoParam& Param) const;
	void SetParamNumber(const FAlgoParam& Param, float Value);
	void SetParamBool(const FAlgoParam& Param, bool bValue);
	void SetParamString(const FAlgoParam& Param, const FString& Value);
	/**
	 * Keep the stored values in step with the selected algorithm's schema:
	 * values whose key the new schema still declares are kept, the rest are
	 * dropped (and logged), so switching algorithms cannot send a stale key.
	 */
	void SyncAlgoParamsToSchema();
	TSharedRef<SWidget> KV(const FString& Key, const FString& Value);

	// ---- data
	void RebuildAll();
	void RebuildMapRows();
	void RebuildRouteChips();
	void RebuildVehicles();
	void RebuildWeather();
	void RebuildAgent();
	void RebuildRunSettings();
	void RebuildSummary();

	// ---- custom weather (schema-driven, see FWeatherParam) ------------------
	/**
	 * The synthetic "custom" preset: a 7th chip after the six named presets and,
	 * while it is selected, a block of sliders -- one per knob the backend's
	 * /weather answer declares. Nothing here names a knob or a range, so the
	 * panel follows `catalog.WEATHER_CUSTOM_KEYS` on the next catalog load.
	 */
	/** The catalog's id for it, or "custom" before /weather has answered. */
	FString CustomWeatherId() const;
	/** Its display name ("自定义"), never a named preset while it is selected. */
	FString CustomWeatherName() const;
	bool IsCustomWeatherSelected() const;
	/** Seed every declared knob with its ClearNoon default when none is stored. */
	void EnsureCustomWeatherDefaults();
	/** The value a slider shows: the stored one, or the schema's default. */
	float CustomWeatherValue(const FWeatherParam& Param) const;
	/** Store a dragged value. Only the readout moves; nothing is posted here. */
	void SetCustomWeatherValue(const FWeatherParam& Param, float Value);
	/**
	 * Post the block the sliders currently describe. Called on mouse release
	 * (SSlider::OnMouseCaptureEnd) and by 恢复默认 -- never per drag step, because
	 * every request costs a CARLA RPC round trip. Without a session the values
	 * stay in Config and travel with the next CreateSession instead.
	 */
	void CommitCustomWeather();
	void ResetCustomWeatherParams();
	/** The card under the ego/weather row; empty unless custom is selected. */
	TSharedRef<SWidget> MakeWeatherCustomCard();
	/**
	 * The presets card for the current implementation: the Slate Card() with its
	 * chip wrap box, or the UMG widget when TestPlatform.UiImpl is 1.
	 */
	TSharedRef<SWidget> MakeWeatherPresetRegion();
	/**
	 * Create (once) the UMG card of the given class and hand back its Slate
	 * widget. Returns null when the asset or the game world is not there, which
	 * is what keeps a missing WBP from leaving the panel without a weather card.
	 */
	TSharedPtr<SWidget> EnsureWeatherWidget(TStrongObjectPtr<class UConfigPageWidget>& Slot,
		const TCHAR* ClassPath);
	/** A slider moved: store the value for this schema key, post nothing yet. */
	void SetCustomWeatherValueByKey(const FString& Key, float Value);
	TSharedRef<SWidget> CustomWeatherParamRow(const FWeatherParam& Param);
	void UpdateChrome();
	/**
	 * Write 运行设置 -> 时间步长 from the clock the backend reports
	 * (Session.FixedDelta when the session is active and synchronous, 「—」
	 * otherwise). Called from UpdateChrome, so the row follows the same refresh
	 * cadence as the top-bar chips instead of freezing a build-time constant.
	 */
	void UpdateTimestepText();
	EActiveTimerReturnType TickRefresh(double Time, float DeltaTime);

	// ---- backend gate (the config page hides behind it, see MakeBackendGate)
	/** Occupies the config area while the backend cannot serve a catalog. */
	EVisibility GateVisibility() const;
	/** The three-verb row: 重试 / 手动启动 / 日志位置. */
	EVisibility GateActionsVisibility() const;
	/** The verdict line (red) while the gate is in the failure state. */
	EVisibility GateVerdictVisibility() const;
	/** The 「上次：…」 line: the last diagnostic outlives the failure it came from. */
	EVisibility GateLastErrorVisibility() const;
	EVisibility GateLogVisibility() const;
	FText GateTitle() const;
	/** 阶段 + 已等待秒数, e.g. `正在启动后端进程… 3.2 s`. */
	FText GateProgress() const;
	FText GateHint() const;
	/** The verdict: which failure the current facts add up to, and why. */
	FText GateVerdict() const;
	FString GateLogText() const;
	bool IsGateStartEnabled() const;
	/** 重试: re-arm the deadline and act on the state we are in. */
	void OnGateRetryClicked();
	/** 手动启动: ask for a launch now and show where its output goes. */
	void OnGateManualClicked();
	void RequestBackendStart();
	/** Both switches of the unattended start, as the module reports them. */
	bool BackendAutoStartEnabled() const;

	/** True while a load_world is in flight: the /health probe cannot tell then. */
	bool IsCarlaProbeBlocked() const { return bLoadingMap || bSessionLoadInFlight; }
	/**
	 * Keep the probe window and the chip in step when it opens or closes: on
	 * open, drop the last /health verdict; on close, ask again immediately (and
	 * force a re-probe), instead of leaving whatever the blocked window produced.
	 */
	void SyncCarlaProbeWindow();

	// ---- behaviour
	void OnSelectMap(const FString& MapId);
	/** The bottom-bar / top-bar primary button: enter the world, or return to config. */
	void OnPrimaryClicked();
	void BeginLoadAndStart();
	void LoadSelectedMap(TFunction<void(bool)> Done);
	void BeginBackendPreviewMap(TFunction<void(bool)> Done);
	/**
	 * Finish a load the click is waiting on. POST /sessions/preview_map answers
	 * while the world load is still running in the backend (`preview_loading`),
	 * so the click completes only when a poll reports the world is there --
	 * see the defer branch in LoadSelectedMap.
	 */
	void CompletePendingLoad(const FSessionStatus& Status, bool bOk, const FString& Error);
	void StartSessionNow();
	void StopSessionNow();
	void SetStatus(const FString& Text, bool bWarn = false);

	const FSlateBrush* Thumb(const FString& Url, const FVector2D& DrawSize);
	void FetchThumb(const FString& Key, const FVector2D& DrawSize);

	FString StateText(const FString& State) const;
	FLinearColor StateColor() const;
	FString PresetLabel(const FMapPreset& Preset) const;

private:
	TSharedPtr<FTestPlatformApi> Api;
	FPlatformSelection Config;
	FSessionStatus Session;

	TSharedPtr<SVerticalBox> MapRowsBox;
	TSharedPtr<SVerticalBox> RouteChipsBox;
	TSharedPtr<SWrapBox> VehicleGrid;
	TSharedPtr<SWrapBox> WeatherGrid;
	/**
	 * Row 5's weather slot. It holds whichever presets card the current
	 * implementation builds, so TestPlatform.UiImpl can swap the two without
	 * rebuilding the column.
	 */
	TSharedPtr<SBox> WeatherPresetsHost;
	/** The UMG cards (phase B). Alive only while TestPlatform.UiImpl is 1. */
	TStrongObjectPtr<class UConfigPageWidget> WeatherPresetsWidget;
	TStrongObjectPtr<class UConfigPageWidget> WeatherCustomWidget;
	/** TestPlatform.UiImpl: false = Slate (default), true = the UMG cards. */
	bool bUseUmgWeather = false;
	/** -TestPlatformWeather=, consumed once by RebuildAll. */
	FString StartupWeatherId;
	/**
	 * The custom-weather slider block, built by RebuildWeather from the catalog's
	 * custom schema. Its slot is always present and collapses itself unless the
	 * custom chip is the selected one, so the six presets keep their exact layout.
	 */
	TSharedPtr<SVerticalBox> WeatherCustomBox;
	TSharedPtr<SVerticalBox> AgentBox;
	TSharedPtr<SVerticalBox> RunBox;
	TSharedPtr<SVerticalBox> SummaryBox;
	TSharedPtr<STextBlock> StatusText;
	TSharedPtr<STextBlock> SessionChipText;
	TSharedPtr<STextBlock> ServerChipText;
	/** the square in front of ServerChipText; painted from the same /health state */
	TSharedPtr<SBorder> ServerDot;
	/** 同步模式 chip: the clock the backend reports, never a constant */
	TSharedPtr<STextBlock> SyncChipText;
	/**
	 * Tick-liveness chip (health), distinct from 服务器 (is the RPC endpoint
	 * reachable?) and from the fps chip (how fast does this process render?).
	 * The button exists only so the retained interruption trace can be cleared
	 * by clicking it; see FTestPlatformApi::RecordTickInterruption().
	 */
	TSharedPtr<STextBlock> HealthChipText;
	TSharedPtr<SButton> HealthChipButton;
	/**
	 * 运行设置 -> 时间步长 的读数 ("0.10 s · 10 Hz"). It is a live value the
	 * backend reports, so it is assigned once in RebuildRunSettings and then
	 * kept in step by UpdateTimestepText: assigning a constant here (0.05 s ·
	 * 20 Hz) printed a number that was only true for the one default delta.
	 */
	TSharedPtr<STextBlock> TimestepText;
	/**
	 * <n> fps chip, right of the sync chip. The top bar is the only part of the
	 * panel that is visible in every layout (config, run, expanded), which is why
	 * the readout lives there. Its text is set by SetFrameRate, never rebuilt.
	 */
	TSharedPtr<STextBlock> FpsChipText;
	/** the whole chip (border included) so TestPlatform.Fps 0 can hide it */
	TSharedPtr<SBox> FpsChipBox;
	TSharedPtr<SBox> LoadingBox;
	TSharedPtr<STextBlock> LoadingText;
	TSharedPtr<SEditableTextBox> SearchBox;
	TSharedPtr<STextBlock> PrimaryTopLabel;
	TSharedPtr<STextBlock> PrimaryBottomLabel;
	/** the run bar's live line: 运行中 · <speed> km/h · <mm:ss> · <n> 事件 */
	TSharedPtr<STextBlock> RunBarText;
	/** Run bar's two route switches (path hint on/off, geometry vs debug line). */
	TSharedPtr<STextBlock> RunRouteHintLabel;
	TSharedPtr<STextBlock> RunRendererLabel;
	/** the run bar's 停止 label (turns into 确认停止？ while armed) */
	TSharedPtr<STextBlock> StopLabelText;
	/** the run bar's 返回配置 label (turns into 收起配置 once the panel is back) */
	TSharedPtr<STextBlock> ReturnLabelText;
	TSharedPtr<STextBlock> MapChipText;
	TSharedPtr<STextBlock> WeatherChipText;
	TSharedPtr<STextBlock> CaptionText;

	TMap<FString, TSharedPtr<FSlateBrush>> ThumbCache;
	/** Schema types this build has no control for: logged once each, never per frame. */
	TSet<FString> UnknownParamTypesLogged;
	/** Rooted so GC cannot free a texture the brush still paints (crash in SImage). */
	TArray<TStrongObjectPtr<class UTexture2D>> ThumbTextures;
	TSet<FString> ThumbPending;

	FString SessionId;
	FString SessionMapId;
	FString SearchFilter;
	FString StatusDetail;
	bool bUIVisible = true;
	bool bBusy = false;
	bool bLoadingMap = false;
	/** Catalog revision the lists were last built from (see TickRefresh). */
	uint64 LastCatalogRevision = 0;
	bool bLastBackendReady = false;
	/** last chrome state pushed to the top bar: did /health answer? */
	bool bLastBackendReachable = false;
	/** last chrome state pushed to the top bar: CARLA's connection is live */
	bool bLastCarlaConnected = false;
	bool bLastCarlaKnown = false;
	/** last endpoint printed in the chip, so a moved backend still repaints */
	bool bLastCarlaEndpointKnown = false;
	int32 LastCarlaPort = 0;
	/**
	 * Last clock the 时间步长 row was painted with. The polled session can change
	 * its fixed delta / sync mode / activity without moving any of the backend
	 * or CARLA flags above, so these three are inputs of the repaint gate too
	 * (see TickRefresh) — otherwise the row would keep the old number.
	 */
	bool bLastSyncMode = false;
	float LastFixedDelta = 0.f;
	bool bLastSessionActive = false;
	/**
	 * The backend says a map load is in flight (preview_loading). Together with
	 * bLoadingMap it closes the window in which /health cannot be believed.
	 */
	bool bSessionLoadInFlight = false;
	/** value of IsCarlaProbeBlocked() the chip was last painted with */
	bool bProbeBlocked = false;
	/** seconds since the last GET /health poll (see TickRefresh) */
	double LastHealthPollAt = 0.0;
	/**
	 * FPlatformTime::Seconds() of the previous TickRefresh. TickRefresh runs on
	 * the game thread, so the gap between two calls is the one freeze this panel
	 * can witness from inside (it cannot paint during the freeze itself). Any gap
	 * >= TickInterruptionMinSeconds is a candidate, session or not; a gap inside
	 * a map-load window is the load, and a gap followed by a backend that no
	 * longer answers is an outage -- see TickRefresh.
	 */
	double LastTickRefreshAt = 0.0;
	/**
	 * The window a game-thread freeze belongs to a map load, not to a stall:
	 * [LoadBlockFrom, LoadBlockTo]. A load_world blocks this very game thread by
	 * design (30-90 s on the HD maps), so without this every entry into the
	 * world would leave a "tick 中断" trace behind. LoadBlockTo == 0 means the
	 * load is still in flight. This window only covers loads a panel click
	 * started; SessionLoadInFlight is the backend's own answer (below).
	 */
	double LoadBlockFrom = 0.0;
	double LoadBlockTo = 0.0;
	/**
	 * The backend-declared load window: [SessionLoadInFlightFrom,
	 * SessionLoadInFlightTo]. A preview_map issued by anything else (a script,
	 * another screen) blocks this same thread, and bSessionLoadInFlight is
	 * where the polled session says so; SessionLoadInFlightTo == 0 means the
	 * load is still in flight.
	 */
	double SessionLoadInFlightFrom = 0.0;
	double SessionLoadInFlightTo = 0.0;
	/**
	 * A real game-thread gap whose cause is not decidable yet. The gap is
	 * measured at its end, but whether the backend was up *across* it can only
	 * be told by a /health answer produced after the gap -- a dead backend
	 * blocks this same thread through CARLA's sync-cue grace, and the last
	 * answer predates the freeze. TickRefresh forces a probe at gap end, then
	 * decides once a fresh answer arrives (or after the timeout).
	 */
	bool bPendingGap = false;
	double PendingGapSeconds = 0.0;
	double PendingGapEndedAt = 0.0;
	uint64 PendingGapAnswerSerial = 0;
	FString PendingGapContext;
	/** The carla session id the gap started with; a different one means a load. */
	FString PendingGapSessionId;
	/**
	 * Earliest time a "freeze" verdict may be taken. A load started outside the
	 * panel shows up as a *new session id*, and that id only becomes visible once
	 * a poll answers -- the session poll is not gated by the load window, but it
	 * still takes seconds. Deciding on the first post-gap /health answer would
	 * therefore verdict a load as a freeze; the settle window lets the session
	 * identity land first.
	 */
	double PendingGapSettleUntil = 0.0;
	static constexpr double PendingGapSettleSeconds = 8.0;
	/**
	 * The carla session the panel last saw *before* the gap, captured at the end
	 * of every ordinary tick. A backend-initiated map load (a script posting
	 * preview_map) cannot be observed by a poll, because the load holds the game
	 * thread; but it creates a new session, so the first answer after the gap
	 * names a different id -- that is how the load is recognised. The baseline is
	 * kept from before the freeze rather than read at gap end, because a request
	 * that was already in flight when the load started can be delivered after it.
	 */
	FString GapSessionIdBaseline;
	/** GetJson uses a 12 s request timeout; 20 s is enough to hear back. */
	static constexpr double PendingGapAnswerTimeoutSeconds = 20.0;
	/** repaint gate inputs for the health chip (see TickRefresh) */
	bool bLastBackendAnswerKnown = false;
	bool bLastTickStalled = false;
	bool bLastHasTickTrace = false;
	uint64 LastTickTraceRevision = 0;
	/**
	 * Whether a session was running at the previous TickRefresh. It is context
	 * for the freeze decision, not a precondition: after a long suspension the
	 * backend may already have moved the session to error/stopped, and the
	 * first poll after resume can land before the gap is measured -- the value
	 * from *before* the freeze is what the log reports.
	 */
	bool bLastSessionWasRunning = false;
	/** no gap shorter than this is called an interruption (matches the backend's STALL_MIN_S) */
	static constexpr double TickInterruptionMinSeconds = 5.0;
	/**
	 * Panel lifetime and backend-adoption bookkeeping. A backend that appears
	 * after Construct is adopted by re-issuing LoadCatalog() while /health
	 * answers, spaced out and never overlapping an in-flight attempt.
	 */
	double ConstructedAt = 0.0;
	double LastCatalogAttemptAt = 0.0;
	bool bLoggedBackendAnswer = false;
	/** an explicit launch request is in flight (the gate shows 启动中…) */
	bool bBackendStartPending = false;
	/**
	 * The gate is in its failure state. Separate from bBackendStartPending
	 * because the two end at different moments: waiting ends when the window
	 * closes, but the failure is only real until the backend can serve the
	 * catalog — a slow start that lands one poll after the deadline must still
	 * lift the gate (see TestPlatformBackendStartState.h).
	 */
	bool bGateFailed = false;
	/**
	 * The backend process is gone right now: nothing is bound to its port and
	 * nothing answers (see FTestPlatformApi::RefreshBackendPortState). Kept
	 * apart from bGateFailed because it is a *diagnosis*, not a failure: the
	 * gate says 「后端进程已退出」 while it waits, and only the deadline turns
	 * that into the red state.
	 */
	bool bGateProcessGone = false;
	/** the port was closed at the previous tick: edge detection for the log */
	bool bLastBackendPortClosed = false;
	/** the gate is on screen right now: edge-detects an episode opening. */
	bool bGateUp = false;
	/** this gate episode already asked the module to start the backend. */
	bool bGateLaunchIssued = false;
	/** 「日志位置」 was pressed: show where the backend's output goes. */
	bool bShowGateLog = false;
	/** FPlatformTime::Seconds() the current gate episode started waiting at. */
	double GateOpenedAt = 0.0;
	/** phase the gate is waiting in, from the state machine, for GateProgress(). */
	TestPlatformBackendStart::EPhase GatePhase = TestPlatformBackendStart::EPhase::None;
	/**
	 * How long the gate waits for /health + the catalog before going red. A cold
	 * launch is Windows Terminal + pwsh + the interpreter + fastapi imports +
	 * one CARLA probe, which does not fit in 20 s on a loaded machine; the
	 * message text reads this constant so the number can never drift from the
	 * behaviour.
	 */
	static constexpr double BackendStartTimeoutSeconds = 45.0;
	/**
	 * The last backend-start diagnostic, kept after it stops being true: it is
	 * what 「上次：」 prints when a backend that worked drops later, and the gate
	 * must not forget why it was red the first time.
	 *
	 * While the gate is red the verdict is re-derived from the current facts
	 * every frame (see GateVerdict); this string must never be replayed as the
	 * verdict, because a text captured when the gate went red keeps asserting
	 * the port state of that instant (a backend killed afterwards kept reading
	 * 「端口仍在监听」 for the rest of the episode).
	 */
	FString BackendStartError;
	/**
	 * True when BackendStartError is the launcher's own refusal (no pwsh, no
	 * backend root, the terminal window could not open) rather than a captured
	 * timeout verdict. A refused launch is a fact about the *action* that is
	 * still true while the gate is red and no port is listening, so it wins
	 * over the generic 「后端进程已退出」. Every other stored text is history.
	 */
	bool bBackendStartRefused = false;
	bool bWarnStatus = false;
	FString QueuedMapId;
	/**
	 * The load a click is waiting on. Non-empty means the backend accepted the
	 * preview request and is loading the world (state preview_loading); the
	 * click's completion runs when a poll confirms `preview` for this id, or
	 * fails with the backend's own error. The busy flags stay set meanwhile, so
	 * no second click can push parameters into a loading session.
	 */
	FString PendingLoadSessionId;
	FString PendingLoadMapId;
	TFunction<void(bool)> PendingLoadDone;
	bool IsDraggingView = false;
	bool bShowRoute = true;
	double RouteHintGuardUntil = 0.0;
	double RouteRendererGuardUntil = 0.0;
	/**
	 * Which renderer the backend says is painting. Three values, mirroring
	 * /route/width's `renderer`: "mesh" = ARouteHintActor, "racing" =
	 * ARacingLineActor (the T-008 material), "debug" = the original
	 * world.debug.draw_line overlay. Shown as a chip trio next to the hint switch.
	 */
	FString RendererValue = TEXT("mesh");
	/**
	 * 赛车线宽度: the world width in metres the operator set (0.5..20) and which
	 * formula decides it. "racing_width" = the metres are authoritative (the
	 * product rule: the user asked for 3.5 m); "lane_ratio" = ratio * lane width,
	 * opt-in. Both are backend fields, mirrored here and posted on change.
	 */
	float RacingWidthM = 3.5f;
	FString RacingWidthMode = TEXT("racing_width");
	/** The editable box, so a poll can update the text without rebuilding it. */
	TSharedPtr<class SEditableTextBox> RacingWidthBox;
	/** Push the current metres/mode to POST /route/width and refresh the chips. */
	void ApplyRacingWidth();
	/** turntable frames rendered by tools/render_vehicle_turntable.py */
	static constexpr int32 SpinFrames = 16;
	double LoadStartedAt = 0.0;
	/**
	 * Last time the backend was *heard* saying the pending load is still in
	 * flight. The waiting click is abandoned 300 s after this goes quiet, not
	 * 300 s after it started: a cold map load in this project legitimately runs
	 * for minutes (it competes with DDC/shader work and the backend keeps
	 * reporting preview_loading the whole time), and a wall-clock deadline would
	 * report "load failed" for a load that is simply still streaming.
	 */
	double LastPendingLoadContactAt = 0.0;

	// ---- startup default map reconciliation (Town10HD) ----
	/** True once this run has loaded an initial map preview (or the user picked a map). */
	bool bInitialMapLoaded = false;
	/** True while LoadPackageAsync is warming the target map package on the async loading thread. */
	bool bPreloadingMap = false;
	/** Map id currently being preloaded asynchronously. */
	FString PreloadingMapId;
	/** Monotonic serial for LoadSelectedMap so clicking a new map cancels any in-flight preload. */
	uint64 LoadMapRequestSerial = 0;
	/** Bounded automatic retry counter for initial Town10HD load after startup. */
	int32 InitialAutoLoadAttempts = 0;
	/** Timestamp (FPlatformTime::Seconds) of the last automatic initial map load attempt. */
	double LastInitialAutoLoadAt = 0.0;
	static constexpr int32 MaxInitialAutoLoadAttempts = 3;
	static constexpr double InitialAutoLoadRetrySeconds = 4.0;

	// ---- run mode (the minimal visible state a running session keeps) ----
	/** A session is running: config is collapsed (or read-only when re-shown). */
	bool bRunMode = false;
	/** A stop request is in flight (the backend answered 停止中… not yet). */
	bool bStopping = false;
	/** 「返回配置」 was pressed: the full panel is shown again, still read-only. */
	bool bRunExpanded = false;
	/** 「停止」 armed its confirmation; the same button turns into 确认停止？ */
	bool bStopArmed = false;
	/** FPlatformTime::Seconds() when the confirmation was armed (3 s window). */
	double StopArmedAt = 0.0;
	/** Stop confirmation window, in seconds: no modal, the button is its own dialog. */
	static constexpr double StopConfirmSeconds = 3.0;

	// ---- the free 3D rect the overview camera must frame the route in --------
	/**
	 * The catcher re-measured itself (it is the middle column's FillHeight row,
	 * i.e. the free 3D area). Normalizes it and publishes it if it changed.
	 *
	 * Nothing in the layout depends on this: no card moves, no size changes.
	 * The measurement is of the layout that already exists.
	 */
	void OnCatcherGeometry(const FVector2D& AbsolutePosition, const FVector2D& LocalSize);
	/** The panel is collapsed (a run is live): the whole screen is free. */
	void ReportFullViewRect();
	/**
	 * Send ``Rect`` (normalized 0..1, origin top-left) to the module, if it
	 * differs from the last one sent by more than {@link ViewRectEpsilon}.
	 *
	 * The threshold exists because the catcher re-measures whenever a chip label
	 * changes width; posting each of those would be a request per frame for a
	 * sub-pixel difference.
	 */
	void PublishViewRect(const FVector4& Rect, const FVector2D& ViewportSize);
	/**
	 * The viewport a normalized rect is relative to: the panel's own local size.
	 * The catcher's absolute coordinates and this are the same space, so the
	 * normalization cannot mix two.
	 */
	bool GetViewportSize(FVector2D& OutSize) const;
	/** The panel's cached geometry, or nullptr before its first layout pass. */
	const FGeometry* GetCachedGeometry_Maybe() const;
	/**
	 * The size of the space the catcher's absolute coordinates live in (the
	 * panel's own absolute size), used as the denominator of the normalized
	 * rect. Kept apart from {@link GetViewportSize} on purpose: that one is in
	 * real pixels because the backend's focal length is, and this one is in the
	 * Slate units the measurement was taken in. The two differ by the Slate
	 * scale (2035 vs 1920 slate units at the project's screen percentage).
	 */
	FVector2D GetCatcherSpaceSize() const;
	/** The last rect the module was told about; (0,0,1,1) until the first report. */
	FVector4 LastViewRect = FVector4(0.f, 0.f, 1.f, 1.f);
	/** Has anything been reported at all? The first measurement always is. */
	bool bViewRectReported = false;
	/** Viewport size the current LastViewRect was measured in, in slate units. */
	FVector2D LastViewRectViewport = FVector2D::ZeroVector;
	/**
	 * The last rect the *catcher* measured (unlike LastViewRect, which is
	 * whatever was last published, including the run's whole screen). Leaving a
	 * run republishes this: the catcher comes back at exactly the size it left
	 * at, so waiting for a new measurement would wait forever.
	 */
	FVector4 CachedCatcherRect = FVector4(0.f, 0.f, 0.f, 0.f);
	FVector2D CachedCatcherViewport = FVector2D::ZeroVector;
	bool bHasCatcherRect = false;
	/** Ignore changes smaller than this (fraction of the screen, per axis). */
	static constexpr float ViewRectEpsilon = 0.005f;
	/**
	 * Is the config layout the thing on screen? Only then does the catcher have
	 * meaningful geometry; during a run with the panel collapsed the free area is
	 * the whole screen and is reported as such.
	 */
	bool IsConfigLayoutShown() const { return !bRunMode || bRunExpanded; }
};






