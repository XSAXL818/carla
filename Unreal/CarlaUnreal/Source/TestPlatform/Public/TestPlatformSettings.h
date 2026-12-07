#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "TestPlatformSettings.generated.h"

/**
 * Project Settings > Game > Test Platform.
 *
 * The Slate config panel is the front end of an entry level, not an overlay on
 * every map: it is shown when a session starts in a map listed here, so
 * browsing the towns in the editor stays clean. The list lives in
 * [/Script/TestPlatform.TestPlatformSettings] of DefaultGame.ini, and the
 * module falls back to DefaultEntryMap when the list is empty.
 *
 * Read once at module startup: editing the list needs a restart, like any other
 * project setting that the runtime caches.
 */
UCLASS(config = Game, defaultconfig, meta = (DisplayName = "Test Platform"))
class TESTPLATFORM_API UTestPlatformSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UTestPlatformSettings();

	/** The entry level shipped in Content/TestPlatform/Maps. */
	static const TCHAR* const DefaultEntryMap;

	/**
	 * Maps that host the config panel. An entry matches either the full package
	 * path (/Game/TestPlatform/Maps/L_TestPlatformEntry) or the short map name
	 * (L_TestPlatformEntry). A PIE session's UEDPIE_<n>_ instance id is stripped
	 * from the package's last path segment before comparing, so PIE from the
	 * editor's startup map matches its entry here. Every other map runs with no
	 * panel. -TestPlatformForceUI overrides the gate at launch.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Panel", meta = (DisplayName = "Entry maps"))
	TArray<FString> EntryMaps;

	// ------------------------------------------------------------------ //
	// Backend launch configuration
	//
	// The runtime used to hard-code the interpreter (a conda env path) and the
	// backend directory (ProjectDir()/Source/TestPlatform/Platform/backend), which
	// coupled the client to one machine's layout. These four values are the
	// in-editor layer of a four-layer resolution: command line > the runtime file
	// Saved/TestPlatform/backend.json > this page > built-in defaults. The launch
	// itself always goes through Platform/backend/launch.ps1, so the client no
	// longer builds a "python run.py" command line at all.
	// ------------------------------------------------------------------ //

	/**
	 * Directory that holds run.py (the backend project). Empty keeps the shipped
	 * layout: <ProjectDir>/Source/TestPlatform/Platform/backend.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "Backend root (holds run.py)"))
	FString BackendRoot;

	/**
	 * Root of the conda installation. Empty = do not consult conda at all;
	 * platform.config.json, PythonExe, or the PATH then decide the interpreter.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "Conda root"))
	FString CondaRoot;

	/** Environment name under CondaRoot/envs. Ignored when CondaRoot is empty. */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "Conda env"))
	FString CondaEnv;

	/**
	 * Interpreter to run the backend with. Outranks the conda derivation; empty
	 * means "derive it from CondaRoot + CondaEnv".
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "Python executable (overrides conda)"))
	FString PythonExe;

	/**
	 * CARLA source tree the backend reads PythonAPI/carla/agents from. Exported to
	 * the backend as CARLA_ROOT. Empty keeps the repository layout derived from
	 * the open project (<ProjectDir>/../..), which is correct for a copy of the
	 * project on another drive -- unlike the machine-literal path the backend used
	 * to hard-code.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "CARLA root (for PythonAPI/agents)"))
	FString CarlaRoot;

	/**
	 * Content/Carla/Maps of the UE project, where the backend finds each town's
	 * OpenDRIVE and reads the map list from. Exported as CARLA_MAPS_DIR. Empty
	 * keeps <ProjectDir>/Content/Carla/Maps.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "CARLA maps dir (Content/Carla/Maps)"))
	FString CarlaMapsDir;

	// ------------------------------------------------------------------ //
	// Backend auto-start
	// ------------------------------------------------------------------ //

	/**
	 * Start the Python backend (run.py) automatically when the panel finds no
	 * /health answer. Off means the user starts it; a backend that is already
	 * answering is still adopted. Mirrors TestPlatform.BackendAutoStart for
	 * ini-only setups, i.e. `[/Script/TestPlatform.TestPlatformSettings]`
	 * `BackendAutoStart=False`. Either switch off disables the spawn (the CVar
	 * can only turn an already-on automatic start further off); see
	 * FTestPlatformModule::TryStartBackend for the effective value.
	 *
	 * Deliberately spelled without the usual `b` prefix: a bool UPROPERTY's ini
	 * key is its C++ name -- UObject config loading does
	 * `Key = Property->GetName()` (Engine/Source/Runtime/CoreUObject/Private/
	 * UObject/Obj.cpp:3024), which is why BaseEngine.ini carries
	 * `bSmoothFrameRate=false` for UEngine::bSmoothFrameRate. Only this spelling
	 * makes the documented `BackendAutoStart=False` line load; `bBackendAutoStart`
	 * would be a separate, silently ignored key.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Backend", meta = (DisplayName = "Auto-start backend"))
	bool BackendAutoStart = true;

	// ------------------------------------------------------------------ //
	// Panel UI metrics
	//
	// Phase A of Docs/UI-MIGRATION-BRIEF.md: the config panel's sizes, spacing
	// and colours used to be literals in STestPlatformUI.cpp, so changing a
	// width meant a recompile. They live here now and are read once, through
	// TestPlatformUi::Metrics(), before the first widget is built -- so an
	// override in Saved/Config/<Platform>/Game.ini (or DefaultGame.ini) takes
	// effect on the next launch with no build at all.
	//
	// The defaults below are the literals they replaced, copied verbatim, so a
	// panel that overrides nothing renders exactly as it did before. Override
	// syntax, one line per value:
	//
	//   [/Script/TestPlatform.TestPlatformSettings]
	//   UiCardPadding=16.0
	//   UiColorAccent=(R=0.133,G=0.827,B=0.651,A=1.0)
	//
	// Only the recurring metrics are here. One-off paddings inside a single
	// widget stay literals: a setting per literal would make this page
	// unreadable without making the panel easier to tune (Live Coding covers
	// those in seconds -- see the brief, phase A step 2).
	// ------------------------------------------------------------------ //

	/** UI scale: the frame is read from a normal viewing distance, so every
	 *  font size goes up ~28% from the prototype's values. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Type scale", ClampMin = "0.5", ClampMax = "3.0"))
	float UiTypeScale = 1.28f;

	/** Width of the left-hand column (map thumbnails). */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Left column width", ClampMin = "0.0"))
	float UiLeftColumnWidth = 300.f;

	/** Width of the right-hand column. The wrapping hints derive their wrap
	 *  width from it, so resizing the column cannot silently re-clip them. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Right column width", ClampMin = "0.0"))
	float UiRightColumnWidth = 384.f;

	/** SBorder padding inside the right column, above the scroll box. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Right column padding", ClampMin = "0.0"))
	float UiRightColumnPadding = 10.f;

	/** Horizontal padding of one Card()'s two nested borders. The content
	 *  widths of the right column are derived from it. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Card padding (horizontal)", ClampMin = "0.0"))
	float UiCardPadding = 12.f;

	/** Vertical padding of one Card()'s two nested borders. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Card padding (vertical)", ClampMin = "0.0"))
	float UiCardPaddingY = 10.f;

	// ---- palette (mirrors the HTML prototype) ----

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: shell"))
	FLinearColor UiColorShell = FLinearColor(0.027f, 0.035f, 0.047f, 0.985f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: panel"))
	FLinearColor UiColorPanel = FLinearColor(0.043f, 0.055f, 0.070f, 0.985f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: card"))
	FLinearColor UiColorCard = FLinearColor(0.055f, 0.070f, 0.086f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: card hover"))
	FLinearColor UiColorCardHover = FLinearColor(0.075f, 0.098f, 0.120f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: card selected"))
	FLinearColor UiColorCardSelected = FLinearColor(0.065f, 0.180f, 0.155f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: line"))
	FLinearColor UiColorLine = FLinearColor(0.094f, 0.125f, 0.153f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: accent"))
	FLinearColor UiColorAccent = FLinearColor(0.133f, 0.827f, 0.651f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: warning"))
	FLinearColor UiColorWarn = FLinearColor(1.0f, 0.706f, 0.329f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: text"))
	FLinearColor UiColorText = FLinearColor(0.902f, 0.937f, 0.961f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: muted text"))
	FLinearColor UiColorMuted = FLinearColor(0.549f, 0.620f, 0.678f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: dim text"))
	FLinearColor UiColorDim = FLinearColor(0.392f, 0.459f, 0.522f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Colour: ink"))
	FLinearColor UiColorInk = FLinearColor(0.020f, 0.055f, 0.047f, 1.f);

	// ---- flat button skins (normal / hovered / pressed) ----

	/** Selected chip. Its normal colour is also the numbered-title badge. */
	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Chip (selected) normal"))
	FLinearColor UiChipOnNormal = FLinearColor(0.086f, 0.318f, 0.267f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Chip (selected) hovered"))
	FLinearColor UiChipOnHovered = FLinearColor(0.110f, 0.400f, 0.337f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Chip (selected) pressed"))
	FLinearColor UiChipOnPressed = FLinearColor(0.086f, 0.318f, 0.267f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Ghost button normal"))
	FLinearColor UiGhostNormal = FLinearColor(0.100f, 0.130f, 0.160f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Ghost button hovered"))
	FLinearColor UiGhostHovered = FLinearColor(0.140f, 0.180f, 0.220f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Ghost button pressed"))
	FLinearColor UiGhostPressed = FLinearColor(0.080f, 0.110f, 0.140f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Primary button normal"))
	FLinearColor UiPrimaryNormal = FLinearColor(0.075f, 0.700f, 0.560f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Primary button hovered"))
	FLinearColor UiPrimaryHovered = FLinearColor(0.110f, 0.800f, 0.640f, 1.f);

	UPROPERTY(config, EditAnywhere, Category = "Panel UI", meta = (DisplayName = "Primary button pressed"))
	FLinearColor UiPrimaryPressed = FLinearColor(0.060f, 0.580f, 0.470f, 1.f);
};
