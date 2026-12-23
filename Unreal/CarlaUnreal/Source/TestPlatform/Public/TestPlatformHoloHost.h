#pragma once

#include "CoreMinimal.h"
// Complete types on purpose: the members below are TStrongObjectPtr, whose
// class-scope static_assert needs UUserWidget / UTexture2D to be UObjects
// here, not just forward declared.
#include "Blueprint/UserWidget.h"
#include "Engine/Texture2D.h"
#include "RuntimeHudWidget.h"
#include "Styling/SlateBrush.h"
#include "TestPlatformApi.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"

class SCanvas;
class SEditableTextBox;
class SScrollBox;
class SHoloCardGlow;
class SHoloSelectionFrame;
class SHoloTabArt;
class SHoloVehicleSlot;
/** An overlay widget that repaints itself every frame. */
class IHoloAnimated;
class SImage;
class STestPlatformUI;
class STestPlatformHoloShell;
class STextBlock;
class SVerticalBox;
class URuntimeHudWidget;
class SEvaluationReportView;
struct FEvalMapCameraProjection;
class UTextBlock;
struct FWeatherParam;
struct FAlgoParam;

/**
 * Hosts the holographic cockpit (WBP_CarlaHoloCockpit) on the game viewport and
 * turns its baked artwork into the platform's real controls.
 *
 * The cockpit has no buttons. It is nine region textures plus 140 text blocks in
 * a fixed 1920x1080 design space, baked from the Qt original, and every pill,
 * chip and slider in it is a picture. This class supplies what a picture cannot:
 * a shell that scales the design space to whatever the viewport is, one
 * invisible hotspot per control, and the call behind each one.
 *
 * The native panel (STestPlatformUI) stays alive as a *headless* logic object.
 * It owns the HTTP client, the map-load state machine, the backend gate and
 * every "post to the backend" path, so the cockpit cannot drift from the panel.
 * It is deliberately kept off the viewport: SWidget runs active timers from
 * Paint, so a panel nobody paints would never poll /health, adopt the catalog or
 * complete a pending map load. Tick() drives its refresh instead.
 *
 * The panel's private actions are reached through a friend declaration in
 * STestPlatformUI.h. That is a deliberate, layout-neutral exception: it adds no
 * member and changes no layout, and it keeps one implementation of "load this
 * map" instead of a second one written against the same HTTP API.
 */
class FTestPlatformHoloHost : public TSharedFromThis<FTestPlatformHoloHost>
{
public:
	/** Every rectangle in this class is expressed in this design space. */
	static constexpr float DesignWidth = 1920.f;
	static constexpr float DesignHeight = 1080.f;

	FTestPlatformHoloHost();
	~FTestPlatformHoloHost();

	FTestPlatformHoloHost(const FTestPlatformHoloHost&) = delete;
	FTestPlatformHoloHost& operator=(const FTestPlatformHoloHost&) = delete;

	/** The panel whose private actions the hotspots call. */
	void AttachPanel(TSharedPtr<STestPlatformUI> InPanel);

	/** The shell, built on first use; the module adds it to the viewport. */
	TSharedRef<SWidget> EnsureShell();

	/**
	 * The shell that already exists, or null. Unlike EnsureShell() this never
	 * builds one: a teardown path (a PIE session ending) must be able to ask
	 * "is there a shell" without creating a widget whose outer is a game
	 * instance that is about to be collected.
	 */
	TSharedPtr<SWidget> BuiltShell() const;

	/**
	 * Builds the scrollable map list into the cockpit's overlay canvas: one
	 * card per map, each with the level's own screenshot, the map name and the
	 * ACTIVE tag of the selected one.
	 */
	void BuildMapCardList(SCanvas& Canvas);

	/**
	 * Stores the selection frame of a route chip. The overlay builds the
	 * frames (the artwork cannot: which chip is chosen changes at runtime)
	 * and hands them over here.
	 */
	void SetRouteChipFrame(int32 Index, TSharedPtr<SHoloSelectionFrame> Frame);

	/** Per-frame work: the panel's refresh, then the live text. */
	void Tick(float DeltaSeconds);

	/** Drops the UMG widget and the panel reference (a world change, a shutdown). */
	void Detach();

	/**
	 * The free 3D rectangle of this UI in normalized screen space: the part of the
	 * viewport region no chip, legend or status line covers. The module substitutes
	 * it for whatever the headless panel reports, because a panel that is never
	 * laid out never measures its catcher and would otherwise report nothing.
	 */
	static FVector4 FreeViewRect();
	/** Free 3D band mapped into actual viewport normalized space (accounts for centered 16:9 fit on non-16:9 screens). */
	static FVector4 FreeViewRectForViewport(const FIntPoint& ViewportSize);

	// ---- hotspot actions ---------------------------------------------------
	void OnReloadCatalog();
	void OnEnterWorld();
	bool IsEnterWorldBusy() const;
	bool IsConfigCockpitHidden() const;
	bool IsConfigReadOnlyView() const;
	bool IsRuntimeHudVisible() const;
	bool IsEvaluationReportVisible() const { return bEvalReportOpen; }
	void OpenEvaluationReport(const FSessionStatus& Status);
	void CloseEvaluationReportAndReturnConfig();
	void OnRerunFromEvaluationReport();
	void OnExportEvaluationReport();
	void OnToggleFullscreen16x9();
	bool IsFullscreen16x9Active() const { return bFullscreen16x9Active; }
	/** Promotes borderless/native fullscreen into the monitor's best 16:9 exclusive fullscreen mode. */
	void EnsureFullscreen16x9();
	/** Keeps fullscreen button label synchronized with the actual window mode. */
	void SyncFullscreenState(bool bIsFullscreen);
	/** Returns the normalized (x,y,w,h) viewport rect of Panel 01's trajectory window plus viewport pixel size. */
	bool GetEvalPlotViewportRect(FVector4& OutNormRect, FIntPoint& OutViewportPx) const;
	/** Pushes the live 3D camera projection used to align Start/End and event pins over the real map. */
	void SetEvalMapCameraProjection(const FEvalMapCameraProjection& Proj);
	/** Handles Esc in strict top-down overlay priority (modals -> popups -> sub-modes). */
	bool HandleEscapeKey();
	/** True when any runtime HUD modal (stop-confirm or finished) is currently blocking input. */
	bool IsRuntimeModalOpen() const;
	FString GetRunHudStatusLine() const;
	void OnReturnToConfigFromRun();
	void OnResumeRunView();
	void OnTogglePauseFromHud();
	void OnStopRunFromHud();
	void OnStopAndReturnConfigFromHud();
	void OnCycleRuntimeCamera();
	void OnSelectRuntimeCamera(int32 CameraMode);
	void OnSelectBevOrient(int32 OrientIndex);
	void SetRuntimeSensorFeeds(class UTexture* CamFront, class UTexture* CamRear,
		class UTexture* CamLeft, class UTexture* CamRight,
		class UTexture* SegTex, int32 LidarPoints, int32 LidarTotalPoints);
	void OnSelectRuntimeWeather(const FString& WeatherId);
	void OnSelectMap(const FString& MapId);
	void OnSelectRoutePreset(int32 Index);
	void OnToggleRouteHint();
	void OnCycleRacingWidth();
	void OnCycleRouteRenderer();
	void OnSetRacingWidthMode(bool bWorldWidth);
	void OnSelectVehicle(int32 Slot);
	void BuildGlobalPresetPanel(SCanvas& Canvas);
	void ToggleGlobalPresetPanel();
	void CloseGlobalPresetPanel();
	void CloseEgoPresetMenu();
	void EnterVehicleCustomizer();
	void ExitVehicleCustomizer();
	bool IsVehicleCustomizerOpen() const { return bVehicleCustomizeMode; }
	void SetVehicleCustomizerTab(int32 TabIndex);
	void StepVehicleInCustomizer(int32 Delta);
	void ApplyVehicleTuningPreset(int32 PresetIndex);
	void ResetVehicleCustomization();
	void PostEgoCustomization();
	bool IsLiveVehicleInspectAvailable() const;
	void BuildVehicleCustomizer(class SCanvas& Canvas);
	void RebuildVehicleCustomizerContent();
	void RotateVehicleRing(int32 Delta);
	int32 MappedVehicleIndex(int32 Slot) const;
	/** Map list drag scrolling: offset in design pixels. */
	float GetMapListScrollOffset() const;
	void SetMapListScrollOffset(float Offset);
	/** Click without drag inside the map list (screen-space position). */
	void OnMapListClickAt(const FVector2D& ScreenPosition);
	/** Updates which map card is hovered under the pointer (screen-space position). */
	void OnMapListHoverAt(const FVector2D& ScreenPosition);
	/** Clears the hovered map card state. */
	void ClearMapListHover();
	/** True when any map card is currently hovered. */
	bool IsMapCardHovered() const { return HoveredMapCard != INDEX_NONE; }
	/** Re-evaluates map card hover after a wheel scroll settles layout. */
	void RequestMapListHoverRefresh(const FVector2D& ScreenPosition);
	void BuildWeatherControls(SCanvas& Canvas);
	void BuildWeatherPopup(SCanvas& Canvas);
	FText GetCurrentWeatherLabel() const;
	bool IsCustomWeatherEditable() const;
	bool IsCustomWeatherDeletable() const;
	bool IsWeatherMenuOpen() const { return bWeatherMenuOpen; }
	void ToggleWeatherMenu();
	void CloseWeatherMenu();
	void OnSelectWeatherPreset(int32 Index);
	void OnSelectBuiltInWeather(int32 Index);
	void OnSelectCustomWeatherMode();
	void OnSelectSavedWeatherPreset(int32 SavedIndex);
	void OnCustomWeatherNameChanged(const FText& NewText);
	void OnConfirmCustomWeather();
	void OnDeleteCustomWeather();
	void OnDeleteSavedWeatherPreset(int32 SavedIndex);
	void OnResetWeather();
	void OnWeatherSliderMoved(int32 Slider, float Fraction);
	void OnWeatherSliderReleased(int32 Slider);
	void OnSelectAlgorithm(int32 Row);
	void OnSelectBehavior(int32 Index);
	void OnCycleNumberParam(const FString& Key);
	void OnToggleBoolParam(const FString& Key);
	void OnSelectTraffic(int32 Index);
	/** A header tab was clicked. Only the first page exists so far; the two
	 *  reserved ones answer with a note in the status line. */
	void OnSelectTab(int32 Index);

	/** Stores the slot widget of one pedestal (the shell builds it). */
	void SetVehicleSlot(int32 Index, TSharedRef<SHoloVehicleSlot> Slot);
	/** Stores the badge widget of one pedestal (the shell builds it). */
	void SetVehicleBadge(int32 Index, TSharedPtr<SWidget> Badge);
	/** Stores one of the two left/right vehicle ring rotation arrows. */
	void SetVehicleRingArrow(int32 Index, TSharedPtr<SWidget> Arrow)
	{
		if (Index >= 0 && Index < 2) { VehicleRingArrows[Index] = Arrow; }
	}
	/** Stores the underline widget of one header tab (the shell builds it). */
	void SetTabUnderline(int32 Index, TSharedPtr<SWidget> Underline);
	/** Stores the box widget of one header tab (the shell builds it): the wash
	 *  and the four 1px edges that make a tab read as a button of its own. */
	void SetTabArt(int32 Index, TSharedRef<SHoloTabArt> Art);
	/** True while this tab is the page in force. */
	bool IsTabActive(int32 Index) const;
	/** True while the pointer rests on this tab. */
	bool IsTabHovered(int32 Index) const;
	void OnHoverTab(int32 Index);
	void OnUnhoverTab(int32 Index);
	/** Registers a selection frame drawn by the overlay, not by the artwork.
	 *  The artwork cannot know which item of a group is chosen, so the frame
	 *  lives in the overlay and only the chosen item's frame is visible. */
	int32 AddSelectionFrame(int32 Group, int32 Index, TSharedRef<SHoloSelectionFrame> Widget);
	/** Loads the eight turntable sheets, one texture per vehicle. */
	void LoadVehicleAssets();
	/** True while the pointer rests on this slot. */
	bool IsVehicleHovered(int32 Slot) const;
	/** The vehicle slot the pointer is over, or INDEX_NONE. */
	void OnHoverVehicle(int32 Slot);
	void OnUnhoverVehicle(int32 Slot);
	/** True when this slot holds the vehicle that is in force. */
	bool IsVehicleSelected(int32 Slot) const;
	/** Which frame of the vehicle's turntable is on screen, 0..1. */
	float VehicleFrame() const;

	/** Seconds of cockpit animation time: the clock every overlay animation
	 *  runs on. It only moves while the cockpit is up. */
	double HoloClock() const { return HoloClockSeconds; }
	/** A 0..1 breathing curve on the cockpit's clock: 0 at the start of a
	 *  period, 1 in its middle, 0 again at its end. */
	float HoloBreath(float PeriodSeconds) const;
	/** Registers an overlay widget that wants a repaint every frame. */
	void RegisterAnimated(const TSharedPtr<IHoloAnimated>& Widget);

	// ---- the free 3D area (drag pans, wheel zooms, double click resets) -----
	void OnViewportPan(const FVector2D& CursorDelta);
	void OnViewportZoom(float WheelDelta);
	void OnViewportReset();

	/** Live 0..1 position of one of the eight weather sliders. */
	float GetWeatherSliderFraction(int32 Slider) const;
	/** Current value of a weather parameter (falls back to DefaultValue when unavailable). */
	float GetWeatherParamValue(const TCHAR* Key, float DefaultValue) const;
	/** Current sun azimuth normalized to [-180, 180] for the live solar dome. */
	float GetSunAzimuthDeg() const;
	/** Stores the overlay's live sun angle readout text block. */
	void SetSolarAngleText(TSharedPtr<STextBlock> Widget) { SolarAngleText = Widget; }
	/** Updates the rounded angle readout below the solar dome. */
	void SetSunAngleReadout(float Azimuth);
	/** The status line the shell prints over the 3D viewport. */
	FString GetStatusLine() const;
	bool IsStatusWarning() const;

	/**
	 * Refreshes the live text, then writes the whole cockpit state to
	 * LogTestPlatformHolo: the status line, the panel values behind it, the eight
	 * weather sliders and one line per text block the shell has pushed.
	 *
	 * The cockpit is pictures plus text, so "did that control change anything" is
	 * answered by the text. TestPlatform.HoloAction calls this after every action
	 * it invokes, so an automation line can read what the action produced instead
	 * of guessing from a screenshot.
	 */
	void DumpStateToLog();

private:
	/** How a text block is repainted on top of its baked state. */
	enum class EEmphasis : int32
	{
		Active,        // white, bold
		Idle,          // the baked secondary colour, regular
		Teal,          // teal, regular
		Muted,         // the baked muted colour, regular
		ActiveRegular, // white, regular
		Chosen,        // cyan, bold -- the route chip that is currently selected
		Warn,          // amber -- a state an operator must not miss
		TabIdle,       // #8FA3B8 -- a header tab that is neither in force nor hovered
		TabHover,      // #D6E4F0 -- a header tab under the pointer
	};

	void BuildWidget();
	void BuildRuntimeHudWidget();
	void RefreshRuntimeHud(double Now);
	void CacheTextBlocks();
	void RefreshTexts();
	/** Shows the cyan frame on the chosen route chip and hides it on the rest.
	 *  INDEX_NONE means no route is chosen, so no frame is shown at all. */
	void UpdateRouteChipFrames(int32 ChosenIndex);
	/** Repaints the three header tabs: label tone, wash, edges and the 2px bar
	 *  under the tab in force, all from the same two comparisons. */
	void UpdateTabs();
	/** Repaints the map cards: the selected one gets the bright frame and the
	 *  ACTIVE tag, the others the dim frame. */
	void UpdateMapCards();
	/** Moves the map cards' scale towards the one their selection asks for. */
	void AnimateMapCardScales(float DeltaSeconds);
	/** Writes one card's live scale onto its widget. The scale is a render
	 *  transform, so the card grows into the room its slot keeps and the
	 *  card below it does not move. */
	void ApplyMapCardScale(int32 Index);
	/** Repaints every registered overlay widget that wants a per-frame update. */
	void AnimateOverlays(float DeltaSeconds);
	/** Which group of marks is still moving: 0 none, 1 the map cards,
	 *  2 the tab underlines, 3 the vehicle badges. */
	int32 AnimationInFlight() const;
	void SetText(int32 Index, const FString& Text);
	void SetEmphasis(int32 Index, EEmphasis Emphasis);
	void SetVisible(int32 Index, bool bVisible);
	UTextBlock* FindText(int32 Index) const;
	/** Shows one frame of a group and hides the rest: the group is exclusive
	 *  by construction, whatever the artwork baked into it. */
	void UpdateSelectionFrame(int32 Group, int32 Index);
	/** A short line for the status bar (a reserved page's answer, for now). */
	void SetStatusMessage(const FString& Text);

	const FWeatherParam* FindWeatherParam(const TCHAR* Key) const;
	/** Value shown in the weather panel: the selected built-in preset's
	 *  parameter, or the custom slider value while in custom mode. */
	float GetDisplayWeatherValue(const FWeatherParam& Param) const;
	const FAlgoParam* FindAlgoParam(const FString& Key) const;
	float ResolvedNumber(const FAlgoParam& Param) const;
	bool ResolvedBool(const FAlgoParam& Param) const;
	FString ResolvedString(const FAlgoParam& Param) const;
	FString RendererLabel(const FString& Renderer) const;
	FString VehicleName(const FString& VehicleId) const;
	FString WeatherName(const FString& WeatherId) const;

	TSharedPtr<STestPlatformHoloShell> Shell;
	TWeakPtr<STestPlatformUI> Panel;
	TStrongObjectPtr<UUserWidget> HoloWidget;
	TStrongObjectPtr<URuntimeHudWidget> RuntimeHudWidget;
	TSharedPtr<SEvaluationReportView> EvalReportView;
	bool bEvalReportOpen = false;
	bool bFullscreen16x9Active = false;
	FIntPoint SavedWindowedSize = FIntPoint(1600, 900);
	FIntPoint LastFullscreen16x9Res = FIntPoint(1920, 1080);
	double LastFullscreenEnforceAt = 0.0;
	FString LastEvalOutputDir;
	int32 RuntimeCameraMode = 0; // 0=Follow, 1=Overview, 2=Orbit
	bool bWasInRunMode = false;
	bool bSkipFinishedModalOnStop = false;
	int32 LastFetchedEventCount = INDEX_NONE;
	double LastEventsPollAt = 0.0;
	double LastHudLiveUpdateAt = 0.0;
	FString LastHudStateKey;
	FString LastHudWeatherCatalogKey;
	FString LastEventSessionId;
	/** T### text blocks of the WBP, keyed by their index in layout.json. */
	TMap<int32, TWeakObjectPtr<UTextBlock>> TextBlocks;
	TMap<int32, FString> TextCache;
	TMap<int32, int32> EmphasisCache;
	TMap<int32, bool> VisibilityCache;
	/** One selection frame drawn by the overlay: the group it belongs to, the
	 *  item inside that group, and the widget that draws it. */
	struct FSelectionFrame
	{
		int32 Group = INDEX_NONE;
		int32 Index = INDEX_NONE;
		TSharedPtr<SHoloSelectionFrame> Widget;
	};
	TArray<FSelectionFrame> SelectionFrames;
	/** The vehicle slot the pointer is over, and the frame of its turntable. */
	int32 HoveredVehicleSlot = INDEX_NONE;
	/** How far the turntable has turned, 0..1 (one turn). */
	float VehicleFrameIndex = 0.f;
	/** The eight pedestal slots. Each one paints its vehicle's turntable
	 *  sheet, shows the mark that says which vehicle is in force, and takes
	 *  the click that selects it. */
	TSharedPtr<SHoloVehicleSlot> VehicleSlots[8];
	/** The map list scroll box (driven by drag gestures and the mouse wheel). */
	TSharedPtr<SScrollBox> MapScrollBox;
	/** The amber "Selected" badge over the vehicle in force. */
	TSharedPtr<SWidget> VehicleBadges[8];
	/** The eighteen turntable sheets, one texture per catalog vehicle. */
	TStrongObjectPtr<UTexture2D> VehicleTextures[18];
	/** The teal underline under the header tab that is in force. */
	TSharedPtr<SWidget> TabUnderlines[3];
	/** One box per header tab: the wash and the four edges, drawn by the overlay. */
	TSharedPtr<SHoloTabArt> TabArts[3];
	/** The overlay widgets that repaint themselves every frame. */
	TArray<TSharedPtr<IHoloAnimated>> AnimatedOverlays;
	/** The cockpit's animation clock, in seconds. */
	double HoloClockSeconds = 0.0;
	/** When the animation state was last written to the log. */
	double LastAnimationLogAt = 0.0;
	/** The live opacity of the three tab underlines and the eight vehicle
	 *  badges: both fade in and out instead of blinking. */
	float TabUnderlineOpacity[3] = { 0.f, 0.f, 0.f };
	float VehicleBadgeOpacity[8] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
	int32 VehicleRingOffset = 0;
	/** The header tab that is in force. */
	int32 ActiveTab = 0;
	/** The header tab the pointer is over, or INDEX_NONE. */
	int32 HoveredTab = INDEX_NONE;
	/** A transient line for the status bar, and the time it expires. */
	FString StatusMessage;
	double StatusMessageUntil = 0.0;
	/** FPlatformTime::Seconds() of the last driven panel refresh. */
	double LastPanelRefreshAt = 0.0;
	/**
	 * FPlatformTime::Seconds() of the last time the cockpit pulled the backend's
	 * route renderer back into the two it offers. It is rate limited: a backend
	 * that is offline keeps saying "mesh", and this must not become a request
	 * per frame.
	 */
	double LastRendererPulledAt = 0.0;
	/**
	 * The map cards' brushes: two frames and four level screenshots.
	 *
	 * They live here rather than in a file-scope static because a brush's
	 * ResourceObject is not a GC reference: a bare FSlateBrush holding a
	 * UTexture2D does not keep it alive, so the engine collects the texture
	 * and the next paint of that brush asserts on a freed object. The strong
	 * pointers below are what actually pin the textures down.
	 *
	 * Declared before the widgets on purpose: members are destroyed in reverse
	 * declaration order, so the SImages (which point at these brushes) go
	 * first and the brushes outlive them.
	 */
	FSlateBrush MapCardFrameIdle;
	FSlateBrush MapCardFrameActive;
	FSlateBrush MapCardShotBrush[6];
	/** Strong references to the eight map-card textures (2 frames + 6 shots). */
	TStrongObjectPtr<UTexture2D> MapCardTextures[8];
	bool bMapCardAssetsLoaded = false;

	/**
	 * The map list, one entry per card: the frame that swaps when the card is
	 * selected, the level's screenshot, the name and the ACTIVE tag. The cards
	 * are Slate widgets, because the artwork no longer draws them.
	 */
	TSharedPtr<SImage> MapCardFrames[6];
	TSharedPtr<SImage> MapCardShots[6];
	TSharedPtr<STextBlock> MapCardNames[6];
	TSharedPtr<STextBlock> MapCardSubtitles[6];
	TSharedPtr<SBorder> MapCardAccents[6];
	TSharedPtr<SWidget> MapCardBadges[6];
	/** The slot each card sits in: the selected one is scaled from its own
	 *  top-left corner into the room the slot keeps on the right and bottom. */
	TSharedPtr<SWidget> MapCardBodies[6];
	/** The soft light just inside the selected card's border. */
	TSharedPtr<SHoloCardGlow> MapCardGlows[6];
	/** The card's live scale and the scale its selection asks for. The two
	 *  differ while the card is growing or shrinking back. */
	float MapCardScale[6] = { 1.f, 1.f, 1.f, 1.f, 1.f, 1.f };
	float MapCardScaleTarget[6] = { 1.f, 1.f, 1.f, 1.f, 1.f, 1.f };
	/** Map card currently under the pointer, or INDEX_NONE. */
	int32 HoveredMapCard = INDEX_NONE;
	/** Countdown frames to re-check hover after mouse wheel scrolling. */
	int32 MapHoverRefreshFrames = 0;
	FVector2D LastMapHoverScreenPos = FVector2D::ZeroVector;

	/**
	 * The cyan frame that marks the selected route chip. The four chips share
	 * one baked background now, so the selection cannot be a baked fill any
	 * more: it is a frame drawn over the chosen chip, and only one frame is
	 * ever visible.
	 */
	TSharedPtr<SHoloSelectionFrame> RouteChipFrames[4];

	/**
	 * The last viewport size the cockpit's free 3D band was reported in. The
	 * backend's framing is a pixel computation, so a new size means the
	 * report has to be sent again.
	 */
	FIntPoint LastReportedViewportSize = FIntPoint::ZeroValue;
	/** When the free 3D band was last reported to the backend. */
	double LastViewRectReportAt = 0.0;

	/** Points a brush at an asset, pins the texture, and fixes the draw size. */
	void SetMapCardBrush(FSlateBrush& Brush, TStrongObjectPtr<UTexture2D>& KeepAlive,
		const TCHAR* ObjectPath, const FVector2D& DrawSize);
	/** Loads the frames and the four screenshots once. */
	void LoadMapCardAssets();

	struct FCustomWeatherPreset
	{
		FString Name;
		TMap<FString, float> Values;
	};
	TArray<FCustomWeatherPreset> CustomWeatherPresets;
	bool bCustomWeatherPresetsLoaded = false;
	FString ActiveCustomPresetName;
	FString PendingCustomWeatherName;
	bool bWeatherMenuOpen = false;
	TSharedPtr<SWidget> WeatherMenuPopup;
	TSharedPtr<SVerticalBox> WeatherMenuList;
	TSharedPtr<SEditableTextBox> WeatherNameInput;
	TSharedPtr<STextBlock> SolarAngleText;
	struct FVehicleCatalogEntry
	{
		FString Id;
		FString Name;
		int32 TexIndex = INDEX_NONE;
	};
	TArray<FVehicleCatalogEntry> VehicleCatalog;
	FString VehicleCatalogSignature;
	void RebuildVehicleCatalog();
	void RefreshVehicleSlots();
	void LoadCustomWeatherPresets();
	void SaveCustomWeatherPresets() const;
	void RebuildWeatherMenuItems();

	// ---- 02 vehicle customizer workbench (covers 02+03 while active) ----
	bool bVehicleCustomizeMode = false;
	int32 VehicleCustomizeTab = 0; // 0=外观与灯光, 1=动力与传动, 2=底盘与轮胎, 3=仿真与接口
	FSlateBrush VehicleCustomBgBrush;
	FSlateBrush VehicleInspectBarBrush;
	TStrongObjectPtr<UTexture2D> VehicleCustomBgTex;
	TStrongObjectPtr<UTexture2D> VehicleInspectBarTex;
	FSlateBrush OfflineShowcaseBrush;
	float OfflineShowcaseFrame = 0.f;
	TSharedPtr<SWidget> VehicleCustomizeOverlay;
	TSharedPtr<SWidget> VehicleInspectTopBar;
	TSharedPtr<SWidget> VehicleOfflineShowcase;
	TSharedPtr<SWidget> VehicleRingArrows[2];
	TSharedPtr<SBox> VehicleCustomizeBodyHost;
	TSharedPtr<STextBlock> VehicleCustomizeTitleText;
	TSharedPtr<class SButton> VehicleCustomizeTabBtns[4];
	TSharedPtr<SWidget> VehicleCustomizeTabIndicators[4];
	TSharedPtr<SWidget> OfflineShowcaseImage;

	// ---- per-vehicle memory + custom ego presets (Saved/holo/ego_custom_profiles.json) ----
	struct FCustomEgoPreset
	{
		FString Name;
		FEgoCustomConfig Config;
	};
	TMap<FString, FEgoCustomConfig> PerVehicleEgoConfigs;
	TMap<FString, FString> PerVehicleActivePresetName;
	TArray<FCustomEgoPreset> CustomEgoPresets;
	bool bEgoProfilesLoaded = false;
	bool bInitialVehicleConfigRestored = false;
	bool bEgoPostInFlight = false;
	bool bEgoPostDirty = false;
	bool bLastConfigCockpitHidden = false;
	FString PendingCustomEgoPresetName;
	TSharedPtr<SEditableTextBox> EgoPresetNameInput;
	bool bEgoPresetMenuOpen = false;
	TSharedPtr<SWidget> EgoPresetMenuPopup;
	TSharedPtr<SVerticalBox> EgoPresetMenuList;

	void LoadEgoCustomProfiles();
	void SaveEgoCustomProfiles() const;
	void RestoreVehicleConfigForCurrentBlueprint();
	void OnSaveCustomEgoPreset();
	void OnDeleteCustomEgoPreset(const FString& Name);
	void OnApplyCustomEgoPreset(const FString& Name);
	FString CurrentVehicleActivePresetName() const;
	bool HasActiveCustomEgoPreset() const;
	bool IsEgoPresetMenuOpen() const { return bEgoPresetMenuOpen; }
	void ToggleEgoPresetMenu();
	void RebuildEgoPresetMenuItems();

	// ---- global scene presets (top-right 「载入预设」 unified snapshot) ----
	struct FGlobalScenePreset
	{
		FString Name;
		FString Summary;
		bool bBuiltIn = false;
		FString MapId;
		FString RoutePresetId;
		FString EgoBlueprint;
		FEgoCustomConfig EgoCustom;
		FString WeatherId;
		TMap<FString, float> WeatherCustomParams;
		FString TrafficId;
		FString AlgoId;
		FString AlgoBehavior;
		float AlgoTargetSpeed = 50.f;
	};
	TArray<FGlobalScenePreset> CustomGlobalPresets;
	bool bGlobalPresetsLoaded = false;
	bool bGlobalPresetPanelOpen = false;
	FString PendingGlobalPresetName;
	TSharedPtr<SWidget> GlobalPresetOverlay;
	TSharedPtr<SVerticalBox> GlobalPresetListBox;
	TSharedPtr<SEditableTextBox> GlobalPresetNameInput;

	void LoadGlobalScenePresets();
	void SaveGlobalScenePresets() const;
	void RebuildGlobalPresetList();
	void OnSaveGlobalScenePreset();
	void OnDeleteGlobalScenePreset(const FString& Name);
	void ApplyGlobalScenePreset(const FGlobalScenePreset& Preset);
};
