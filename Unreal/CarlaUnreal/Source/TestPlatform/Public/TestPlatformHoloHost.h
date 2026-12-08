#pragma once

#include "CoreMinimal.h"
// Complete types on purpose: the members below are TStrongObjectPtr, whose
// class-scope static_assert needs UUserWidget / UTexture2D to be UObjects
// here, not just forward declared.
#include "Blueprint/UserWidget.h"
#include "Engine/Texture2D.h"
#include "Styling/SlateBrush.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"

class SCanvas;
class SHoloVehicleSlot;
class SImage;
class STestPlatformUI;
class STestPlatformHoloShell;
class STextBlock;
class UTextBlock;
struct FWeatherParam;
struct FAlgoParam;
class SImage;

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
	void SetRouteChipFrame(int32 Index, TSharedPtr<SWidget> Frame);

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

	// ---- hotspot actions ---------------------------------------------------
	void OnReloadCatalog();
	void OnEnterWorld();
	void OnSelectMap(const FString& MapId);
	void OnSelectRoutePreset(int32 Index);
	void OnToggleRouteHint();
	void OnCycleRacingWidth();
	void OnCycleRouteRenderer();
	void OnSetRacingWidthMode(bool bWorldWidth);
	void OnSelectVehicle(int32 Slot);
	void OnSelectWeatherPreset(int32 Index);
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
	/** Stores the underline widget of one header tab (the shell builds it). */
	void SetTabUnderline(int32 Index, TSharedPtr<SWidget> Underline);
	/** Registers a selection frame drawn by the overlay, not by the artwork.
	 *  The artwork cannot know which item of a group is chosen, so the frame
	 *  lives in the overlay and only the chosen item's frame is visible. */
	int32 AddSelectionFrame(int32 Group, int32 Index, TSharedRef<SWidget> Widget);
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

	// ---- the free 3D area (drag pans, wheel zooms, double click resets) -----
	void OnViewportPan(const FVector2D& CursorDelta);
	void OnViewportZoom(float WheelDelta);
	void OnViewportReset();

	/** Live 0..1 position of one of the eight weather sliders. */
	float GetWeatherSliderFraction(int32 Slider) const;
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
	};

	void BuildWidget();
	void CacheTextBlocks();
	void RefreshTexts();
	/** Shows the cyan frame on the chosen route chip and hides it on the rest.
	 *  INDEX_NONE means no route is chosen, so no frame is shown at all. */
	void UpdateRouteChipFrames(int32 ChosenIndex);
	/** Repaints the map cards: the selected one gets the bright frame and the
	 *  ACTIVE tag, the others the dim frame. */
	void UpdateMapCards();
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
		TSharedPtr<SWidget> Widget;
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
	/** The amber "Selected" badge over the vehicle in force. */
	TSharedPtr<SWidget> VehicleBadges[8];
	/** The eight turntable sheets, one texture per vehicle. */
	TStrongObjectPtr<UTexture2D> VehicleTextures[8];
	/** The teal underline under the header tab that is in force. */
	TSharedPtr<SWidget> TabUnderlines[3];
	/** The header tab that is in force. */
	int32 ActiveTab = 0;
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
	FSlateBrush MapCardShotBrush[4];
	/** Strong references to the six map-card textures (2 frames + 4 screenshots). */
	TStrongObjectPtr<UTexture2D> MapCardTextures[6];
	bool bMapCardAssetsLoaded = false;

	/**
	 * The map list, one entry per card: the frame that swaps when the card is
	 * selected, the level's screenshot, the name and the ACTIVE tag. The cards
	 * are Slate widgets, because the artwork no longer draws them.
	 */
	TSharedPtr<SImage> MapCardFrames[4];
	TSharedPtr<SImage> MapCardShots[4];
	TSharedPtr<STextBlock> MapCardNames[4];
	TSharedPtr<SWidget> MapCardBadges[4];

	/**
	 * The cyan frame that marks the selected route chip. The four chips share
	 * one baked background now, so the selection cannot be a baked fill any
	 * more: it is a frame drawn over the chosen chip, and only one frame is
	 * ever visible.
	 */
	TSharedPtr<SWidget> RouteChipFrames[4];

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
};
