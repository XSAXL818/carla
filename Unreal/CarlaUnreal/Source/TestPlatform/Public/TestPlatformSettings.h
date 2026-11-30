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
};
