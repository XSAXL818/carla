#pragma once

#include "CoreMinimal.h"
#include "TestPlatformApi.h"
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
	bool IsLoadingMap() const { return bLoadingMap; }

	FPlatformSelection& Selection() { return Config; }

	/** Overview camera control, bound by the module to the camera rig. */
	TFunction<void(FVector2D)> OnPan;
	TFunction<void(float)> OnZoom;
	TFunction<void()> OnResetView;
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
	 * Starts the Python backend on the user's explicit request (the 「启动后端」
	 * button). Bound by the module to the same launch path the automatic start
	 * uses. Returns false and fills OutError when the launch cannot even be
	 * requested; success means "the request was issued", not "python is up" —
	 * the callbacks then wait for /health and the catalog.
	 */
	TFunction<bool(FString& /*OutError*/)> OnStartBackend;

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
	 * 「停止并导出」 stops the session. Before this bar existed the panel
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

	/** EVisibility for a region of the panel, in the three layouts it has. */
	EVisibility ConfigVisibility() const;
	EVisibility RunBarVisibility() const;
	/** 运行中 · 配置已锁定 while the full panel is shown during a run. */
	EVisibility RunLockHintVisibility() const;
	/**
	 * The bottom bar is the config screen's footer and collapses during a run: the
	 * run bar already carries the status line and both run-time verbs, so leaving
	 * this bar up printed 「停止并导出」 and 「运行中 · …」 twice in two formats.
	 */
	EVisibility BottomBarVisibility() const;
	/** True while the config controls must be read-only (session running). */
	bool IsConfigLocked() const { return bRunMode; }

	/** 「停止并导出」: first click arms a 3 s confirmation, the second stops. */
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
	void UpdateChrome();
	/**
	 * Write 运行设置 -> 时间步长 from the clock the backend reports
	 * (Session.FixedDelta when the session is active and synchronous, 「—」
	 * otherwise). Called from UpdateChrome, so the row follows the same refresh
	 * cadence as the top-bar chips instead of freezing a build-time constant.
	 */
	void UpdateTimestepText();
	EActiveTimerReturnType TickRefresh(double Time, float DeltaTime);

	// ---- backend card (state follows the live /health answer, see UpdateChrome)
	FText OfflineTitle() const;
	FText OfflineHint() const;
	EVisibility OfflineCardVisibility() const;
	EVisibility OfflineErrorVisibility() const;
	EVisibility StartBackendButtonVisibility() const;
	bool IsStartBackendEnabled() const;
	FText StartBackendLabel() const;
	void RequestBackendStart();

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
	/** the run bar's 停止并导出 label (turns into 确认停止？ while armed) */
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
	 * Panel lifetime and backend-adoption bookkeeping. A backend that appears
	 * after Construct is adopted by re-issuing LoadCatalog() while /health
	 * answers, spaced out and never overlapping an in-flight attempt.
	 */
	double ConstructedAt = 0.0;
	double LastCatalogAttemptAt = 0.0;
	bool bLoggedBackendAnswer = false;
	/** explicit 启动后端 request in flight; the card shows a disabled busy state */
	bool bBackendStartPending = false;
	double BackendStartRequestedAt = 0.0;
	FString BackendStartError;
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

	// ---- run mode (the minimal visible state a running session keeps) ----
	/** A session is running: config is collapsed (or read-only when re-shown). */
	bool bRunMode = false;
	/** A stop request is in flight (the backend answered 停止中… not yet). */
	bool bStopping = false;
	/** 「返回配置」 was pressed: the full panel is shown again, still read-only. */
	bool bRunExpanded = false;
	/** 「停止并导出」 armed its confirmation; the same button turns into 确认停止？ */
	bool bStopArmed = false;
	/** FPlatformTime::Seconds() when the confirmation was armed (3 s window). */
	double StopArmedAt = 0.0;
	/** Stop confirmation window, in seconds: no modal, the button is its own dialog. */
	static constexpr double StopConfirmSeconds = 3.0;
};






