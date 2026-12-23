#include "TestPlatformModule.h"

#include "RacingLineActor.h"
#include "RouteHintActor.h"
#include "SEvaluationReportView.h"
#include "STestPlatformUI.h"
#include "TestPlatformApi.h"
#include "TestPlatformHoloHost.h"
#include "TestPlatformLog.h"
#include "TestPlatformSettings.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "DrawDebugHelpers.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "TextureResource.h"
#include "EngineUtils.h"
#include "GenericPlatform/GenericWindow.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpectatorPawn.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "MoviePlayer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Styling/CoreStyle.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UnrealClient.h" // UViewport::GetSizeXY, for the route hint's width rule
#include "Widgets/Images/SThrobber.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

// Defined in TestPlatformLog.h so the route hint actor logs under the same
// category as the module that drives it.
DEFINE_LOG_CATEGORY(LogTestPlatform);

#define LOCTEXT_NAMESPACE "TestPlatformModule"

namespace
{
	FTestPlatformModule* GModuleInstance = nullptr;

	/**
	 * Budget for GET /sessions/current (see FTestPlatformModule::RequestSessionState).
	 * The backend builds that answer on the game thread; at the ~0.5 fps the heavy
	 * maps really run at, a single tick is 2 s and one answer spans several. A 2 s
	 * budget therefore expired on a healthy backend, and because every retry used
	 * the same 2 s it expired every time -- the poll starved instead of slowing.
	 */
	constexpr float kSessionPollTimeoutMinSeconds = 20.0f;
	constexpr float kSessionPollTimeoutMaxSeconds = 60.0f;

	/**
	 * How long the expectation of a preview request may stay armed without its
	 * world change arriving. It is the panel's own "never stay in loading
	 * forever" budget (300 s, see STestPlatformUI): a request older than that
	 * failed in a way nobody reports, and the expectation must not survive it
	 * -- a later manual load of that town would then be mistaken for this
	 * request's preview and keep an entry run's panel alive.
	 */
	constexpr double kExpectedPreviewMaxAgeSeconds = 300.0;

	/**
	 * Built-in defaults, used only when no other layer (command line, the runtime
	 * JSON, the environment, UTestPlatformSettings, platform.config.json) says
	 * anything. They are derived from the project the editor has open, not from a
	 * literal machine path.
	 *
	 * condaRoot / condaEnv deliberately have NO built-in value: a machine path
	 * here made every clone inherit this machine's conda. When no layer supplies
	 * them the interpreter stays unresolved and launch.ps1 resolves it (it reads
	 * the same platform.config.json, environment and discovery). That keeps a
	 * fresh clone honest instead of pointing at a path that cannot exist there.
	 */
	const TCHAR* DefaultBackendRelative = TEXT("Source/TestPlatform/Platform/backend");
	/**
	 * Where the backend finds the CARLA content and source tree when nothing is
	 * configured. These are derived from the project the editor has open, not
	 * from a literal machine path: on a machine that never configured anything
	 * the backend reads the CARLA content that ships beside the panel, which is
	 * the behaviour every existing install already depends on.
	 */
	const TCHAR* DefaultCarlaMapsRelative = TEXT("Content/Carla/Maps");

	/**
	 * Environment names shared with the PowerShell resolver. The scripts read the
	 * same names, so an operator who exports one gets the same answer here.
	 */
	const TCHAR* EnvCondaRoot = TEXT("TESTPLATFORM_CONDA_ROOT");
	const TCHAR* EnvCondaEnv = TEXT("TESTPLATFORM_CONDA_ENV");
	const TCHAR* EnvPythonExe = TEXT("TESTPLATFORM_PYTHON");
	const TCHAR* EnvCarlaRoot = TEXT("CARLA_ROOT");
	const TCHAR* EnvCarlaMapsDir = TEXT("TESTPLATFORM_CARLA_MAPS_DIR");
	const TCHAR* EnvPlatformConfig = TEXT("TESTPLATFORM_CONFIG");
	/** The human-facing configuration at the repository root (gitignored). */
	const TCHAR* PlatformConfigFileName = TEXT("platform.config.json");

	/**
	 * Fixed title of the window the backend runs in. The operator finds the
	 * backend by this name and stops it by closing that window, so nothing is
	 * allowed to rename it (see --suppressApplicationTitle below).
	 */
	const TCHAR* BackendWindowTitle = TEXT("CARLA TestPlatform Backend");

	/**
	 * Cooldown after opening a backend terminal window.
	 *
	 * Windows Terminal (`wt.exe`) and `cmd /c start` are launcher shims that
	 * exit in milliseconds after handing off to the terminal host, so
	 * `FPlatformProcess::IsProcRunning(BackendProcess)` is always false.
	 * Using a wall-clock cooldown plus the OS named-mutex check below stops
	 * concurrent auto-start / gate-start paths from opening a second backend
	 * window while pwsh + conda + uvicorn are still coming up.
	 */
	constexpr double kBackendSpawnCooldownSeconds = 20.0;

	/**
	 * True when a TestPlatform backend (launch.ps1 or run.py) already holds
	 * its per-port OS named mutex on Windows. Checked before spawning a new
	 * terminal window so we never open a duplicate backend.
	 */
	bool IsBackendMutexHeld(int32 Port)
	{
#if PLATFORM_WINDOWS
		if (Port <= 0 || Port > 65535)
		{
			return false;
		}
		const FString Names[2] = {
			FString::Printf(TEXT("Local\\CarlaTestPlatformBackend_Launch_%d"), Port),
			FString::Printf(TEXT("Local\\CarlaTestPlatformBackend_Run_%d"), Port)
		};
		for (const FString& Name : Names)
		{
			HANDLE Handle = ::OpenMutexW(SYNCHRONIZE, 0, *Name);
			if (Handle != nullptr)
			{
				::CloseHandle(Handle);
				return true;
			}
		}
#else
		(void)Port;
#endif
		return false;
	}

	/** cmd.exe, for the console fallback when Windows Terminal cannot be used. */
	FString ConsoleShell()
	{
		const FString ComSpec = FPlatformMisc::GetEnvironmentVariable(TEXT("ComSpec"));
		return ComSpec.IsEmpty() ? FString(TEXT("C:/Windows/System32/cmd.exe")) : ComSpec;
	}

	/**
	 * 0 disables the automatic run.py spawn so a hand-started backend wins.
	 * Shares the switch with UTestPlatformSettings::BackendAutoStart: the spawn
	 * happens only while both are on, so an ini-only setup can turn it off too
	 * (see FTestPlatformModule::TryStartBackend).
	 */
	TAutoConsoleVariable<int32> CVarBackendAutoStart(
		TEXT("TestPlatform.BackendAutoStart"),
		1,
		TEXT("Spawn the Python backend automatically when nothing answers on the backend URL (0 disables; the project setting UTestPlatformSettings.BackendAutoStart must also be on)."),
		ECVF_Default);

	/**
	 * 0 hides the frame-rate chip in the top bar.
	 *
	 * The chip is a diagnostic readout, and a screenshot meant to show the panel
	 * should not have a number changing in it. Default 1 because the readout is
	 * what the user asked for; the switch exists so a capture can be clean.
	 */
	TAutoConsoleVariable<int32> CVarFps(
		TEXT("TestPlatform.Fps"),
		1,
		TEXT("Show the live frame-rate chip in the panel's top bar (0 hides it)."),
		ECVF_Default);

	/**
	 * Which implementation draws the panel's weather block (phase B of
	 * Docs/UI-MIGRATION-BRIEF.md): 0 = the Slate cards, 1 = the UMG cards in
	 * Content/TestPlatform/UI. Both stay in the build, so this is a runtime
	 * choice and a missing asset falls back to Slate instead of leaving the
	 * panel without a weather card.
	 */
	TAutoConsoleVariable<int32> CVarUiImpl(
		TEXT("TestPlatform.UiImpl"),
		0,
		TEXT("Weather block implementation: 0 = Slate cards, 1 = UMG cards (Content/TestPlatform/UI)."),
		ECVF_Default);

	/**
	 * Which front end a run shows: -1 = decided by the map the run started on
	 * (L_HoloConfigUi -> the holographic cockpit, any other entry map -> the
	 * native panel), 0 = always the native panel, 1 = always the cockpit.
	 *
	 * The default is the map, because the cockpit is the entry level's own
	 * front end and nothing else in the project should switch to it by accident.
	 */
	TAutoConsoleVariable<int32> CVarHoloUi(
		TEXT("TestPlatform.HoloUi"),
		-1,
		TEXT("Front end: -1 = by start map (L_HoloConfigUi shows the holographic cockpit), 0 = native panel, 1 = holographic cockpit."),
		ECVF_Default);

	/** Time constant of the frame-time EMA: the number stops jittering, still follows a change. */
	constexpr double FrameRateSmoothingSeconds = 0.5;

	/**
	 * Split the resolved backend root URL into the host and port that the run.py
	 * spawn needs. The GET /health probe is an HTTP request to the root URL as-is,
	 * so it does not go through this split. False when the URL has no usable host.
	 */
	bool ParseBackendEndpoint(const FString& Url, FString& OutHost, int32& OutPort)
	{
		OutHost.Reset();
		OutPort = 0;

		FString Rest = Url.TrimStartAndEnd();
		bool bHttps = false;
		const int32 SchemeEnd = Rest.Find(TEXT("://"));
		if (SchemeEnd != INDEX_NONE)
		{
			bHttps = Rest.Left(SchemeEnd).Equals(TEXT("https"), ESearchCase::IgnoreCase);
			Rest = Rest.RightChop(SchemeEnd + 3);
		}
		const int32 PathStart = Rest.Find(TEXT("/"));
		if (PathStart != INDEX_NONE)
		{
			Rest.LeftInline(PathStart);
		}
		if (Rest.IsEmpty())
		{
			return false;
		}

		const int32 PortSep = Rest.Find(TEXT(":"), ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		if (PortSep == INDEX_NONE)
		{
			OutHost = Rest;
			OutPort = bHttps ? 443 : 80;
		}
		else
		{
			OutHost = Rest.Left(PortSep);
			OutPort = FCString::Atoi(*Rest.Mid(PortSep + 1));
		}
		if (OutHost.IsEmpty() || OutPort <= 0 || OutPort > 65535)
		{
			return false;
		}
		if (OutHost.Equals(TEXT("localhost"), ESearchCase::IgnoreCase))
		{
			OutHost = TEXT("127.0.0.1");
		}
		return true;
	}

	bool IsLoopbackHost(const FString& Host)
	{
		return Host == TEXT("127.0.0.1") || Host == TEXT("::1") || Host.StartsWith(TEXT("127."));
	}

	/** Last path segment of a map package: /Game/Maps/L_Entry -> L_Entry. */
	FString LastMapSegment(const FString& MapName)
	{
		int32 Slash = INDEX_NONE;
		if (MapName.FindLastChar(TEXT('/'), Slash))
		{
			return MapName.RightChop(Slash + 1);
		}
		return MapName;
	}

	/**
	 * Removes the PIE world-instance id from a map package name, whether it
	 * arrives as a bare map name or as a full package path: UEDPIE_0_L_Entry ->
	 * L_Entry, /Game/Maps/UEDPIE_12_L_Entry -> /Game/Maps/L_Entry. The id is a
	 * segment prefix of the package's **last** segment only - that is the one
	 * name PIE rewrites (UWorld::RemovePIEPrefix looks for it anywhere because
	 * it also sees the .ObjectName suffix). A folder that happens to contain
	 * UEDPIE_ is therefore left untouched, and a map genuinely called
	 * L_Entry is returned unchanged. The id must be a non-empty run of digits
	 * followed by '_', exactly what the engine writes; anything else is not an
	 * instance id and the name is kept as it is.
	 */
	FString StripPiePrefix(const FString& MapName)
	{
		const TCHAR* Marker = TEXT("UEDPIE_");
		const int32 MarkerLen = 7;
		const int32 SegmentStart = MapName.Len() - LastMapSegment(MapName).Len();
		if (!MapName.Mid(SegmentStart, MarkerLen).Equals(Marker, ESearchCase::CaseSensitive))
		{
			return MapName;
		}
		int32 IdEnd = SegmentStart + MarkerLen;
		while (IdEnd < MapName.Len() && FChar::IsDigit(MapName[IdEnd]))
		{
			++IdEnd;
		}
		if (IdEnd == SegmentStart + MarkerLen || IdEnd + 1 >= MapName.Len()
			|| MapName[IdEnd] != TEXT('_'))
		{
			return MapName;
		}
		FString Name = MapName;
		Name.RemoveAt(SegmentStart, IdEnd + 1 - SegmentStart);
		return Name;
	}

	/**
	 * Pure, zero-UObject Slate loading screen rendered on UE's dedicated Slate
	 * loading thread (IGameMoviePlayer) during the final OpenLevel world swap.
	 * Safe across GameThread stalls: uses only FCoreStyle brushes/fonts.
	 */
	TSharedRef<SWidget> BuildHoloLoadingScreenWidget(
		const FString& Title,
		const FString& Subtitle,
		TSharedPtr<STextBlock>* OutSubtitleWidget = nullptr)
	{
		const FLinearColor BgColor = FLinearColor::FromSRGBColor(FColor(4, 11, 22, 255));
		const FLinearColor CardColor = FLinearColor::FromSRGBColor(FColor(7, 19, 36, 245));
		const FLinearColor BorderColor = FLinearColor::FromSRGBColor(FColor(34, 211, 238, 200));
		const FLinearColor TitleColor = FLinearColor::FromSRGBColor(FColor(230, 252, 255, 255));
		const FLinearColor SubColor = FLinearColor::FromSRGBColor(FColor(148, 216, 234, 230));
		const FSlateBrush* WhiteBrush = FCoreStyle::Get().GetBrush("WhiteBrush");

		TSharedPtr<STextBlock> SubtitleBlock;
		TSharedRef<SWidget> Root = SNew(SBorder)
			.BorderImage(WhiteBrush)
			.BorderBackgroundColor(BgColor)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(WhiteBrush)
				.BorderBackgroundColor(BorderColor)
				.Padding(FMargin(1.5f))
				[
					SNew(SBorder)
					.BorderImage(WhiteBrush)
					.BorderBackgroundColor(CardColor)
					.Padding(FMargin(36.f, 26.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						.HAlign(HAlign_Center)
						.Padding(FMargin(0.f, 0.f, 0.f, 16.f))
						[
							SNew(SCircularThrobber)
							.NumPieces(8)
							.Period(0.9f)
							.Radius(22.f)
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.HAlign(HAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Title))
							.Font(FCoreStyle::GetDefaultFontStyle("Bold", 18))
							.ColorAndOpacity(FSlateColor(TitleColor))
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.HAlign(HAlign_Center)
						.Padding(FMargin(0.f, 8.f, 0.f, 0.f))
						[
							SAssignNew(SubtitleBlock, STextBlock)
							.Text(FText::FromString(Subtitle))
							.Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
							.ColorAndOpacity(FSlateColor(SubColor))
						]
					]
				]
			];
		if (OutSubtitleWidget != nullptr)
		{
			*OutSubtitleWidget = SubtitleBlock;
		}
		return Root;
	}

	/** The config-driven whitelist, with the shipped entry level as the fallback. */
	TArray<FString> LoadEntryMaps()
	{
		TArray<FString> Maps;
		if (const UTestPlatformSettings* Settings = GetDefault<UTestPlatformSettings>())
		{
			for (const FString& Map : Settings->EntryMaps)
			{
				const FString Trimmed = Map.TrimStartAndEnd();
				if (!Trimmed.IsEmpty())
				{
					Maps.AddUnique(Trimmed);
				}
			}
		}
		if (Maps.Num() == 0)
		{
			Maps.Add(UTestPlatformSettings::DefaultEntryMap);
		}
		return Maps;
	}
}

void FTestPlatformModule::StartupModule()
{
	UE_LOG(LogTestPlatform, Log, TEXT("CARLA test platform runtime module started"));
	GModuleInstance = this;
	ModuleAlive = MakeShared<TAtomic<bool>>(true);

	// Bypass any local system HTTP proxy (e.g. 127.0.0.1:11888 VPN/Clash) for
	// loopback backend requests so GET /sessions/current & POST /ego talk
	// directly to 127.0.0.1:8765 without proxy hops or empty-reply failures.
	FPlatformMisc::SetEnvironmentVar(TEXT("NO_PROXY"), TEXT("127.0.0.1,localhost,::1"));
	FPlatformMisc::SetEnvironmentVar(TEXT("no_proxy"), TEXT("127.0.0.1,localhost,::1"));
	FHttpModule::Get().SetProxyAddress(TEXT(""));

	// The panel belongs to the entry level, so the map gate is read here once:
	// this is a launch-time decision, like the backend URL.
	bForceUI = FParse::Param(FCommandLine::Get(), TEXT("TestPlatformForceUI"));
	EntryMaps = LoadEntryMaps();
	UE_LOG(LogTestPlatform, Log,
		TEXT("panel gate: entry maps [%s]%s"),
		*FString::Join(EntryMaps, TEXT(", ")),
		bForceUI ? TEXT(", forced on by -TestPlatformForceUI") : TEXT(""));

	RuntimeHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FTestPlatformModule::TickRuntime), 0.f);
	PollHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FTestPlatformModule::TickSessionPoll), 0.2f);

	// A PIE session's objects are marked garbage and then checked for stale
	// references inside UEditorEngine::EndPlayMap, before any ticker runs, so
	// the release hangs off the engine's own PIE-ended delegate.
	PIEEndedHandle = FWorldDelegates::OnPIEEnded.AddRaw(
		this, &FTestPlatformModule::OnPIEEnded);
	PreLoadMapHandle = FCoreUObjectDelegates::PreLoadMap.AddRaw(
		this, &FTestPlatformModule::OnPreLoadMap);
	PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddRaw(
		this, &FTestPlatformModule::OnPostLoadMapWithWorld);

	// 1. AsyncLoadingScreen / MoviePlayer pattern: show the holographic startup
	//    loading screen from the very first frame the game window opens.
	if (!IsRunningDedicatedServer() && !IsRunningCommandlet() && IsMoviePlayerEnabled())
	{
		if (IGameMoviePlayer* MoviePlayer = GetMoviePlayer())
		{
			PrepareLoadingScreenHandle = MoviePlayer->OnPrepareLoadingScreen().AddRaw(
				this, &FTestPlatformModule::OnPrepareStartupLoadingScreen);
		}
	}
	// 2. Parallel startup: in -game / packaged client runs, launch the Python
	//    backend immediately at module startup so it boots in parallel while UE
	//    loads the default Town10HD_Opt map (~15-20 s saved, zero idle wait).
	if (!IsRunningDedicatedServer() && !IsRunningCommandlet()
		&& (!GIsEditor || FParse::Param(FCommandLine::Get(), TEXT("game"))))
	{
		TryStartBackend(/*bImmediate=*/true);
	}

	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.Panel")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.Panel"),
			TEXT("Show/hide the test platform UI (0 hides)."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				FTestPlatformModule* Module = GModuleInstance;
				if (!Module)
				{
					return;
				}
				const bool bShow = Args.Num() == 0 ? !Module->IsPanelShown() : Args[0] != TEXT("0");
				if (bShow)
				{
					Module->ShowPanel();
				}
				else
				{
					Module->HidePanel();
				}
			}));
	}
	// Same action as the 「启动后端」 button (the button calls StartBackendNow too),
	// exposed so the launch path can be exercised without a click.
	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.StartBackend")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.StartBackend"),
			TEXT("Start the Python backend in a visible terminal window if it is not already answering."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				FTestPlatformModule* Module = GModuleInstance;
				if (!Module)
				{
					return;
				}
				FString Error;
				if (Module->StartBackendNow(Error))
				{
					UE_LOG(LogTestPlatform, Log,
						TEXT("TestPlatform.StartBackend: probing /health before spawning %s"),
						*FTestPlatformModule::GetPanelUrl());
				}
				else
				{
					UE_LOG(LogTestPlatform, Warning,
						TEXT("TestPlatform.StartBackend: %s"), *Error);
				}
			}));
	}
	// Same action as clicking a weather chip, so the selection path can be
	// exercised without a click.
	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.SelectWeather")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.SelectWeather"),
			TEXT("Select a weather preset by catalog id (e.g. TestPlatform.SelectWeather custom), exactly as clicking its chip does."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				FTestPlatformModule* Module = GModuleInstance;
				if (!Module || Args.Num() == 0)
				{
					return;
				}
				Module->SelectWeatherFromConsole(Args[0]);
			}));
	}
	// TestPlatform.UiImpl changes what the panel shows, so the cvar has to reach
	// it. The callback can fire before any panel exists (the launch line below
	// sets it that early); EnsureUI applies the value again when one is created.
	CVarUiImpl->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([](IConsoleVariable* /*Var*/)
	{
		if (FTestPlatformModule* Module = GModuleInstance)
		{
			Module->ApplyWeatherUiImpl();
		}
	}));
	// The launch line is the unattended path: a 0.5 fps -game window does not
	// take typed console input (Docs/UE-PLAYBOOK.md), so the two switches that
	// decide what the weather block looks like are readable from the command line.
	int32 UiImplFromCommandLine = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("TestPlatformUiImpl="), UiImplFromCommandLine))
	{
		CVarUiImpl->Set(UiImplFromCommandLine, ECVF_SetByCommandline);
		UE_LOG(LogTestPlatform, Log, TEXT("weather UI: -TestPlatformUiImpl=%d"), UiImplFromCommandLine);
	}
	if (FParse::Value(FCommandLine::Get(), TEXT("TestPlatformWeather="), StartupWeatherId)
		&& !StartupWeatherId.IsEmpty())
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("weather: -TestPlatformWeather=%s will be selected once the catalog is loaded"),
			*StartupWeatherId);
	}
	// Same action as the run bar's 「返回配置」 / 「收起配置」 button, exposed so the
	// run layout can be exercised without a click: a -game window does not take
	// synthetic mouse input from another process (Slate only routes a press after a
	// real focus change), so a posted WM_LBUTTONDOWN never flips the layout and
	// would make the layout look untestable. This calls the same SetRunExpanded the
	// button's handler calls.
	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.RunLayout")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.RunLayout"),
			TEXT("During a run: 1 re-shows the config region (same as 返回配置), 0 collapses it again (收起配置)."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				FTestPlatformModule* Module = GModuleInstance;
				if (!Module || !Module->UI.IsValid())
				{
					UE_LOG(LogTestPlatform, Warning,
						TEXT("TestPlatform.RunLayout: no panel to act on"));
					return;
				}
				const bool bExpand = Args.Num() > 0 && Args[0] != TEXT("0");
				UE_LOG(LogTestPlatform, Log,
					TEXT("TestPlatform.RunLayout %s"), bExpand ? TEXT("1") : TEXT("0"));
				Module->UI->SetRunExpanded(bExpand);
			}));
	}
	// Same action as the panel's route-hint switch, exposed for the same reason as
	// TestPlatform.RunLayout: a -game window takes no synthetic mouse input from
	// another process, so the switch cannot be clicked from a script.
	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.RouteHint")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.RouteHint"),
			TEXT("Show/hide the ground route hint: 0 hides, 1 shows, no argument toggles. Also tells the backend, like the panel switch."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				FTestPlatformModule* Module = GModuleInstance;
				if (!Module)
				{
					return;
				}
				const bool bShow = Args.Num() == 0 ? !Module->IsRouteHintVisible()
				                                   : Args[0] != TEXT("0");
				Module->SetRouteHintVisible(bShow, true);
			}));
	}
	// Same actions as the cockpit's hotspots, exposed for the same reason as
	// TestPlatform.RunLayout / TestPlatform.RouteHint above: a game window takes
	// no synthetic mouse input from another process, so the cockpit's buttons
	// cannot be clicked from a script and would otherwise be untestable.
	if (IConsoleManager::Get().FindConsoleObject(TEXT("TestPlatform.HoloAction")) == nullptr)
	{
		IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("TestPlatform.HoloAction"),
			TEXT("Invoke a holographic cockpit hotspot exactly as clicking it does, then dump the cockpit's live text to the log. ")
			TEXT("Actions: Dump, ReloadCatalog, EnterWorld, SelectMap <id>, SelectRoutePreset <i>, ToggleRouteHint, ")
			TEXT("CycleRacingWidth, CycleRouteRenderer, SetRacingWidthMode <world|lane>, SelectVehicle <slot>, ")
			TEXT("SelectWeatherPreset <i>, ResetWeather, WeatherSlider <i> <0..1>, SelectAlgorithm <row>, ")
			TEXT("SelectBehavior <i>, CycleNumberParam <key>, ToggleBoolParam <key>, SelectTraffic <i>, ")
			TEXT("ViewportPan <dx> <dy>, ViewportZoom <delta>, ViewportReset."),
			FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
			{
				if (FTestPlatformModule* Module = GModuleInstance)
				{
					Module->HoloActionFromConsole(Args);
				}
			}));
	}
}

void FTestPlatformModule::HoloActionFromConsole(const TArray<FString>& Args)
{
	if (!bHoloMode || !HoloHost.IsValid())
	{
		UE_LOG(LogTestPlatform, Warning,
			TEXT("TestPlatform.HoloAction: the holographic cockpit is not up (holo mode %s, host %s)"),
			bHoloMode ? TEXT("on") : TEXT("off"),
			HoloHost.IsValid() ? TEXT("yes") : TEXT("no"));
		return;
	}
	if (Args.Num() == 0)
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("TestPlatform.HoloAction: no action given (try Dump)"));
		return;
	}

	const FString Action = Args[0];
	const FString A1 = Args.IsValidIndex(1) ? Args[1] : FString();
	const FString A2 = Args.IsValidIndex(2) ? Args[2] : FString();
	const int32 I1 = FCString::Atoi(*A1);

	UE_LOG(LogTestPlatform, Log, TEXT("TestPlatform.HoloAction %s '%s' '%s'"), *Action, *A1, *A2);

	if (Action == TEXT("Dump"))
	{
		// Nothing to invoke: the dump below is the whole point of this one.
	}
	else if (Action == TEXT("ReloadCatalog"))
	{
		HoloHost->OnReloadCatalog();
	}
	else if (Action == TEXT("EnterWorld"))
	{
		HoloHost->OnEnterWorld();
	}
	else if (Action == TEXT("SelectMap"))
	{
		HoloHost->OnSelectMap(A1);
	}
	else if (Action == TEXT("SelectRoutePreset"))
	{
		HoloHost->OnSelectRoutePreset(I1);
	}
	else if (Action == TEXT("ToggleRouteHint"))
	{
		HoloHost->OnToggleRouteHint();
	}
	else if (Action == TEXT("CycleRacingWidth"))
	{
		HoloHost->OnCycleRacingWidth();
	}
	else if (Action == TEXT("CycleRouteRenderer"))
	{
		HoloHost->OnCycleRouteRenderer();
	}
	else if (Action == TEXT("SetRacingWidthMode"))
	{
		HoloHost->OnSetRacingWidthMode(A1 != TEXT("lane"));
	}
	else if (Action == TEXT("SelectVehicle"))
	{
		HoloHost->OnSelectVehicle(I1);
	}
	else if (Action == TEXT("SelectWeatherPreset"))
	{
		HoloHost->OnSelectWeatherPreset(I1);
	}
	else if (Action == TEXT("ResetWeather"))
	{
		HoloHost->OnResetWeather();
	}
	else if (Action == TEXT("WeatherSlider"))
	{
		// A drag is two calls: the knob moves while the button is down and the
		// value is committed once on release.
		HoloHost->OnWeatherSliderMoved(I1, FCString::Atof(*A2));
		HoloHost->OnWeatherSliderReleased(I1);
	}
	else if (Action == TEXT("SelectAlgorithm"))
	{
		HoloHost->OnSelectAlgorithm(I1);
	}
	else if (Action == TEXT("SelectBehavior"))
	{
		HoloHost->OnSelectBehavior(I1);
	}
	else if (Action == TEXT("CycleNumberParam"))
	{
		HoloHost->OnCycleNumberParam(A1);
	}
	else if (Action == TEXT("ToggleBoolParam"))
	{
		HoloHost->OnToggleBoolParam(A1);
	}
	else if (Action == TEXT("SelectTraffic"))
	{
		HoloHost->OnSelectTraffic(I1);
	}
	else if (Action == TEXT("ViewportPan"))
	{
		HoloHost->OnViewportPan(FVector2D(FCString::Atof(*A1), FCString::Atof(*A2)));
	}
	else if (Action == TEXT("ViewportZoom"))
	{
		HoloHost->OnViewportZoom(FCString::Atof(*A1));
	}
	else if (Action == TEXT("ViewportReset"))
	{
		HoloHost->OnViewportReset();
	}
	else if (Action == TEXT("OpenVehicleCustomizer"))
	{
		HoloHost->EnterVehicleCustomizer();
	}
	else if (Action == TEXT("CloseVehicleCustomizer"))
	{
		HoloHost->ExitVehicleCustomizer();
	}
	else if (Action == TEXT("VehicleCustomizerTab"))
	{
		HoloHost->SetVehicleCustomizerTab(I1);
	}
	else
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("TestPlatform.HoloAction: unknown action '%s'"), *Action);
		return;
	}

	HoloHost->DumpStateToLog();
}

void FTestPlatformModule::OnPIEEnded(UGameInstance* EndedInstance)
{
	// UEditorEngine::EndPlayMap marks every PIE world and game instance as
	// garbage right after this delegate, collects, and then asserts when one of
	// them is still reachable. A TStrongObjectPtr in a host that outlives the
	// session is exactly such a reference, and nothing ticks in between -- so
	// the release has to happen here.
	UGameViewportClient* ViewportClient = (GEngine != nullptr) ? GEngine->GameViewport : nullptr;
	if (ViewportClient != nullptr && bPanelAdded)
	{
		// Take off what was actually added, and never through EnsureShell(): that
		// would build a fresh widget whose outer is the game instance that is
		// about to be collected.
		if (bHoloMode && HoloHost.IsValid())
		{
			if (TSharedPtr<SWidget> Shell = HoloHost->BuiltShell())
			{
				ViewportClient->RemoveViewportWidgetContent(Shell.ToSharedRef());
			}
		}
		else if (UI.IsValid())
		{
			ViewportClient->RemoveViewportWidgetContent(UI.ToSharedRef());
		}
	}
	if (HoloHost.IsValid())
	{
		HoloHost->Detach();
		HoloHost.Reset();
	}
	DestroySensorRig(/*bNotifyBackend=*/false);
	if (UI.IsValid())
	{
		UI->ReleaseWorldObjects();
	}
	bPanelAdded = false;
	if (StartupBarrierOverlay.IsValid() && CachedViewportClient.IsValid())
	{
		CachedViewportClient->RemoveViewportWidgetContent(StartupBarrierOverlay.ToSharedRef());
	}
	StartupBarrierOverlay.Reset();
	StartupBarrierStatusText.Reset();
	bStartupBarrierDismissed = false;
	StartupBarrierShownAt = 0.0;
	CachedViewportClient.Reset();
	LockedWindow.Reset();
	++MapPreloadSerial;
	bMapPreloading = false;
	MapPreloadingId.Reset();
	MapPreloadingPackagePath.Reset();
	MapPreloadProgress = 0.f;
	PreloadedMapPackage.Reset();
	UE_LOG(LogTestPlatform, Log,
		TEXT("PIE ended (%s): released the cockpit widget, the panel's world objects and the viewport binding before the session is collected"),
		*GetNameSafe(EndedInstance));
	GLog->Flush();
}

FString FTestPlatformModule::ResolveMapPackagePath(const FString& MapId) const
{
	const FString Clean = MapId.TrimStartAndEnd();
	if (Clean.IsEmpty())
	{
		return FString();
	}
	if (Clean.StartsWith(TEXT("/Game/")))
	{
		return FPackageName::DoesPackageExist(Clean) ? Clean : FString();
	}
	const FString Candidates[] = {
		FString::Printf(TEXT("/Game/Carla/Maps/%s_Opt"), *Clean),
		FString::Printf(TEXT("/Game/Carla/Maps/%s"), *Clean),
		FString::Printf(TEXT("/Game/Carla/Maps/%s/%s"), *Clean, *Clean),
	};
	for (const FString& Candidate : Candidates)
	{
		if (FPackageName::DoesPackageExist(Candidate))
		{
			return Candidate;
		}
	}
	return FString();
}

void FTestPlatformModule::PreloadMapPackageAsync(
	const FString& MapId, TFunction<void(bool /*bPreloaded*/)> OnDone)
{
	const uint64 Serial = ++MapPreloadSerial;
	PreloadedMapPackage.Reset();

	// Already on the requested map: skip LoadPackageAsync completely.
	auto NormalizeMapKey = [](const FString& Name) -> FString
	{
		FString S = StripPiePrefix(LastMapSegment(Name));
		if (S.EndsWith(TEXT("_Opt"), ESearchCase::IgnoreCase))
		{
			S.LeftChopInline(4);
		}
		return S.ToLower();
	};
	if (!LastRuntimeMapId.IsEmpty() && NormalizeMapKey(LastRuntimeMapId) == NormalizeMapKey(MapId))
	{
		bMapPreloading = false;
		MapPreloadingId.Reset();
		MapPreloadingPackagePath.Reset();
		MapPreloadProgress = 1.f;
		if (OnDone)
		{
			OnDone(false);
		}
		return;
	}

	const FString PkgPath = ResolveMapPackagePath(MapId);
	if (PkgPath.IsEmpty())
	{
		bMapPreloading = false;
		MapPreloadingId.Reset();
		MapPreloadingPackagePath.Reset();
		MapPreloadProgress = 1.f;
		UE_LOG(LogTestPlatform, Log,
			TEXT("async map preload skipped: no local .umap package resolved for %s"), *MapId);
		if (OnDone)
		{
			OnDone(false);
		}
		return;
	}

	bMapPreloading = true;
	MapPreloadingId = MapId;
	MapPreloadingPackagePath = PkgPath;
	MapPreloadProgress = 0.02f;
	UE_LOG(LogTestPlatform, Log,
		TEXT("async map preload started: %s -> %s (serial %llu)"),
		*MapId, *PkgPath, Serial);
	GLog->Flush();

	LoadPackageAsync(
		PkgPath,
		FLoadPackageAsyncDelegate::CreateLambda(
			[this, Alive = ModuleAlive, Serial, MapId, PkgPath, OnDone = MoveTemp(OnDone)](
				const FName& /*PkgName*/, UPackage* LoadedPackage, EAsyncLoadingResult::Type Result) mutable
			{
				if (!Alive.IsValid() || !(*Alive))
				{
					return;
				}
				if (Serial != MapPreloadSerial)
				{
					UE_LOG(LogTestPlatform, Log,
						TEXT("async map preload superseded: %s (serial %llu != %llu)"),
						*MapId, Serial, MapPreloadSerial);
					return;
				}
				bMapPreloading = false;
				MapPreloadProgress = 1.f;
				if (Result == EAsyncLoadingResult::Succeeded && LoadedPackage != nullptr)
				{
					// Keep the package warm in memory across the brief HTTP -> RPC
					// roundtrip; OnPreLoadMap releases it right as OpenLevel starts.
					PreloadedMapPackage.Reset(LoadedPackage);
					UE_LOG(LogTestPlatform, Log,
						TEXT("async map preload complete: %s (%s)"), *MapId, *PkgPath);
				}
				else
				{
					PreloadedMapPackage.Reset();
					UE_LOG(LogTestPlatform, Warning,
						TEXT("async map preload finished with result %d for %s (%s); continuing with load_world"),
						static_cast<int32>(Result), *MapId, *PkgPath);
				}
				GLog->Flush();
				if (OnDone)
				{
					OnDone(Result == EAsyncLoadingResult::Succeeded);
				}
			}),
		/*InPackagePriority=*/100,
		PKG_ContainsMap);
}

void FTestPlatformModule::OnPrepareStartupLoadingScreen()
{
	if (IsRunningDedicatedServer() || !IsMoviePlayerEnabled())
	{
		return;
	}
	if (IGameMoviePlayer* MoviePlayer = GetMoviePlayer())
	{
		FLoadingScreenAttributes LoadingScreen;
		LoadingScreen.bAutoCompleteWhenLoadingCompletes = true;
		LoadingScreen.bMoviesAreSkippable = false;
		LoadingScreen.MinimumLoadingScreenDisplayTime = 0.0f;
		LoadingScreen.WidgetLoadingScreen = BuildHoloLoadingScreenWidget(
			TEXT("CARLA 全息仿真座舱 · 正在启动"),
			TEXT("正在加载默认场景 Town10HD 并同步初始化仿真后端…"));
		MoviePlayer->SetupLoadingScreen(LoadingScreen);
	}
}

void FTestPlatformModule::OnPreLoadMap(const FString& MapName)
{
	// Release strong reference and invalidate any in-flight async preload so it
	// cannot repopulate PreloadedMapPackage after OpenLevel has started.
	++MapPreloadSerial;
	bMapPreloading = false;
	PreloadedMapPackage.Reset();

	if (IsRunningDedicatedServer() || !IsMoviePlayerEnabled())
	{
		return;
	}
	// Strip URL query suffix (e.g. "/Game/Carla/Maps/Town10HD_Opt?Name=Player").
	// Skip only empty shell entry maps (L_HoloConfigUi / L_TestPlatformEntry).
	FString CleanMapName = MapName;
	int32 QueryIdx = INDEX_NONE;
	if (CleanMapName.FindChar(TEXT('?'), QueryIdx))
	{
		CleanMapName.LeftInline(QueryIdx);
	}
	if (IsEmptyEntryMap(CleanMapName))
	{
		return;
	}
	IGameMoviePlayer* MoviePlayer = GetMoviePlayer();
	if (MoviePlayer == nullptr)
	{
		return;
	}
	FString Label = StripPiePrefix(LastMapSegment(CleanMapName));
	if (Label.EndsWith(TEXT("_Opt"), ESearchCase::IgnoreCase))
	{
		Label.LeftChopInline(4);
	}
	if (Label.IsEmpty())
	{
		Label = TEXT("CARLA");
	}
	const bool bIsInitialStartup = !bGateDecided;
	const FString Title = bIsInitialStartup
		? FString::Printf(TEXT("CARLA 全息仿真座舱 · 正在加载 %s"), *Label)
		: FString::Printf(TEXT("正在切换 CARLA 场景 · %s"), *Label);
	const FString Subtitle = bIsInitialStartup
		? TEXT("正在并行启动仿真后端与加载默认场景，完成后直接进入座舱…")
		: TEXT("资产已预加载至内存，正在完成场景实例化与物理注册…");

	FLoadingScreenAttributes LoadingScreen;
	LoadingScreen.bAutoCompleteWhenLoadingCompletes = true;
	LoadingScreen.bMoviesAreSkippable = false;
	LoadingScreen.MinimumLoadingScreenDisplayTime = 0.0f;
	LoadingScreen.WidgetLoadingScreen = BuildHoloLoadingScreenWidget(Title, Subtitle);
	MoviePlayer->SetupLoadingScreen(LoadingScreen);
}

void FTestPlatformModule::OnPostLoadMapWithWorld(UWorld* LoadedWorld)
{
	(void)LoadedWorld;
	PreloadedMapPackage.Reset();
}

void FTestPlatformModule::EnsureStartupBarrier(UGameViewportClient* ViewportClient)
{
	if (bStartupBarrierDismissed || ViewportClient == nullptr || StartupBarrierOverlay.IsValid())
	{
		return;
	}
	// Lyra CommonLoadingScreen pattern: hold a visually identical top-most
	// overlay (ZOrder=10000) across the brief post-map backend handshake + ego
	// spawn window so the user never sees an uninitialized world or partial UI.
	StartupBarrierShownAt = FPlatformTime::Seconds();
	StartupBarrierOverlay = BuildHoloLoadingScreenWidget(
		TEXT("CARLA 全息仿真座舱 · 正在同步仿真世界"),
		TEXT("场景已就绪，正在等待仿真后端启动与握手…"),
		&StartupBarrierStatusText);
	ViewportClient->AddViewportWidgetContent(StartupBarrierOverlay.ToSharedRef(), 10000);
	UE_LOG(LogTestPlatform, Log,
		TEXT("startup readiness barrier mounted (ZOrder=10000); waiting for backend + initial preview"));
}

void FTestPlatformModule::UpdateStartupBarrier(UGameViewportClient* ViewportClient)
{
	if (bStartupBarrierDismissed || !StartupBarrierOverlay.IsValid())
	{
		return;
	}
	if (UI.IsValid() && StartupBarrierStatusText.IsValid())
	{
		StartupBarrierStatusText->SetText(FText::FromString(UI->GetStartupBarrierSubtitle()));
	}
	if (UI.IsValid() && UI->IsInitialPreviewReady())
	{
		DismissStartupBarrier(ViewportClient, TEXT("backend handshake and initial preview ready"));
		return;
	}
	if (UI.IsValid() && UI->IsBackendGateFailed())
	{
		DismissStartupBarrier(ViewportClient, TEXT("backend gate reported failure"));
		return;
	}
	// Safety cap (25 s): never trap the user behind the barrier if Python cannot start.
	constexpr double kStartupBarrierMaxSeconds = 25.0;
	if (StartupBarrierShownAt > 0.0
		&& (FPlatformTime::Seconds() - StartupBarrierShownAt) >= kStartupBarrierMaxSeconds)
	{
		DismissStartupBarrier(ViewportClient, TEXT("safety timeout reached"));
	}
}

void FTestPlatformModule::DismissStartupBarrier(
	UGameViewportClient* ViewportClient, const TCHAR* Reason)
{
	if (bStartupBarrierDismissed)
	{
		return;
	}
	bStartupBarrierDismissed = true;
	if (StartupBarrierOverlay.IsValid())
	{
		UGameViewportClient* TargetViewport = ViewportClient != nullptr
			? ViewportClient
			: CachedViewportClient.Get();
		if (TargetViewport != nullptr)
		{
			TargetViewport->RemoveViewportWidgetContent(StartupBarrierOverlay.ToSharedRef());
		}
		StartupBarrierOverlay.Reset();
	}
	StartupBarrierStatusText.Reset();
	UE_LOG(LogTestPlatform, Log,
		TEXT("startup readiness barrier dismissed (%.1f s): %s"),
		StartupBarrierShownAt > 0.0 ? (FPlatformTime::Seconds() - StartupBarrierShownAt) : 0.0,
		Reason);
	GLog->Flush();
}

void FTestPlatformModule::ShutdownModule()
{
	if (ModuleAlive.IsValid())
	{
		*ModuleAlive = false;
	}
	if (PollRequest.IsValid())
	{
		PollRequest->OnProcessRequestComplete().Unbind();
		PollRequest->CancelRequest();
		PollRequest.Reset();
	}
	if (BackendProbeRequest.IsValid())
	{
		BackendProbeRequest->OnProcessRequestComplete().Unbind();
		BackendProbeRequest->CancelRequest();
		BackendProbeRequest.Reset();
	}
	if (LidarPollRequest.IsValid())
	{
		LidarPollRequest->OnProcessRequestComplete().Unbind();
		LidarPollRequest->CancelRequest();
		LidarPollRequest.Reset();
	}
	bPollInFlight = false;
	bBackendProbeInFlight = false;
	bLidarPollInFlight = false;
	RouteHintApi.Reset();
	RouteViewRectApi.Reset();

	if (PIEEndedHandle.IsValid())
	{
		FWorldDelegates::OnPIEEnded.Remove(PIEEndedHandle);
		PIEEndedHandle.Reset();
	}
	if (PreLoadMapHandle.IsValid())
	{
		FCoreUObjectDelegates::PreLoadMap.Remove(PreLoadMapHandle);
		PreLoadMapHandle.Reset();
	}
	if (PostLoadMapHandle.IsValid())
	{
		FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
		PostLoadMapHandle.Reset();
	}
	if (PrepareLoadingScreenHandle.IsValid() && IsMoviePlayerEnabled())
	{
		if (IGameMoviePlayer* MoviePlayer = GetMoviePlayer())
		{
			MoviePlayer->OnPrepareLoadingScreen().Remove(PrepareLoadingScreenHandle);
		}
		PrepareLoadingScreenHandle.Reset();
	}
	DismissStartupBarrier(nullptr, TEXT("module shutdown"));
	DestroySensorRig(/*bNotifyBackend=*/false);
	++MapPreloadSerial;
	bMapPreloading = false;
	PreloadedMapPackage.Reset();
	for (FTSTicker::FDelegateHandle* Handle : { &RuntimeHandle, &PollHandle })
	{
		if (Handle->IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(*Handle);
			Handle->Reset();
		}
	}
	if (UI.IsValid())
	{
		if (UGameViewportClient* ViewportClient = (GEngine ? GEngine->GameViewport : nullptr))
		{
			if (bPanelAdded)
			{
				RemoveUIWidgetFrom(ViewportClient);
				bPanelAdded = false;
			}
		}
	}
	if (HoloHost.IsValid())
	{
		HoloHost->Detach();
		HoloHost.Reset();
	}
	LockedWindow.Reset();
	if (ACameraActor* Camera = CameraActor.Get())
	{
		Camera->Destroy();
	}
	CameraActor.Reset();
	UI.Reset();
	LastSessionPollAt = 0.0;
	GModuleInstance = nullptr;
}

FString FTestPlatformModule::GetPanelUrl()
{
	return FTestPlatformApi::RootUrl();
}

void FTestPlatformModule::ApplyWeatherUiImpl()
{
	if (UI.IsValid())
	{
		UI->SetWeatherUiImpl(CVarUiImpl.GetValueOnGameThread() != 0);
	}
}

void FTestPlatformModule::SelectWeatherFromConsole(const FString& WeatherId)
{
	if (UI.IsValid() && !WeatherId.IsEmpty())
	{
		UI->SelectWeather(WeatherId);
	}
}

// ---------------------------------------------------------------------- //
// UI hosting
// ---------------------------------------------------------------------- //
void FTestPlatformModule::EnsureUI(UGameViewportClient* ViewportClient)
{
	if (bPanelAdded || ViewportClient == nullptr)
	{
		return;
	}
	if (!UI.IsValid())
	{
		SAssignNew(UI, STestPlatformUI);
		UI->OnPan = [this](FVector2D Delta) { CameraRig.AddUserPan(Delta); };
		UI->OnZoom = [this](float Delta) { CameraRig.AddUserZoom(Delta); };
		UI->OnResetView = [this]() { CameraRig.ResetUserView(); };
		UI->OnVehicleInspectMode = [this](bool bInspecting)
		{
			if (bInspecting)
			{
				CameraRig.EnterVehicleInspect(0.8f);
			}
			else
			{
				CameraRig.EnterPreview(0.8f);
			}
		};
		UI->OnRuntimeCameraMode = [this](int32 CameraMode)
		{
			// 0=3RD, 1=1ST, 2=BEV, 3=4CH, 4=LiDAR, 5=SEG
			ActiveRuntimeCameraMode = FMath::Clamp(CameraMode, 0, 5);
			const bool bTight = (ActiveRuntimeCameraMode == 1 || ActiveRuntimeCameraMode == 5);
			CameraRig.SetFollowTight(bTight);
			CameraRig.EnterFollow(0.35f);
			SetBackendLidarEnabled(ActiveRuntimeCameraMode == 4);
			// Force immediate refresh on sensor modes when switched in.
			LastPipCaptureAt = 0.0;
			LastSegCaptureAt = 0.0;
			LastLidarScanAt = 0.0;
			LastLidarPollAt = 0.0;
			if (HoloHost.IsValid())
			{
				HoloHost->SetRuntimeSensorFeeds(
					PipRenderTargets[0].Get(), PipRenderTargets[1].Get(),
					PipRenderTargets[2].Get(), PipRenderTargets[3].Get(),
					SegColorTexture.Get(), LastLidarPointCount, LastLidarTotalPoints);
			}
		};
		UI->OnBevOrientChanged = [this](int32 OrientIndex)
		{
			ActiveBevOrient = FMath::Clamp(OrientIndex, 0, 3);
		};
		// The panel's own map requests are what may keep an entry run's panel
		// through a world change; see the map gate in TickRuntime.
		UI->OnPreviewRequest = [this](const FString& MapId)
		{
			// Arm the expectation: this world change is the one the panel asked
			// for, so the entry run keeps its panel through it.
			//
			// The session the request creates is not known yet -- the POST is
			// still in flight -- and that is deliberate: until its answer
			// arrives an error belongs to the session the request replaces,
			// never to this request (see HandleSessionState, B8).
			PreviewSessionId.Reset();
			ExpectedPreviewMap = MapId;
			ExpectedPreviewArmedAt = FPlatformTime::Seconds();
		};
		// A request that never turns into a world change must not stay expected:
		// only a live, requested preview keeps the arm (see the map gate).
		UI->OnPreviewFailed = [this]() { ClearExpectedPreview(TEXT("the preview request failed")); };
		// The POST's answer names the session this request created. That id is
		// what tells an error of *this* request (the load failed) from the late
		// error of the session it replaced (whose death is part of the request,
		// not its verdict) -- see HandleSessionState (B8).
		UI->OnPreviewSessionAck = [this](const FSessionStatus& Status)
		{
			PreviewSessionId = Status.Id;
			// The budget now measures the load itself, not the round trip of the
			// request that started it -- the same budget the panel uses (see
			// STestPlatformUI: the 300 s "never stay in loading forever" guard).
			ExpectedPreviewArmedAt = FPlatformTime::Seconds();
			UE_LOG(LogTestPlatform, Log,
				TEXT("panel gate: the preview request created session %s (state %s); only an error of this session is a verdict on the request"),
				*PreviewSessionId, *Status.State);
			GLog->Flush();
		};
		// The gate's 「重试」 / 「手动启动」 and TestPlatform.StartBackend share this one
		// path.
		UI->OnStartBackend = [this](FString& OutError) { return StartBackendNow(OutError); };
		// The gate also asks *whether* it may start the backend on its own: both
		// switches live here (project setting + cvar), and the answer has to be the
		// same one TryStartBackend uses, or the gate would promise a launch the
		// module then refuses.
		UI->IsBackendAutoStartEnabled = [this]() { return BackendAutoStartEnabled(); };
		UI->GetBackendLogLocation = [this]() { return BackendLogLocation(); };
		UI->IsOnEntryMap = [this]()
		{
			return !LastRuntimeMapId.IsEmpty() && IsEmptyEntryMap(LastRuntimeMapId);
		};
		UI->OnPreloadMapAsync = [this](const FString& MapId, TFunction<void(bool)> OnDone)
		{
			PreloadMapPackageAsync(MapId, MoveTemp(OnDone));
		};
		UI->GetMapPreloadProgress = [this]() { return GetMapPreloadProgress(); };
		// The panel measured the free 3D area of the configuration screen (the
		// catcher's own rect). It goes to the backend, which frames the overview
		// camera inside it -- that is the whole fix for "the route is drawn but
		// covered by the vehicle cards". A private API instance on purpose: the
		// panel's counters belong to its own poll, and this is an occasional
		// fire-and-forget report, not panel state.
		UI->OnViewRectChanged = [this](const FVector4& Rect, const FVector2D& ViewportPx)
		{
			if (!RouteViewRectApi.IsValid())
			{
				RouteViewRectApi = MakeShared<FTestPlatformApi>();
			}
			FVector4 EffectiveRect = Rect;
			FVector2D EffectiveViewport = ViewportPx;
			if (bHoloMode)
			{
				// A headless panel is never laid out, so its catcher never measures
				// and the rect it reports is absent or stale. The cockpit's free 3D
				// band is a constant of the design; the pixel size still has to come
				// from the engine, because the backend's fit is a pixel computation.
				EffectiveRect = FTestPlatformHoloHost::FreeViewRect();
				if (GEngine != nullptr && GEngine->GameViewport != nullptr
					&& GEngine->GameViewport->Viewport != nullptr)
				{
					const FIntPoint Size = GEngine->GameViewport->Viewport->GetSizeXY();
					if (Size.X > 0 && Size.Y > 0)
					{
						EffectiveViewport = FVector2D(Size.X, Size.Y);
						EffectiveRect = FTestPlatformHoloHost::FreeViewRectForViewport(Size);
					}
				}
			}
			RouteViewRectApi->SetRouteViewRect(EffectiveRect, EffectiveViewport,
				[](bool bOk, const FString& Error)
				{
					if (!bOk)
					{
						// Reported, never retried in a loop: the rect is
						// re-measured and re-sent on the next layout change
						// (which is every resize and every chip relabel), so a
						// dropped request heals itself.
						UE_LOG(LogTestPlatform, Verbose,
							TEXT("view rect: report failed (%s)"), *Error);
					}
				});
		};
	}
	// The launch-line switches, applied now that the panel exists: the weather
	// block's implementation and the preset an unattended run wants selected.
	UI->SetStartupWeather(StartupWeatherId);
	UI->SetWeatherUiImpl(CVarUiImpl.GetValueOnGameThread() != 0);

	if (bHoloMode)
	{
		// The holographic cockpit is what the viewport shows. The panel above stays
		// alive as a headless logic object: it owns the HTTP client, the map-load
		// state machine and the gate, and the cockpit drives it (see
		// FTestPlatformHoloHost).
		if (!HoloHost.IsValid())
		{
			HoloHost = MakeShared<FTestPlatformHoloHost>();
		}
		HoloHost->AttachPanel(UI);
		ViewportClient->AddViewportWidgetContent(HoloHost->EnsureShell(), 10);
		UE_LOG(LogTestPlatform, Log,
			TEXT("holographic cockpit added to the game viewport; the native panel stays headless"));
	}
	else
	{
		ViewportClient->AddViewportWidgetContent(UI.ToSharedRef(), 10);
	}
	bPanelAdded = true;
	UE_LOG(LogTestPlatform, Log, TEXT("test platform UI added to the game viewport"));
}

void FTestPlatformModule::RemoveUIWidgetFrom(UGameViewportClient* ViewportClient)
{
	if (ViewportClient == nullptr)
	{
		return;
	}
	if (bHoloMode && HoloHost.IsValid())
	{
		if (TSharedPtr<SWidget> Shell = HoloHost->BuiltShell())
		{
			ViewportClient->RemoveViewportWidgetContent(Shell.ToSharedRef());
		}
	}
	else if (UI.IsValid())
	{
		ViewportClient->RemoveViewportWidgetContent(UI.ToSharedRef());
	}
}

bool FTestPlatformModule::IsHoloMap(const FString& InMapId) const
{
	// Short name, normalised exactly like the gate does: both the legacy
	// L_HoloConfigUi shell and direct Town10HD_Opt startup host the holographic cockpit.
	const FString ShortName = LastMapSegment(StripPiePrefix(InMapId));
	return ShortName.Equals(TEXT("L_HoloConfigUi"), ESearchCase::IgnoreCase)
		|| ShortName.Equals(TEXT("Town10HD_Opt"), ESearchCase::IgnoreCase)
		|| ShortName.Equals(TEXT("Town10HD"), ESearchCase::IgnoreCase);
}

bool FTestPlatformModule::IsEmptyEntryMap(const FString& InMapId) const
{
	const FString ShortName = LastMapSegment(StripPiePrefix(InMapId));
	return ShortName.Equals(TEXT("L_HoloConfigUi"), ESearchCase::IgnoreCase)
		|| ShortName.Equals(TEXT("L_TestPlatformEntry"), ESearchCase::IgnoreCase);
}

#if PLATFORM_WINDOWS
namespace HoloWindowLock
{
	/**
	 * Freeze the cockpit window's size at the OS level.
	 *
	 * The engine's own size limits (min == max, see LockViewportWindow) only
	 * stop the window from *growing*: WM_GETMINMAXINFO adds the OS border to
	 * the max only, so the window can still be shrunk by the border, and a
	 * window with WS_MAXIMIZEBOX can be maximised -- a maximised window
	 * ignores the track size altogether. Both holes are closed here by taking
	 * the sizing frame and the maximise button away from the window.
	 *
	 * Only the window *style* is touched: the window procedure is left alone,
	 * so the engine keeps handling its own messages (no WM_SIZING subclass,
	 * nothing to fight FWindowsApplication over). The client area is put back
	 * to the size it had, because the frame that disappears would otherwise
	 * hand its pixels to the client and the cockpit would stop being the
	 * 1600x900 design surface the artwork and the hotspots are mapped to.
	 *
	 * Returns true when it changed something, so the caller can log it once.
	 */
	bool Freeze(HWND Hwnd, FString& OutDetail)
	{
		if (Hwnd == nullptr)
		{
			return false;
		}
		const LONG Style = ::GetWindowLongW(Hwnd, GWL_STYLE);
		const LONG Frozen = Style & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
		if (Frozen == Style)
		{
			return false; // already frozen
		}
		RECT Outer = { 0, 0, 0, 0 };
		RECT ClientBefore = { 0, 0, 0, 0 };
		if (!::GetWindowRect(Hwnd, &Outer) || !::GetClientRect(Hwnd, &ClientBefore))
		{
			return false;
		}
		const int OuterWidth = Outer.right - Outer.left;
		const int OuterHeight = Outer.bottom - Outer.top;
		const int ClientWidth = ClientBefore.right - ClientBefore.left;
		const int ClientHeight = ClientBefore.bottom - ClientBefore.top;

		::SetWindowLongW(Hwnd, GWL_STYLE, Frozen);

		// The frame that just disappeared handed its pixels to the client, so
		// the new border is measured on the new style and the window is put
		// back to the outer size that keeps the client exactly as it was.
		RECT ClientAfter = { 0, 0, 0, 0 };
		::GetClientRect(Hwnd, &ClientAfter);
		const int BorderWidth = OuterWidth - (ClientAfter.right - ClientAfter.left);
		const int BorderHeight = OuterHeight - (ClientAfter.bottom - ClientAfter.top);
		const int NewOuterWidth = ClientWidth + BorderWidth;
		const int NewOuterHeight = ClientHeight + BorderHeight;
		::SetWindowPos(Hwnd, nullptr, Outer.left, Outer.top, NewOuterWidth, NewOuterHeight,
			SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

		OutDetail = FString::Printf(
			TEXT("took the sizing frame and the maximise button away (style 0x%08X -> 0x%08X); ")
			TEXT("the client stays %dx%d, the outer window %dx%d -> %dx%d"),
			Style, Frozen, ClientWidth, ClientHeight, OuterWidth, OuterHeight,
			NewOuterWidth, NewOuterHeight);
		return true;
	}
}
#endif

void FTestPlatformModule::LockViewportWindow(UGameViewportClient* ViewportClient)
{
	if (ViewportClient == nullptr || !bHoloMode)
	{
		return;
	}
	TSharedPtr<SWindow> Window = ViewportClient->GetWindow();
	if (!Window.IsValid())
	{
		return;
	}
	// Only a window of the game's own may be pinned or style-frozen. In "Play in
	// Viewport" the game viewport lives inside the editor's main window, and
	// mutating Win32 window styles there would strip the editor frame's resize
	// border and maximize button.
	const bool bOwnWindow = !GIsEditor
		|| Window->GetTitle().ToString().Contains(TEXT("NetMode"));
	if (!bOwnWindow)
	{
		if (LockedWindow.Pin() != Window)
		{
			UE_LOG(LogTestPlatform, Log,
				TEXT("window size lock: skipped -- '%s' is not a window of the game's own"),
				*Window->GetTitle().ToString());
			LockedWindow = Window;
		}
		return;
	}
	const EWindowMode::Type WinMode = Window->GetWindowMode();
	if (!GIsEditor && WinMode == EWindowMode::WindowedFullscreen && HoloHost.IsValid())
	{
		// Engine built-in Alt+Enter / F11 defaults to borderless desktop resolution (e.g. 16:10);
		// promote it to true 16:9 exclusive fullscreen immediately.
		HoloHost->EnsureFullscreen16x9();
	}
	const bool bIsFullscreen = (WinMode != EWindowMode::Windowed);
	if (HoloHost.IsValid())
	{
		HoloHost->SyncFullscreenState(bIsFullscreen);
	}
	if (bIsFullscreen || (HoloHost.IsValid() && HoloHost->IsFullscreen16x9Active()))
	{
		// Never freeze window styles or pin min==max while fullscreen or switching resolution.
		Window->SetSizeLimits(FWindowSizeLimits());
		LockedWindow.Reset();
		return;
	}
#if PLATFORM_WINDOWS
	// Every tick, not once: the style can drift (a fullscreen switch puts it
	// back), and the size that is frozen here is the one the artwork and the
	// hotspots are mapped to.
	{
		TSharedPtr<FGenericWindow> Native = Window->GetNativeWindow();
		if (Native.IsValid())
		{
			FString Detail;
			if (HoloWindowLock::Freeze(static_cast<HWND>(Native->GetOSWindowHandle()), Detail))
			{
				UE_LOG(LogTestPlatform, Log, TEXT("window size lock: %s"), *Detail);
				GLog->Flush();
			}
		}
	}
#endif
	if (LockedWindow.Pin() == Window)
	{
		return; // already pinned, and re-pinning would fight a deliberate resize
	}
	const FVector2D SizeInScreen = Window->GetSizeInScreen();
	if (SizeInScreen.X <= 0.0 || SizeInScreen.Y <= 0.0)
	{
		return; // the window has not been shaped yet; the next tick retries
	}
	// The limits are in the units WM_GETMINMAXINFO multiplies by the DPI scale,
	// so divide it back out or the pin would be off by that factor.
	const float DpiScale = FMath::Max(Window->GetDPIScaleFactor(), 0.01f);
	const float Width = static_cast<float>(SizeInScreen.X / DpiScale);
	const float Height = static_cast<float>(SizeInScreen.Y / DpiScale);
	FWindowSizeLimits Limits;
	Limits.SetMinWidth(Width);
	Limits.SetMinHeight(Height);
	Limits.SetMaxWidth(Width);
	Limits.SetMaxHeight(Height);
	Window->SetSizeLimits(Limits);
	LockedWindow = Window;
	UE_LOG(LogTestPlatform, Log,
		TEXT("window size lock: pinned '%s' to %.0fx%.0f (min == max, DPI scale %.2f)"),
		*Window->GetTitle().ToString(), SizeInScreen.X, SizeInScreen.Y, DpiScale);
	GLog->Flush();
}

void FTestPlatformModule::RemovePanelFromViewport(const FString& InMapId, const FString& InReason)
{
	if (!UI.IsValid() || !bPanelAdded)
	{
		return;
	}
	UGameViewportClient* ViewportClient = nullptr;
	if (CachedViewportClient.IsValid())
	{
		ViewportClient = CachedViewportClient.Get();
	}
	else if (GEngine != nullptr)
	{
		ViewportClient = GEngine->GameViewport;
	}
	if (ViewportClient != nullptr)
	{
		RemoveUIWidgetFrom(ViewportClient);
	}
	bPanelAdded = false;
	// The cockpit's shell belonged to that viewport: tear it down so a later
	// re-arm builds a fresh one. bHoloMode itself is a property of the run's
	// start map and stays, so the next EnsureUI shows the cockpit again.
	if (HoloHost.IsValid())
	{
		HoloHost->Detach();
		HoloHost.Reset();
	}
	DestroySensorRig();
	LockedWindow.Reset();
	// The panel owned the cursor and GameAndUI input; give the map back so a
	// browse is not left with a dead mouse pointer.
	ApplyInputMode(false);
	// The only caller is the map gate in TickRuntime: the panel is the front end
	// of an entry level, so a world nobody asked for takes it off the viewport.
	// "removed from the game viewport" alone is untraceable afterwards -- it
	// cannot be told apart from a shutdown, a travel or a second client's
	// load_world, and it names neither the map nor the session it interrupted.
	// So the removal names the map and repeats the gate's own verdict reason.
	FString MapId = InMapId;
	if (MapId.IsEmpty() && ViewportClient != nullptr)
	{
		MapId = WorldMapId(ViewportClient->GetWorld());
	}
	// Short name, normalised exactly like the gate and IsBackendPreviewMap do
	// (LastMapSegment + StripPiePrefix): an operator greps Town05, not
	// /Game/Carla/Maps/Town05, and the PIE instance id is never part of it.
	const FString MapName = MapId.IsEmpty()
		? FString(TEXT("(no world)"))
		: LastMapSegment(StripPiePrefix(MapId));
	const FString Reason = InReason.IsEmpty()
		? FString(TEXT("the gate recorded no verdict for this frame"))
		: InReason;
	// Was the operator still configuring when it went away? The panel is on the
	// viewport in *both* layouts (a run collapses it to the top bar + run bar),
	// so "it was visible" cannot be the criterion -- the run layout is. The
	// latch is set from the polled session state and is true only for `running`
	// and `stopping` (HandleSessionState -> SetPanelRunMode), i.e. while a run
	// is in progress; false means the config screen was up, which is the case
	// worth recording: the world change interrupted someone setting a run up.
	const bool bMidConfiguration = !bRunLayoutActive;
	// `LastSessionState` / `LastPolledSessionId` are the values the last
	// /sessions/current poll produced -- the same snapshot the panel paints, and
	// unlike the widget they are not suppressed while a load is in flight, which
	// is exactly when an external load_world happens. "none" = no session.
	const FString SessionIdText = LastPolledSessionId.IsEmpty()
		? FString(TEXT("none"))
		: LastPolledSessionId;
	UE_LOG(LogTestPlatform, Log,
		TEXT("test platform UI removed: the world changed to %s, which is not an entry map (%s); the panel was %s, session running: %s, state %s, id %s"),
		*MapName,
		*Reason,
		bMidConfiguration ? TEXT("mid-configuration") : TEXT("in a run"),
		bMidConfiguration ? TEXT("no") : TEXT("yes"),
		*LastSessionState,
		*SessionIdText);
	GLog->Flush();
}

FString FTestPlatformModule::WorldMapId(const UWorld* World)
{
	if (World == nullptr)
	{
		return FString();
	}
	const UPackage* Package = World->GetOutermost();
	return StripPiePrefix(Package != nullptr ? Package->GetName() : FString());
}

bool FTestPlatformModule::IsEntryMap(const FString& InMapId) const
{
	// WorldMapId already strips the PIE instance id; doing it again here keeps
	// the whitelist honest for any other caller and for an entry written with a
	// prefix in DefaultGame.ini.
	const FString MapId = StripPiePrefix(InMapId);
	if (MapId.IsEmpty())
	{
		return false;
	}
	const FString ShortName = LastMapSegment(MapId);
	for (const FString& Entry : EntryMaps)
	{
		const FString Candidate = StripPiePrefix(Entry.TrimStartAndEnd());
		if (Candidate.IsEmpty())
		{
			continue;
		}
		if (Candidate.Equals(MapId, ESearchCase::IgnoreCase)
			|| Candidate.Equals(ShortName, ESearchCase::IgnoreCase))
		{
			return true;
		}
		// A path written without the /Game prefix still matches, as long as it
		// ends on a folder boundary.
		if (MapId.Len() > Candidate.Len() && MapId.EndsWith(Candidate, ESearchCase::IgnoreCase)
			&& MapId[MapId.Len() - Candidate.Len() - 1] == TEXT('/'))
		{
			return true;
		}
	}
	return false;
}

bool FTestPlatformModule::IsBackendPreviewMap(const FString& InMapId) const
{
	if (ExpectedPreviewMap.IsEmpty())
	{
		return false;
	}
	// The panel selects a catalog id (Town10HD); the package that lands is
	// /Game/Carla/Maps/Town10HD_Opt (under a UEDPIE_<n>_ prefix when the run is
	// a PIE session). Compare short names, ignoring the PIE instance id, the
	// "_Opt" readability suffix and case.
	auto Normalize = [](const FString& Name)
	{
		FString Short = LastMapSegment(StripPiePrefix(Name));
		Short.ToLowerInline();
		Short.RemoveFromEnd(TEXT("_opt"));
		return Short;
	};
	return Normalize(InMapId) == Normalize(ExpectedPreviewMap);
}

void FTestPlatformModule::ClearExpectedPreview(const TCHAR* Why)
{
	if (ExpectedPreviewMap.IsEmpty())
	{
		return;
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("panel gate: dropping the expected preview %s (%s); only a live, requested preview keeps the panel armed"),
		*ExpectedPreviewMap, Why);
	GLog->Flush();
	ExpectedPreviewMap.Reset();
	// The request's own session goes with the expectation: an error of a
	// session that is no longer the request's must not be able to clear it.
	PreviewSessionId.Reset();
	ExpectedPreviewArmedAt = 0.0;
}

void FTestPlatformModule::SetPanelRunMode(bool bRunning)
{
	if (bRunLayoutActive == bRunning && !RunLayoutState.IsEmpty())
	{
		return;
	}
	const FString PreviousLayout = RunLayoutState;
	RunLayoutState = bRunning ? TEXT("run") : TEXT("config");
	// Log the transition once, with the session state that caused it: this is the
	// line that proves the panel came back after a stop or an error (F2).
	UE_LOG(LogTestPlatform, Log,
		TEXT("panel layout: %s (session state %s, was %s)"),
		bRunning ? TEXT("minimal run state: top bar + run bar, config collapsed")
			: TEXT("config screen restored"),
		*LastSessionState,
		PreviousLayout.IsEmpty() ? TEXT("none") : *PreviousLayout);
	GLog->Flush();
	bRunLayoutActive = bRunning;
	if (!UI.IsValid())
	{
		return;
	}
	// The panel is always present on the viewport; a run only changes its layout.
	// It used to be collapsed as a whole (SetUIVisible(false)) and restored from
	// the *previous* polled state, which is how a stop or an error could leave it
	// gone for the rest of the run.
	UI->SetUIVisible(true);
	UI->SetSessionRunning(bRunning);
}

void FTestPlatformModule::ResetGateForNewSession()
{
	if (!bGateDecided && LastRuntimeMapId.IsEmpty() && !bPanelAdded)
	{
		return; // nothing has run yet (or the reset already happened)
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("panel gate: no game viewport (editor idle or the session ended); gate reset for the next run"));
	GLog->Flush();
	bGateDecided = false;
	bEntryMapArmed = false;
	bEntryFlowLeft = false;
	EntryFlowLeftMapId.Reset();
	bPanelManuallyShown = false;
	RunStartMapId.Reset();
	LastRuntimeMapId.Reset();
	LastGatedMapId.Reset();
	ExpectedPreviewMap.Reset();
	PreviewSessionId.Reset();
	ExpectedPreviewArmedAt = 0.0;
	bPanelAllowed = true;
	// A new run has its own error state; the previous run's must not arm the gate.
	bSessionErrored = false;
	bRunLayoutActive = false;
	RunLayoutState.Reset();
	LastSessionState = TEXT("none");
	CachedLiveEgoPawn.Reset();
	// The widget belonged to that viewport: forget the binding so the next
	// session adds it again, and let the gate own its visibility from scratch.
	bPanelAdded = false;
	if (StartupBarrierOverlay.IsValid() && CachedViewportClient.IsValid())
	{
		CachedViewportClient->RemoveViewportWidgetContent(StartupBarrierOverlay.ToSharedRef());
	}
	StartupBarrierOverlay.Reset();
	StartupBarrierStatusText.Reset();
	bStartupBarrierDismissed = false;
	StartupBarrierShownAt = 0.0;
	CachedViewportClient.Reset();
	// The next run decides its own front end from the map it starts on.
	bHoloMode = false;
	LockedWindow.Reset();
	if (HoloHost.IsValid())
	{
		HoloHost->Detach();
		HoloHost.Reset();
	}
	DestroySensorRig();
	if (UI.IsValid())
	{
		UI->SetUIVisible(true);
	}
}

void FTestPlatformModule::ShowPanel()
{
	// An explicit request (TestPlatform.Panel) outranks the map gate until
	// TestPlatform.Panel 0: the manual equivalent of -TestPlatformForceUI. The
	// automatic path never shows the panel outside an entry-map run.
	bPanelManuallyShown = true;
	if (UGameViewportClient* ViewportClient = (GEngine ? GEngine->GameViewport : nullptr))
	{
		EnsureUI(ViewportClient);
	}
	if (UI.IsValid())
	{
		UI->SetUIVisible(true);
	}
	if (HoloHost.IsValid())
	{
		HoloHost->EnsureShell()->SetVisibility(EVisibility::Visible);
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("test platform UI shown by request on map %s (manual override of the entry-map gate)"),
		*LastGatedMapId);
}

void FTestPlatformModule::HidePanel()
{
	bPanelManuallyShown = false;
	if (UI.IsValid())
	{
		UI->SetUIVisible(false);
	}
	// The cockpit's shell is the visible half of the same request: hiding the
	// panel has to take the cockpit off the screen too, or TestPlatform.Panel 0
	// would silently do nothing in a Holo run.
	if (HoloHost.IsValid())
	{
		if (TSharedPtr<SWidget> Shell = HoloHost->BuiltShell())
		{
			Shell->SetVisibility(EVisibility::Collapsed);
		}
	}
}

void FTestPlatformModule::TogglePanel()
{
	if (IsPanelShown())
	{
		HidePanel();
	}
	else
	{
		ShowPanel();
	}
}

bool FTestPlatformModule::IsPanelShown() const
{
	return bPanelAdded && UI.IsValid() && UI->IsUIVisible();
}

// ---------------------------------------------------------------------- //
// backend auto-start
//
// The client does not know how to start the backend any more. It resolves the
// four values (where it lives, which interpreter, which endpoint) from the
// layers below, writes them to Saved/TestPlatform/backend.json, and runs
// Platform/backend/launch.ps1, which is the only thing that ever execs run.py.
// ---------------------------------------------------------------------- //

FString FTestPlatformModule::BackendConfigPath()
{
	// Saved/ rather than Config/: this is a runtime file an operator of a shipped
	// build edits without repackaging, and Saved/ is where a packaged build may
	// write. It is also outside the project's tracked content.
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(
		FPaths::ProjectSavedDir(), TEXT("TestPlatform/backend.json")));
}

namespace
{
	/**
	 * Reads one string field of the runtime config file. False when the file is
	 * missing or unreadable, or when the key is absent or empty -- an empty value
	 * is "this layer says nothing", which is what lets the next layer decide.
	 */
	bool ReadBackendConfigField(const FString& File, const TCHAR* Key, FString& OutValue)
	{
		OutValue.Reset();
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *File))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			return false;
		}
		FString Value;
		if (!Root->TryGetStringField(Key, Value) || Value.TrimStartAndEnd().IsEmpty())
		{
			return false;
		}
		OutValue = Value.TrimStartAndEnd();
		return true;
	}

	/** Normalises a configured directory the way UE paths are used elsewhere here. */
	FString NormalizeDir(const FString& In)
	{
		FString Dir = In;
		FPaths::CollapseRelativeDirectories(Dir);
		return FPaths::ConvertRelativePathToFull(Dir);
	}

	/** A trimmed environment value, empty when unset. */
	FString ReadEnvString(const TCHAR* Name)
	{
		FString Value = FPlatformMisc::GetEnvironmentVariable(Name);
		Value.TrimStartAndEndInline();
		return Value;
	}

	/**
	 * Repository root: the first ancestor of the open project that holds both
	 * PythonAPI/ and Unreal/. This is the same marker the scripts use. Derived,
	 * never a literal, so a checkout on another drive finds its own root.
	 */
	FString FindRepoRoot()
	{
		FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		for (int32 Depth = 0; Depth < 10; ++Depth)
		{
			if (FPaths::DirectoryExists(FPaths::Combine(Dir, TEXT("PythonAPI")))
				&& FPaths::DirectoryExists(FPaths::Combine(Dir, TEXT("Unreal"))))
			{
				return Dir;
			}
			const FString Parent = FPaths::GetPath(Dir);
			if (Parent.IsEmpty() || Parent == Dir)
			{
				break;
			}
			Dir = Parent;
		}
		return FString();
	}

	/** platform.config.json: TESTPLATFORM_CONFIG, else <repo>/platform.config.json. */
	FString PlatformConfigPath()
	{
		const FString Override = ReadEnvString(EnvPlatformConfig);
		if (!Override.IsEmpty())
		{
			return Override;
		}
		const FString Root = FindRepoRoot();
		return Root.IsEmpty() ? FString() : FPaths::Combine(Root, PlatformConfigFileName);
	}

	/** One non-empty string field of platform.config.json, else false. */
	bool ReadPlatformConfigField(const TCHAR* Key, FString& OutValue)
	{
		OutValue.Reset();
		const FString File = PlatformConfigPath();
		if (File.IsEmpty() || !FPaths::FileExists(File))
		{
			return false;
		}
		return ReadBackendConfigField(File, Key, OutValue);
	}
}

FTestPlatformModule::FBackendLaunch FTestPlatformModule::ResolveBackendLaunch() const
{
	FBackendLaunch Launch;
	const FString ConfigFile = BackendConfigPath();
	const UTestPlatformSettings* Settings = GetDefault<UTestPlatformSettings>();

	// Each key is resolved independently, highest first:
	//   command line > runtime config file > environment > Project Settings >
	//   platform.config.json > built-in default.
	// The rank recorded beside each value is what lets WriteBackendConfigFile
	// decide whether it may rewrite the file: only a value that came from *above*
	// the file may replace what the operator wrote there.
	auto ResolveKey = [&ConfigFile, &Launch](
		const TCHAR* CmdSwitch,
		const TCHAR* FileKey,
		const TCHAR* EnvName,
		const FString& PlatformValue,
		const TCHAR* PlatformLabel,
		const FString& SettingsValue,
		const TCHAR* SettingsLabel,
		const TCHAR* DefaultValue,
		const TCHAR* DefaultLabel,
		bool& bOutFromFile,
		FString& OutValue,
		FString& OutSource,
		int32& OutRank)
	{
		bOutFromFile = false;
		OutValue.Reset();
		OutSource.Reset();
		OutRank = RankUnset;

		FString Cmd;
		if (CmdSwitch != nullptr
			&& FParse::Value(FCommandLine::Get(), CmdSwitch, Cmd)
			&& !Cmd.TrimStartAndEnd().IsEmpty())
		{
			OutValue = Cmd.TrimStartAndEnd();
			OutSource = FString::Printf(TEXT("command line (-%s=)"), CmdSwitch);
			OutRank = RankCommandLine;
			return;
		}
		FString FromFile;
		if (FileKey != nullptr && ReadBackendConfigField(ConfigFile, FileKey, FromFile))
		{
			OutValue = FromFile;
			OutSource = FString::Printf(TEXT("runtime config %s"), *ConfigFile);
			OutRank = RankConfigFile;
			bOutFromFile = true;
			return;
		}
		if (EnvName != nullptr)
		{
			const FString FromEnv = ReadEnvString(EnvName);
			if (!FromEnv.IsEmpty())
			{
				OutValue = FromEnv;
				OutSource = FString::Printf(TEXT("environment %s"), EnvName);
				OutRank = RankEnv;
				return;
			}
		}
		if (!SettingsValue.TrimStartAndEnd().IsEmpty())
		{
			OutValue = SettingsValue.TrimStartAndEnd();
			OutSource = SettingsLabel;
			OutRank = RankProjectSettings;
			return;
		}
		if (!PlatformValue.TrimStartAndEnd().IsEmpty())
		{
			OutValue = PlatformValue.TrimStartAndEnd();
			OutSource = FString::Printf(TEXT("platform.config.json (%s)"), PlatformLabel);
			OutRank = RankPlatformConfig;
			return;
		}
		if (DefaultValue != nullptr)
		{
			OutValue = DefaultValue;
			OutSource = DefaultLabel;
			OutRank = RankDefault;
		}
	};

	const FString ProjectBackendDefault = NormalizeDir(
		FPaths::Combine(FPaths::ProjectDir(), DefaultBackendRelative));
	const FString ProjectMapsDefault = NormalizeDir(
		FPaths::Combine(FPaths::ProjectDir(), DefaultCarlaMapsRelative));
	const FString ProjectRepoDefault = NormalizeDir(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../..")));

	bool bBackendRootFromFile = false;
	bool bCondaRootFromFile = false;
	bool bCondaEnvFromFile = false;
	bool bCarlaRootFromFile = false;
	bool bCarlaMapsDirFromFile = false;

	// platform.config.json values, read once. contentDir is the Content directory
	// the scripts use; the backend wants Content/Carla/Maps, so it is translated
	// here unless an explicit carlaMapsDir is present.
	FString PlatformCondaRoot;
	FString PlatformCondaEnv;
	FString PlatformCarlaRoot;
	FString PlatformCarlaMaps;
	FString PlatformContentDir;
	ReadPlatformConfigField(TEXT("condaRoot"), PlatformCondaRoot);
	ReadPlatformConfigField(TEXT("condaEnv"), PlatformCondaEnv);
	ReadPlatformConfigField(TEXT("carlaRoot"), PlatformCarlaRoot);
	if (!ReadPlatformConfigField(TEXT("carlaMapsDir"), PlatformCarlaMaps) || PlatformCarlaMaps.IsEmpty())
	{
		if (ReadPlatformConfigField(TEXT("contentDir"), PlatformContentDir) && !PlatformContentDir.IsEmpty())
		{
			PlatformCarlaMaps = FPaths::Combine(PlatformContentDir, TEXT("Carla/Maps"));
		}
	}

	// --- backendRoot -------------------------------------------------------
	ResolveKey(
		TEXT("TestPlatformBackendRoot"), TEXT("backendRoot"), nullptr, FString(), TEXT("backendRoot"),
		Settings != nullptr ? Settings->BackendRoot : FString(),
		TEXT("Project Settings (UTestPlatformSettings.BackendRoot)"),
		*ProjectBackendDefault, TEXT("built-in default (project layout)"),
		bBackendRootFromFile, Launch.BackendRoot, Launch.BackendRootSource, Launch.BackendRootRank);

	// --- condaRoot / condaEnv ---------------------------------------------
	// Real configuration keys, not a derivation hidden behind the defaults. Round
	// 19's client read neither of them, so a file naming one environment ran the
	// built-in one and was then rewritten to say so. There is deliberately no
	// built-in default: leaving both unset lets launch.ps1 resolve them.
	ResolveKey(
		TEXT("TestPlatformCondaRoot"), TEXT("condaRoot"), EnvCondaRoot, PlatformCondaRoot, TEXT("condaRoot"),
		Settings != nullptr ? Settings->CondaRoot : FString(),
		TEXT("Project Settings (UTestPlatformSettings.CondaRoot)"),
		nullptr, nullptr,
		bCondaRootFromFile, Launch.CondaRoot, Launch.CondaRootSource, Launch.CondaRootRank);
	ResolveKey(
		TEXT("TestPlatformCondaEnv"), TEXT("condaEnv"), EnvCondaEnv, PlatformCondaEnv, TEXT("condaEnv"),
		Settings != nullptr ? Settings->CondaEnv : FString(),
		TEXT("Project Settings (UTestPlatformSettings.CondaEnv)"),
		nullptr, nullptr,
		bCondaEnvFromFile, Launch.CondaEnv, Launch.CondaEnvSource, Launch.CondaEnvRank);

	// --- carlaRoot / carlaMapsDir -----------------------------------------
	// What app/paths.py reads as CARLA_ROOT / CARLA_MAPS_DIR. The defaults are
	// derived from the open project, so they are right for a copy of the project
	// on another drive instead of naming this machine's absolute paths.
	ResolveKey(
		TEXT("TestPlatformCarlaRoot"), TEXT("carlaRoot"), EnvCarlaRoot, PlatformCarlaRoot, TEXT("carlaRoot"),
		Settings != nullptr ? Settings->CarlaRoot : FString(),
		TEXT("Project Settings (UTestPlatformSettings.CarlaRoot)"),
		*ProjectRepoDefault, TEXT("built-in default (repository layout)"),
		bCarlaRootFromFile, Launch.CarlaRoot, Launch.CarlaRootSource, Launch.CarlaRootRank);
	ResolveKey(
		TEXT("TestPlatformCarlaMapsDir"), TEXT("carlaMapsDir"), EnvCarlaMapsDir, PlatformCarlaMaps,
		TEXT("carlaMapsDir/contentDir"),
		Settings != nullptr ? Settings->CarlaMapsDir : FString(),
		TEXT("Project Settings (UTestPlatformSettings.CarlaMapsDir)"),
		*ProjectMapsDefault, TEXT("built-in default (project layout)"),
		bCarlaMapsDirFromFile, Launch.CarlaMapsDir, Launch.CarlaMapsDirSource,
		Launch.CarlaMapsDirRank);

	// --- pythonExe ---------------------------------------------------------
	// The one value with an extra derivation step, so it is resolved here rather
	// than by ResolveKey: a configured pythonExe outranks condaRoot+condaEnv,
	// which outranks the "python.exe on PATH" that launch.ps1 announces loudly.
	// A *configured* pythonExe is never second-guessed; only a derived one is.
	FString ConfiguredPython;
	if (FParse::Value(FCommandLine::Get(), TEXT("TestPlatformPython="), ConfiguredPython)
		&& !ConfiguredPython.TrimStartAndEnd().IsEmpty())
	{
		Launch.PythonExe = ConfiguredPython.TrimStartAndEnd();
		Launch.PythonExeSource = TEXT("command line (-TestPlatformPython=)");
		Launch.PythonExeRank = RankCommandLine;
	}
	else
	{
		FString FilePython;
		const FString EnvPython = ReadEnvString(EnvPythonExe);
		FString PlatformPython;
		if (ReadBackendConfigField(ConfigFile, TEXT("pythonExe"), FilePython))
		{
			Launch.PythonExe = FilePython;
			Launch.PythonExeSource = FString::Printf(TEXT("runtime config %s (pythonExe)"), *ConfigFile);
			Launch.PythonExeRank = RankConfigFile;
		}
		else if (!EnvPython.IsEmpty())
		{
			Launch.PythonExe = EnvPython;
			Launch.PythonExeSource = FString::Printf(TEXT("environment %s"), EnvPythonExe);
			Launch.PythonExeRank = RankEnv;
		}
		else if (Settings != nullptr && !Settings->PythonExe.TrimStartAndEnd().IsEmpty())
		{
			Launch.PythonExe = Settings->PythonExe.TrimStartAndEnd();
			Launch.PythonExeSource = TEXT("Project Settings (UTestPlatformSettings.PythonExe)");
			Launch.PythonExeRank = RankProjectSettings;
		}
		else if (ReadPlatformConfigField(TEXT("pythonExe"), PlatformPython))
		{
			Launch.PythonExe = PlatformPython;
			Launch.PythonExeSource = TEXT("platform.config.json (pythonExe)");
			Launch.PythonExeRank = RankPlatformConfig;
		}
	}
	if (Launch.PythonExe.IsEmpty())
	{
		// Same derivation launch.ps1 performs, so both agree before the JSON is
		// even written; the source string says it was derived, not configured, and
		// bPythonExeDerived stops WriteBackendConfigFile from freezing it into the
		// file as a `pythonExe` key that would then outrank condaRoot+condaEnv.
		// With neither conda value set, leave the interpreter empty: launch.ps1
		// resolves the same platform.config.json/env/discovery chain (and its
		// built-in last resort) without this module inventing "envs//python.exe".
		if (!Launch.CondaRoot.IsEmpty() && !Launch.CondaEnv.IsEmpty())
		{
			Launch.PythonExe = FPaths::Combine(
				Launch.CondaRoot, FString::Printf(TEXT("envs/%s/python.exe"), *Launch.CondaEnv));
			Launch.PythonExeSource = FString::Printf(
				TEXT("derived from condaRoot+condaEnv (%s + %s)"), *Launch.CondaRoot, *Launch.CondaEnv);
			Launch.bPythonExeDerived = true;
			Launch.PythonExeRank = FMath::Min(Launch.CondaRootRank, Launch.CondaEnvRank);
		}
		else if (!Launch.CondaRoot.IsEmpty())
		{
			Launch.PythonExe = FPaths::Combine(Launch.CondaRoot, TEXT("python.exe"));
			Launch.PythonExeSource = FString::Printf(
				TEXT("derived from condaRoot only (%s)"), *Launch.CondaRoot);
			Launch.bPythonExeDerived = true;
			Launch.PythonExeRank = Launch.CondaRootRank;
		}
		else
		{
			Launch.PythonExeSource = TEXT("unset (no pythonExe or conda pair; run tools/setup.ps1 or set pythonExe in platform.config.json)");
			Launch.PythonExeRank = RankUnset;
			Launch.bPythonExeDerived = true;
		}
	}

	// A file written by an older client carries a derived pythonExe *and* the
	// condaRoot/condaEnv it came from. In that one case the environment name is
	// the operator's intent and the interpreter path is this module's leftovers,
	// so conda wins, and the next write drops the stale key. Only a value on the
	// command line outranks this.
	if (Launch.PythonExeRank == RankConfigFile && bCondaRootFromFile && bCondaEnvFromFile)
	{
		const FString Stale = Launch.PythonExe;
		Launch.PythonExe = FPaths::Combine(
			Launch.CondaRoot, FString::Printf(TEXT("envs/%s/python.exe"), *Launch.CondaEnv));
		Launch.PythonExeSource = FString::Printf(
			TEXT("derived from condaRoot+condaEnv (%s + %s) in the runtime config; the file's own pythonExe (%s) was ignored because that file also names the environment"),
			*Launch.CondaRoot, *Launch.CondaEnv, *Stale);
		Launch.bPythonExeDerived = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend config %s carries both pythonExe and condaRoot+condaEnv; using %s (condaEnv %s) and dropping the stale pythonExe on the next write"),
			*ConfigFile, *Launch.PythonExe, *Launch.CondaEnv);
	}

	// The endpoint is not a launch setting: the HTTP client, the /health probe and
	// the spawned process all have to agree, and -TestPlatformBackend= is the one
	// place that decides it (FTestPlatformApi::RootUrl). The host/port are parsed
	// from it by the caller and travel to launch.ps1 in the JSON.
	return Launch;
}

bool FTestPlatformModule::WriteBackendConfigFile(const FBackendLaunch& Launch, FString& OutError) const
{
	const FString Path = BackendConfigPath();
	const FString Dir = FPaths::GetPath(Path);
	if (!FPaths::DirectoryExists(Dir) && !IFileManager::Get().MakeDirectory(*Dir, /*Tree*/true))
	{
		OutError = FString::Printf(TEXT("无法创建 %s"), *Dir);
		return false;
	}

	// Preserve what the operator wrote. launch.ps1 resolves the same keys, and an
	// operator editing this file in a shipped build is the whole point of it, so
	// the file is *loaded* and only the keys this launch is entitled to set are
	// replaced. A key that is present with a non-empty value stays exactly as it
	// is unless the command line outranked the file for it this launch -- and then
	// it is logged. Keys this module does not know about (an operator's note, a
	// future setting) survive untouched, because the object is edited, not rebuilt.
	TSharedPtr<FJsonObject> Root;
	{
		FString ExistingText;
		if (FFileHelper::LoadFileToString(ExistingText, *Path))
		{
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ExistingText);
			FJsonSerializer::Deserialize(Reader, Root);
		}
	}
	if (!Root.IsValid())
	{
		Root = MakeShared<FJsonObject>();
	}

	// Returns true when this launch may set the key, i.e. when the file has no
	// value for it or the command line outranked the file.
	auto MaySetKey = [&Path](const TCHAR* Key, int32 Rank, bool& bOutOverwritten) -> bool
	{
		bOutOverwritten = false;
		FString Existing;
		if (!ReadBackendConfigField(Path, Key, Existing))
		{
			return true; // absent or empty: this launch supplies it
		}
		if (Rank > RankConfigFile)
		{
			bOutOverwritten = true;
			return true;
		}
		return false;
	};

	// platform.config.json values are not frozen into this runtime file: the file
	// outranks the human config on the next launch, so copying them here would
	// make a later edit of platform.config.json silently ineffective. launch.ps1
	// reads the same file, so leaving the key out keeps one source of truth.
	auto ShouldPersist = [](int32 Rank) { return Rank != RankPlatformConfig; };

	bool bOverwritten = false;

	if (MaySetKey(TEXT("backendRoot"), Launch.BackendRootRank, bOverwritten))
	{
		Root->SetStringField(TEXT("backendRoot"), Launch.BackendRoot);
	}
	if (bOverwritten)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend config %s: rewriting backendRoot to %s because %s outranks the file"),
			*Path, *Launch.BackendRoot, *Launch.BackendRootSource);
	}

	// condaRoot / condaEnv are written only when this launch resolved them from a
	// layer above the file, or when the file has no value at all. A file that
	// already says "condaEnv": "carla10" keeps saying it -- and, crucially,
	// ResolveBackendLaunch ran those very values, so the interpreter that starts
	// is the one that name means. An empty value is never written: it means "no
	// layer supplied this", and launch.ps1 decides.
	if (!Launch.CondaRoot.IsEmpty() && ShouldPersist(Launch.CondaRootRank) &&
		MaySetKey(TEXT("condaRoot"), Launch.CondaRootRank, bOverwritten))
	{
		Root->SetStringField(TEXT("condaRoot"), Launch.CondaRoot);
	}
	if (bOverwritten)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend config %s: rewriting condaRoot to %s because %s outranks the file"),
			*Path, *Launch.CondaRoot, *Launch.CondaRootSource);
	}
	if (!Launch.CondaEnv.IsEmpty() && ShouldPersist(Launch.CondaEnvRank) &&
		MaySetKey(TEXT("condaEnv"), Launch.CondaEnvRank, bOverwritten))
	{
		Root->SetStringField(TEXT("condaEnv"), Launch.CondaEnv);
	}
	if (bOverwritten)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend config %s: rewriting condaEnv to %s because %s outranks the file"),
			*Path, *Launch.CondaEnv, *Launch.CondaEnvSource);
	}

	// pythonExe: a *derived* interpreter is never written. It outranks
	// condaRoot+condaEnv in launch.ps1, so persisting a derivation would pin this
	// machine's env name into the file and turn every later edit of condaEnv into a
	// silent no-op -- exactly what round 19 did. A configured interpreter is
	// written, because then it really is the decision.
	bOverwritten = false;
	if (Launch.bPythonExeDerived)
	{
		FString Existing;
		if (ReadBackendConfigField(Path, TEXT("pythonExe"), Existing))
		{
			// The file names an interpreter *and* the environment it should derive
			// from. The environment wins (see ResolveBackendLaunch), so leaving the
			// stale key would keep disagreeing with the launch -- drop it and say so
			// loudly, which is the "explain why you overwrote my key" requirement.
			Root->RemoveField(TEXT("pythonExe"));
			UE_LOG(LogTestPlatform, Warning,
				TEXT("backend config %s: removed pythonExe (%s) because the same file configures condaRoot+condaEnv (%s + %s), which decides the interpreter (resolved to %s). Set only pythonExe, or only the conda pair, to make the choice explicit"),
				*Path, *Existing, *Launch.CondaRoot, *Launch.CondaEnv, *Launch.PythonExe);
		}
	}
	else if (!Launch.PythonExe.IsEmpty() && ShouldPersist(Launch.PythonExeRank) &&
		MaySetKey(TEXT("pythonExe"), Launch.PythonExeRank, bOverwritten))
	{
		Root->SetStringField(TEXT("pythonExe"), Launch.PythonExe);
	}
	if (bOverwritten)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend config %s: rewriting pythonExe to %s because %s outranks the file"),
			*Path, *Launch.PythonExe, *Launch.PythonExeSource);
	}

	// carlaRoot / carlaMapsDir: the two paths app/paths.py could previously only
	// get from a hand-set environment variable. Same preservation rule, and a
	// platform.config.json value is left for launch.ps1 to read itself.
	if (!Launch.CarlaRoot.IsEmpty() && ShouldPersist(Launch.CarlaRootRank) &&
		MaySetKey(TEXT("carlaRoot"), Launch.CarlaRootRank, bOverwritten))
	{
		Root->SetStringField(TEXT("carlaRoot"), Launch.CarlaRoot);
	}
	if (!Launch.CarlaMapsDir.IsEmpty() && ShouldPersist(Launch.CarlaMapsDirRank) &&
		MaySetKey(TEXT("carlaMapsDir"), Launch.CarlaMapsDirRank, bOverwritten))
	{
		Root->SetStringField(TEXT("carlaMapsDir"), Launch.CarlaMapsDir);
	}

	// The endpoint always belongs to this launch: the HTTP client, the /health
	// probe and the spawned process must agree, and -TestPlatformBackend= is the
	// one place that decides it. A file value could only disagree.
	Root->SetStringField(TEXT("host"), Launch.Host);
	Root->SetNumberField(TEXT("port"), FCString::Atoi(*Launch.Port));

	// Provenance travels with the values: a support case reading only this file
	// can still tell a configured path from a fallback. Only the keys this write
	// actually carries get an entry.
	TSharedPtr<FJsonObject> Sources;
	const TSharedPtr<FJsonObject>* ExistingSources = nullptr;
	if (Root->TryGetObjectField(TEXT("sources"), ExistingSources)
		&& ExistingSources != nullptr && ExistingSources->IsValid())
	{
		Sources = *ExistingSources;
	}
	else
	{
		Sources = MakeShared<FJsonObject>();
	}
	auto AddSource = [&Root, &Sources](const TCHAR* Key, const FString& Source)
	{
		if (Root->HasField(Key))
		{
			Sources->SetStringField(Key, Source);
		}
		else
		{
			Sources->RemoveField(Key);
		}
	};
	AddSource(TEXT("backendRoot"), Launch.BackendRootSource);
	AddSource(TEXT("pythonExe"), Launch.PythonExeSource);
	AddSource(TEXT("condaRoot"), Launch.CondaRootSource);
	AddSource(TEXT("condaEnv"), Launch.CondaEnvSource);
	AddSource(TEXT("carlaRoot"), Launch.CarlaRootSource);
	AddSource(TEXT("carlaMapsDir"), Launch.CarlaMapsDirSource);
	Root->SetObjectField(TEXT("sources"), Sources);

	FString Text;
	// Pretty-printed: this file is meant to be read and edited by a human in a
	// shipped build, and a one-line blob is not editable.
	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> PrettyWriter =
		TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Text);
	if (!FJsonSerializer::Serialize(Root, PrettyWriter))
	{
		OutError = TEXT("无法序列化后端启动配置");
		return false;
	}
	if (!FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		OutError = FString::Printf(TEXT("无法写入 %s"), *Path);
		return false;
	}
	return true;
}

FString FTestPlatformModule::BackendDir() const
{
	// The resolved root, not a project-relative guess: an operator who points the
	// backend elsewhere must get that backend, both for run.py and launch.ps1.
	const FBackendLaunch Launch = ResolveBackendLaunch();
	return Launch.BackendRoot;
}

FString FTestPlatformModule::LaunchScriptPath() const
{
	const FString Script = FPaths::Combine(BackendDir(), TEXT("launch.ps1"));
	return FPaths::FileExists(Script) ? Script : FString();
}

FString FTestPlatformModule::PowerShellExe() const
{
	// launch.ps1 needs PowerShell 7 (`#requires -Version 7.0`), not Windows
	// PowerShell 5.1. The Store install exposes an execution alias per user, so
	// that path is checked first: it does not depend on PATH, which the editor's
	// own environment may not carry.
	FString Override;
	if (FParse::Value(FCommandLine::Get(), TEXT("TestPlatformPwsh="), Override) && !Override.IsEmpty())
	{
		if (FPaths::FileExists(Override))
		{
			return Override;
		}
		UE_LOG(LogTestPlatform, Warning,
			TEXT("pwsh override %s does not exist"), *Override);
		return FString();
	}
	const FString LocalAppData = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
	if (!LocalAppData.IsEmpty())
	{
		const FString Alias = FPaths::Combine(
			LocalAppData, TEXT("Microsoft/WindowsApps/pwsh.exe"));
		if (FPaths::FileExists(Alias))
		{
			return Alias;
		}
	}
	const FString ProgramFiles = FPlatformMisc::GetEnvironmentVariable(TEXT("ProgramFiles"));
	if (!ProgramFiles.IsEmpty())
	{
		const FString Installed = FPaths::Combine(ProgramFiles, TEXT("PowerShell/7/pwsh.exe"));
		if (FPaths::FileExists(Installed))
		{
			return Installed;
		}
	}
	// PATH lookup: CreateProc reports the failure if it is absent too.
	return TEXT("pwsh.exe");
}

bool FTestPlatformModule::ValidateBackendRoot(
	const FBackendLaunch& Launch, FString& OutError) const
{
	OutError.Reset();
	const FString Dir = Launch.BackendRoot;

	// run.py is the entry point and launch.ps1 is the only launch path (see
	// SpawnBackend); a backend root without either cannot be started at all.
	const FString RunPy = FPaths::Combine(Dir, TEXT("run.py"));
	if (!FPaths::FileExists(RunPy))
	{
		OutError = FString::Printf(
			TEXT("后端目录里没有 run.py：%s（来自 %s）。后端目录必须同时包含 run.py、launch.ps1 和 tools/ 三样"),
			*RunPy, *Launch.BackendRootSource);
		return false;
	}
	const FString LaunchScript = FPaths::Combine(Dir, TEXT("launch.ps1"));
	if (!FPaths::FileExists(LaunchScript))
	{
		OutError = FString::Printf(
			TEXT("后端目录里没有 launch.ps1：%s（来自 %s）。后端目录必须同时包含 run.py、launch.ps1 和 tools/ 三样"),
			*Dir, *Launch.BackendRootSource);
		return false;
	}

	// tools/ is not optional and the failure it used to cause was invisible to
	// every check the client made: app/preview.py does
	// `import render_map_preview` from paths.TOOLS_DIR, which is
	// <backend root>/../tools (app/paths.py: PROJECT_ROOT = parents[2] of
	// app/paths.py, i.e. Platform/, and TOOLS_DIR = PROJECT_ROOT/"tools").
	// Copying only backend/ outside the project therefore passed run.py +
	// launch.ps1 and then died in the terminal window with
	// `ModuleNotFoundError: No module named 'render_map_preview'` the first time a
	// map card needed a preview. Checking the module file here turns that into a
	// message in the panel that says what to copy.
	const FString ToolsDir = FPaths::Combine(FPaths::GetPath(Dir), TEXT("tools"));
	const FString Renderer = FPaths::Combine(ToolsDir, TEXT("render_map_preview.py"));
	if (!FPaths::FileExists(Renderer))
	{
		OutError = FString::Printf(
			TEXT("后端目录必须同时包含 tools/ 目录：缺少 %s（后端根 %s，来自 %s）。")
			TEXT("后端不是自包含的——Platform/backend 与 Platform/tools 必须一起搬：")
			TEXT("app/preview.py 会从 tools/render_map_preview.py 导入地图预览渲染器，缺了它后端启动后在取第一张地图卡片时抛 ModuleNotFoundError"),
			*Renderer, *Dir, *Launch.BackendRootSource);
		return false;
	}
	return true;
}

bool FTestPlatformModule::StartBackendNow(FString& OutError)
{
	OutError.Reset();
	FString Host;
	int32 Port = 0;
	if (!ParseBackendEndpoint(GetPanelUrl(), Host, Port))
	{
		OutError = FString::Printf(
			TEXT("无法启动后端：解析不了后端地址 %s"), *GetPanelUrl());
		return false;
	}
	if (!IsLoopbackHost(Host))
	{
		OutError = FString::Printf(
			TEXT("无法启动后端：%s 不是本机地址，不能在本机拉起 run.py"), *Host);
		return false;
	}
	// Fail here, while the UI can still show the reason, rather than opening a
	// terminal window that immediately prints a missing-file error. The check
	// runs on the *resolved* launch configuration, so the message names the path
	// that was actually chosen and the layer that chose it.
	const FBackendLaunch Launch = ResolveBackendLaunch();
	FString RootError;
	if (!ValidateBackendRoot(Launch, RootError))
	{
		OutError = FString::Printf(TEXT("无法启动后端：%s"), *RootError);
		return false;
	}
	// An empty interpreter is not an error: no layer named one, and launch.ps1
	// resolves the same platform.config.json/env/discovery chain (including its
	// built-in last resort) before it execs run.py. A *named* interpreter that is
	// missing is still fatal here.
	if (!Launch.PythonExe.IsEmpty() && !FPaths::FileExists(Launch.PythonExe))
	{
		OutError = FString::Printf(TEXT("无法启动后端：找不到解释器 %s（来自 %s）"),
			*Launch.PythonExe, *Launch.PythonExeSource);
		return false;
	}
	if (Launch.PythonExe.IsEmpty())
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("pythonExe unresolved in the client; launch.ps1 will resolve it (%s)"), *Launch.PythonExeSource);
	}
	if (PowerShellExe().IsEmpty())
	{
		OutError = TEXT("无法启动后端：找不到 PowerShell 7（pwsh.exe），launch.ps1 需要它");
		return false;
	}
	if (IsBackendMutexHeld(Port))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend start: OS single-instance mutex for port %d is already held; adopting existing backend"),
			Port);
		return true;
	}
	if (LastBackendAttempt > 0.0
		&& (FPlatformTime::Seconds() - LastBackendAttempt) < kBackendSpawnCooldownSeconds)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend start: a launch was issued %.1f s ago (cooldown %.0f s); waiting for it instead of spawning another"),
			FPlatformTime::Seconds() - LastBackendAttempt, kBackendSpawnCooldownSeconds);
		return true;
	}
	if (bBackendProbeInFlight)
	{
		// A probe is already on its way, and its answer is the one this call needs.
		// Reporting a failure here would paint the panel's gate red for something
		// that is not a refusal -- "we are already checking" -- and the first frame
		// of a normal run is exactly when the two paths overlap. So adopt the
		// in-flight probe: lift it out of adopt-only (the caller explicitly asked
		// for a process) and let it end in the spawn it would have ended in anyway.
		bBackendProbeAdoptOnly = false;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend start: a /health probe is already in flight; it spawns run.py if nothing answers"));
		return true;
	}

	// Reuse the same liveness probe the automatic path uses. Its answer decides
	// whether a launch is needed at all, so an answering backend is never
	// duplicated even though this path bypasses the one-shot latch.
	bBackendProbeInFlight = true;
	bBackendProbeIsManual = true;
	// An explicit start answers "no /health" by spawning, even when the automatic
	// start is switched off: that switch only governs the unattended path.
	bBackendProbeAdoptOnly = false;
	BackendProbeRequest = FHttpModule::Get().CreateRequest();
	BackendProbeRequest->SetURL(GetPanelUrl() + TEXT("/health"));
	BackendProbeRequest->SetVerb(TEXT("GET"));
	BackendProbeRequest->SetTimeout(2.0f);
	BackendProbeRequest->OnProcessRequestComplete().BindRaw(
		this, &FTestPlatformModule::OnBackendProbeResponse);
	if (!BackendProbeRequest->ProcessRequest())
	{
		bBackendProbeInFlight = false;
		bBackendProbeIsManual = false;
		BackendProbeRequest.Reset();
		// The probe could not be queued at all. This is an explicit request, so
		// try the launch instead of failing: the window is the user's feedback.
		if (!SpawnBackend(Host, Port, /*bExplicit=*/true))
		{
			OutError = TEXT("无法启动后端：终端窗口没有创建成功，请查看日志");
			return false;
		}
	}
	return true;
}

bool FTestPlatformModule::BackendAutoStartEnabled() const
{
	// Both switches, as one answer: the project setting is the master switch and
	// the CVar can only switch an already-on automatic start further off. The
	// panel's gate asks this before it promises a launch (see
	// STestPlatformUI::IsBackendAutoStartEnabled).
	const UTestPlatformSettings* Settings = GetDefault<UTestPlatformSettings>();
	const bool bSettingsAutoStart = Settings == nullptr || Settings->BackendAutoStart;
	const bool bCvarAutoStart = CVarBackendAutoStart.GetValueOnGameThread() != 0;
	return bSettingsAutoStart && bCvarAutoStart;
}

FString FTestPlatformModule::BackendLogLocation() const
{
	// The backend writes no log file: launch.ps1 runs run.py in the foreground of
	// the terminal window SpawnBackend opens, so that window *is* the log. This
	// says which window, where it runs and how to reproduce it by hand -- a path
	// to a file would be a path to nothing.
	const FBackendLaunch Launch = ResolveBackendLaunch();
	FString Host;
	int32 Port = 0;
	if (!ParseBackendEndpoint(GetPanelUrl(), Host, Port))
	{
		Host = TEXT("127.0.0.1");
		Port = 8765;
	}
	FString Where = FString::Printf(
		TEXT("输出在终端窗口「%s」里（不是文件）。手动命令：pwsh -NoProfile -ExecutionPolicy Bypass -File launch.ps1 -Host %s -Port %d"),
		BackendWindowTitle, *Host, Port);
	if (!Launch.BackendRoot.IsEmpty())
	{
		Where += FString::Printf(TEXT("；后端目录 %s"), *Launch.BackendRoot);
	}
	return Where;
}

void FTestPlatformModule::TryStartBackend(bool bImmediate)
{
	// The automatic spawn runs only while BOTH switches are on:
	//   * UTestPlatformSettings::BackendAutoStart -- the project setting, written
	//     as `BackendAutoStart=False` under
	//     [/Script/TestPlatform.TestPlatformSettings] (DefaultGame.ini, or the
	//     per-user Game.ini), so an ini-only setup can turn it off; and
	//   * TestPlatform.BackendAutoStart -- the runtime CVar, for a console
	//     override that needs no restart.
	// The project setting is the master switch (default on, so today's behaviour
	// is unchanged) and the CVar can only switch an already-on automatic start
	// further off -- never on against the project's wish. Either one off means
	// "this client does not open a process", but the /health probe below still
	// runs once: a backend the user started by hand is adopted, not duplicated.
	//
	// One expression, in BackendAutoStartEnabled(), because the panel's gate asks
	// the same question (it must not promise a launch this would refuse).
	const bool bAutoStartEnabled = BackendAutoStartEnabled();

	if (!bAutoStartEnabled && !bAutoStartDisabledLogged)
	{
		// One line, once: without it "the backend never came up" looks like a bug
		// in the panel instead of the operator's own setting.
		bAutoStartDisabledLogged = true;
		const UTestPlatformSettings* Settings = GetDefault<UTestPlatformSettings>();
		UE_LOG(LogTestPlatform, Log,
			TEXT("TestPlatform: backend auto-start disabled (UTestPlatformSettings.BackendAutoStart=%s / TestPlatform.BackendAutoStart=%d); waiting for the backend to be started by the user (an already answering backend is still adopted)"),
			(Settings == nullptr || Settings->BackendAutoStart) ? TEXT("true") : TEXT("false"),
			CVarBackendAutoStart.GetValueOnGameThread() != 0 ? 1 : 0);
	}

	// Parallel startup (bImmediate=true in StartupModule) launches immediately
	// without waiting 10 s; PIE/runtime fallback uses a short 1 s grace period.
	if ((!bImmediate && RuntimeSeconds < 1.0) || bBackendSpawnAttempted)
	{
		return;
	}

	// The HTTP client, the probe and the spawned process must all agree on one
	// endpoint; -TestPlatformBackend= is the single place that changes it.
	FString Host;
	int32 Port = 0;
	if (!ParseBackendEndpoint(GetPanelUrl(), Host, Port))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Warning,
			TEXT("cannot start backend: unparsable URL %s"), *GetPanelUrl());
		return;
	}
	if (!IsLoopbackHost(Host))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend URL %s is not local; not spawning run.py"), *GetPanelUrl());
		return;
	}
	if (IsBackendMutexHeld(Port))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend auto-start skipped: OS single-instance mutex for port %d is already held; adopting existing backend"),
			Port);
		return;
	}
	if (bBackendProbeInFlight)
	{
		return;
	}

	// Ask the API itself (GET /health) instead of opening a raw socket. A socket
	// probe is the trap this replaces: UE reports a non-blocking connect's
	// EWOULDBLOCK as success, so the old probe answered "listening" whether or
	// not anything listened, and on this machine a blocking connect to a refused
	// loopback port only returns after ~2 s. The HTTP request is driven by the
	// HTTP module's own thread, so the game thread never waits for it.
	bBackendProbeInFlight = true;
	bBackendProbeAdoptOnly = !bAutoStartEnabled;
	BackendProbeRequest = FHttpModule::Get().CreateRequest();
	BackendProbeRequest->SetURL(GetPanelUrl() + TEXT("/health"));
	BackendProbeRequest->SetVerb(TEXT("GET"));
	BackendProbeRequest->SetTimeout(2.0f);
	BackendProbeRequest->OnProcessRequestComplete().BindRaw(
		this, &FTestPlatformModule::OnBackendProbeResponse);
	if (!BackendProbeRequest->ProcessRequest())
	{
		bBackendProbeInFlight = false;
		bBackendProbeAdoptOnly = false;
		BackendProbeRequest.Reset();
		if (bAutoStartEnabled)
		{
			// The probe could not even be queued: fail safe towards one spawn.
			SpawnBackend(Host, Port);
		}
		else
		{
			// A disabled automatic start must never fall back to a spawn, and no
			// probe means nothing to adopt either: latch and wait for the user.
			bBackendSpawnAttempted = true;
			UE_LOG(LogTestPlatform, Log,
				TEXT("no /health probe could be sent to %s; backend auto-start is off, waiting for the user"),
				*GetPanelUrl());
		}
	}
}

void FTestPlatformModule::OnBackendProbeResponse(
	FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnectedSuccessfully)
{
	const bool bExplicit = bBackendProbeIsManual;
	const bool bAdoptOnly = bBackendProbeAdoptOnly;
	bBackendProbeInFlight = false;
	bBackendProbeIsManual = false;
	bBackendProbeAdoptOnly = false;
	BackendProbeRequest.Reset();

	// Any HTTP answer means the port is taken; a second run.py would only die
	// with "address already in use". No answer (refused, timeout) means start one.
	if (bConnectedSuccessfully && Response.IsValid())
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("%s backend already answering on %s (GET /health -> %d), not spawning another"),
			bExplicit ? TEXT("explicit start requested but") : TEXT("backend"),
			*GetPanelUrl(), Response->GetResponseCode());
		return;
	}

	if (bAdoptOnly)
	{
		// The probe was an adoption check only (automatic start switched off).
		// "No answer" is not a reason to open a terminal window, and the latch
		// keeps the 2 s poller from re-probing: the user starts the backend and
		// the panel adopts it through its own session polling.
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("no /health answer on %s; backend auto-start is off, not spawning run.py"),
			*GetPanelUrl());
		return;
	}

	FString Host;
	int32 Port = 0;
	if (!ParseBackendEndpoint(GetPanelUrl(), Host, Port) || !IsLoopbackHost(Host))
	{
		bBackendSpawnAttempted = true;
		return;
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("no /health answer on %s; spawning run.py (%s)"),
		*GetPanelUrl(), bExplicit ? TEXT("explicit start") : TEXT("automatic start"));
	if (!SpawnBackend(Host, Port, bExplicit) && bExplicit)
	{
		UE_LOG(LogTestPlatform, Error,
			TEXT("explicit backend start failed: the terminal window could not be created"));
	}
}

FString FTestPlatformModule::TerminalLauncher() const
{
	// Testing hook: point -TestPlatformBackendLauncher= at a missing file and the
	// console fallback runs instead. An override that does not exist is treated as
	// "no launcher" rather than being launched blindly.
	FString Override;
	if (FParse::Value(
			FCommandLine::Get(), TEXT("TestPlatformBackendLauncher="), Override)
		&& !Override.IsEmpty())
	{
		if (FPaths::FileExists(Override))
		{
			return Override;
		}
		UE_LOG(LogTestPlatform, Warning,
			TEXT("backend launcher override %s does not exist"), *Override);
		return FString();
	}
	// Windows Terminal is installed per user through the Store, so the app
	// execution alias under LOCALAPPDATA is the path that does not depend on PATH.
	const FString LocalAppData =
		FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
	if (!LocalAppData.IsEmpty())
	{
		const FString Alias = FPaths::Combine(
			LocalAppData, TEXT("Microsoft/WindowsApps/wt.exe"));
		if (FPaths::FileExists(Alias))
		{
			return Alias;
		}
	}
	return TEXT("wt.exe"); // PATH lookup; CreateProc reports the failure if it is absent too
}

bool FTestPlatformModule::SpawnBackend(const FString& Host, int32 Port, bool bExplicit)
{
	// 1. OS-level single-instance guard: if launch.ps1 or run.py already holds
	//    the per-port named mutex, a backend is already starting or running.
	//    Adopt it instead of opening a second terminal window.
	if (IsBackendMutexHeld(Port))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Log,
			TEXT("backend start skipped (%s): OS single-instance mutex for port %d is already held; adopting existing backend"),
			bExplicit ? TEXT("explicit") : TEXT("automatic"), Port);
		return true;
	}

	// 2. Wall-clock cooldown: wt.exe / cmd /c start exit immediately after
	//    spawning the terminal window, so IsProcRunning(BackendProcess) cannot
	//    detect an in-flight launch. Hold off for kBackendSpawnCooldownSeconds
	//    while pwsh + launch.ps1 + python + uvicorn come up.
	const double Now = FPlatformTime::Seconds();
	const double SecondsSinceAttempt = Now - LastBackendAttempt;
	if (LastBackendAttempt > 0.0 && SecondsSinceAttempt < kBackendSpawnCooldownSeconds)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("%s backend start skipped: a backend launch was issued %.1f s ago (cooldown %.0f s); adopting it instead of opening a second window"),
			bExplicit ? TEXT("explicit") : TEXT("automatic"),
			SecondsSinceAttempt, kBackendSpawnCooldownSeconds);
		return bExplicit;
	}

	if (!bExplicit)
	{
		if (bBackendSpawnAttempted)
		{
			return false;
		}
	}
	// An explicit start (button / console command) bypasses the one-shot latch
	// after the cooldown, and the caller has already probed /health + mutex so
	// a running or starting backend is never duplicated.
	LastBackendAttempt = Now;

	// Resolve every layer here, then hand the result to launch.ps1. The client no
	// longer decides how the backend starts: it does not build a "python run.py"
	// command line, so neither the interpreter nor the backend directory is
	// baked into this module any more.
	FBackendLaunch Launch = ResolveBackendLaunch();
	Launch.Host = Host;
	Launch.Port = FString::FromInt(Port);
	const FString Dir = Launch.BackendRoot;

	// Pre-check what launch.ps1 and run.py need, for the same reason
	// StartBackendNow does: a backendRoot that points at the wrong directory must
	// fail here, with a log line naming the layer that supplied it, instead of
	// opening a window that prints the error and nothing else. Without this the
	// automatic path reported only "backend window opened" and the real reason was
	// visible solely to whoever looked at that window.
	FString RootError;
	if (!ValidateBackendRoot(Launch, RootError))
	{
		// Latch: a rejected backend root is not going to become valid inside the
		// next 8 s, and the poller would otherwise print the same paragraph three
		// times a second. The 「启动后端」 button and the TestPlatform.StartBackend
		// console command go through StartBackendNow, which bypasses this latch,
		// so a fixed configuration can be retried without restarting the client.
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Warning, TEXT("cannot start backend: %s"), *RootError);
		return false;
	}
	// The interpreter is checked here too. Round 19's automatic path skipped it,
	// so a pythonExe naming a missing file passed every check and the failure
	// landed in the terminal window instead of the panel.
	// Empty means no layer named an interpreter; launch.ps1 resolves it from the
	// same platform.config.json/env/discovery chain. Only a *named* but missing
	// interpreter is rejected here.
	if (!Launch.PythonExe.IsEmpty() && !FPaths::FileExists(Launch.PythonExe))
	{
		bBackendSpawnAttempted = true;
		UE_LOG(LogTestPlatform, Warning,
			TEXT("cannot start backend: interpreter %s does not exist (from %s)"),
			*Launch.PythonExe, *Launch.PythonExeSource);
		return false;
	}
	if (Launch.PythonExe.IsEmpty())
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("pythonExe unresolved in the client; launch.ps1 will resolve it (%s)"), *Launch.PythonExeSource);
	}
	const FString LaunchScript = FPaths::Combine(Dir, TEXT("launch.ps1"));
	const FString Pwsh = PowerShellExe();
	if (Pwsh.IsEmpty())
	{
		UE_LOG(LogTestPlatform, Warning,
			TEXT("cannot start backend: no PowerShell 7 (pwsh.exe); launch.ps1 requires it"));
		return false;
	}

	// The configuration file is the contract with launch.ps1: the script re-reads
	// it (it resolves the same layers on its own), and an operator can edit it in
	// a shipped build without repackaging. Written before the window opens so the
	// window always runs the configuration this attempt resolved.
	FString ConfigError;
	if (!WriteBackendConfigFile(Launch, ConfigError))
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("cannot start backend: %s"), *ConfigError);
		return false;
	}
	const FString ConfigFile = BackendConfigPath();

	// run.py reads these at import time; the spawned process inherits them, so
	// the backend it starts binds to the same endpoint the HTTP client uses.
	FPlatformMisc::SetEnvironmentVar(TEXT("TESTPLATFORM_HOST"), *Host);
	FPlatformMisc::SetEnvironmentVar(TEXT("TESTPLATFORM_PORT"), *FString::FromInt(Port));
	// launch.ps1 takes the config path from here as well as from -Config: see the
	// quoting note below for why the command line cannot always carry it.
	FPlatformMisc::SetEnvironmentVar(TEXT("TESTPLATFORM_LAUNCH_CONFIG"), *ConfigFile);

	UE_LOG(LogTestPlatform, Log,
		TEXT("backend launch resolved: backendRoot=%s (%s), python=%s (%s), condaRoot=%s (%s), condaEnv=%s (%s), carlaRoot=%s (%s), carlaMapsDir=%s (%s), endpoint=%s:%d"),
		*Dir, *Launch.BackendRootSource, *Launch.PythonExe, *Launch.PythonExeSource,
		*Launch.CondaRoot, *Launch.CondaRootSource, *Launch.CondaEnv, *Launch.CondaEnvSource,
		*Launch.CarlaRoot, *Launch.CarlaRootSource,
		*Launch.CarlaMapsDir, *Launch.CarlaMapsDirSource, *Host, Port);
	UE_LOG(LogTestPlatform, Log,
		TEXT("backend launch config written: %s (launch.ps1 %s, pwsh %s)"),
		*ConfigFile, *LaunchScript, *Pwsh);

	// One shot for the automatic path. The latch is taken before either launch
	// so a manual close can never be answered with a second window: nothing
	// below retries, and the poller stops calling SpawnBackend once this flag is
	// set. An explicit user request is the one caller allowed past the latch.
	bBackendSpawnAttempted = true;

	// The backend is deliberately visible now: the operator watches its log live
	// and stops it by closing the window. So every launch here is non-hidden, and
	// the editor holds no job object over it - closing the editor therefore leaves
	// the window (and the backend) running under the operator's control. The
	// editor's ShutdownModule does not terminate it either.
	//
	// Window geometry and quoting, all of which were prototyped by hand:
	//   * -w -1 asks Windows Terminal for a window of its own. Without it the tab
	//     lands in whatever window happens to be open, and "close the window"
	//     would take the operator's other tabs with it.
	//   * --suppressApplicationTitle pins the title so neither cmd nor python can
	//     rename the window that is supposed to be recognisable.
	//   * cmd /k keeps the window open after python exits, so a traceback stays
	//     readable instead of vanishing with the process.
	//   * wt re-tokenises the command line and strips one level of quotes: a
	//     quoted argument nested inside the cmd /k string loses its quotes (tested
	//     on this machine -- "-Config \"C:\a b\c.json\"" arrives as "C:\a" + "b\c.json\").
	//     So the inner command carries no quoted paths at all: the script is
	//     started by its bare name from the backend directory (-d sets the cwd),
	//     and the config path travels in TESTPLATFORM_LAUNCH_CONFIG, where spaces
	//     are safe. That is why launch.ps1 reads that variable.
	//   * -Host/-Port are passed explicitly, not only through the JSON: the
	//     endpoint is -TestPlatformBackend='s decision and an explicit parameter is
	//     the layer launch.ps1 trusts, so the spawned process cannot bind anywhere
	//     but the address the HTTP client is polling.
	uint32 ProcessId = 0;
	const FString Launcher = TerminalLauncher();
	if (!Launcher.IsEmpty())
	{
		const FString Inner = FString::Printf(
			TEXT("chcp 65001>nul&&set TESTPLATFORM_LAUNCH_CONFIG=%s&&pwsh -NoProfile -ExecutionPolicy Bypass -File launch.ps1 -Host %s -Port %d"),
			*ConfigFile, *Host, Port);
		const FString Params = FString::Printf(
			TEXT("-w -1 nt --title \"%s\" --suppressApplicationTitle -d \"%s\" cmd /k \"%s\""),
			BackendWindowTitle, *Dir, *Inner);
		BackendProcess = FPlatformProcess::CreateProc(
			*Launcher, *Params, /*Detached*/true, /*Hidden*/false, /*ReallyHidden*/false,
			&ProcessId, 0, *Dir, nullptr, nullptr);
		if (BackendProcess.IsValid())
		{
			UE_LOG(LogTestPlatform, Log,
				TEXT("backend window opened via Windows Terminal %s (launcher pid %u): title \"%s\", dir %s, endpoint %s:%d, command launch.ps1 -Config %s"),
				*Launcher, ProcessId, BackendWindowTitle, *Dir, *Host, Port, *ConfigFile);
			return true;
		}
		UE_LOG(LogTestPlatform, Warning,
			TEXT("could not launch %s for the backend window; falling back to a plain console"),
			*Launcher);
	}
	else
	{
		UE_LOG(LogTestPlatform, Warning,
			TEXT("no Windows Terminal launcher available; falling back to a plain console"));
	}

	// Fallback: a plain visible console window with the same fixed title and the
	// same live output. `start` is what gives it a window of its own; its first
	// quoted argument is the title and the rest is the command. Never hidden.
	//
	// `start` re-parses the line itself, so the script path is quoted here (cmd
	// handles it) and the config path still travels in the environment.
	const FString Shell = ConsoleShell();
	const FString Params = FString::Printf(
		TEXT("/c start \"%s\" /D \"%s\" cmd /k \"set TESTPLATFORM_LAUNCH_CONFIG=%s&&pwsh -NoProfile -ExecutionPolicy Bypass -File launch.ps1 -Host %s -Port %d\""),
		BackendWindowTitle, *Dir, *ConfigFile, *Host, Port);
	BackendProcess = FPlatformProcess::CreateProc(
		*Shell, *Params, /*Detached*/true, /*Hidden*/false, /*ReallyHidden*/false,
		&ProcessId, 0, *Dir, nullptr, nullptr);
	if (!BackendProcess.IsValid())
	{
		UE_LOG(LogTestPlatform, Error,
			TEXT("cannot start backend: neither Windows Terminal nor %s launched"), *Shell);
		return false;
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("backend window opened via plain console %s (launcher pid %u): title \"%s\", dir %s, endpoint %s:%d, command launch.ps1 -Config %s"),
		*Shell, ProcessId, BackendWindowTitle, *Dir, *Host, Port, *ConfigFile);
	return true;
}

// ---------------------------------------------------------------------- //
// per-frame runtime work
// ---------------------------------------------------------------------- //
bool FTestPlatformModule::TickRuntime(float DeltaTime)
{
	if (bMapPreloading && !MapPreloadingPackagePath.IsEmpty())
	{
		const float Pct = GetAsyncLoadPercentage(FName(*MapPreloadingPackagePath));
		if (Pct >= 0.f)
		{
			MapPreloadProgress = FMath::Clamp(Pct / 100.f, MapPreloadProgress, 0.99f);
		}
	}

	// Frame rate first, before any early return: the readout has to describe the
	// process's real frame interval, and most of the returns below are exactly the
	// states (idle editor, no viewport, /Temp world, a map that is not the entry
	// level) in which a frozen number would be worst. Measured from
	// FPlatformTime::Seconds() rather than the DeltaTime argument, so it cannot be
	// a value something else already smoothed or scaled -- this is the wall clock
	// between two ticks, which is what a frame rate means.
	{
		const double Now = FPlatformTime::Seconds();
		if (LastFrameTimeSeconds > 0.0)
		{
			const double Raw = Now - LastFrameTimeSeconds;
			// Two different animals, two different bounds:
			//
			//   * "same instant" -- two ticks inside one timer tick give ~0. Below
			//     1e-5 s (100 kHz) that is not a frame interval.
			//   * "process was not rendering" -- a breakpoint, a suspended process,
			//     or a modal dialog the OS answered for us gives tens of seconds.
			//     30 s is far above any frame a real scene can take while still
			//     catching those; a value that large is not a measurement of this
			//     frame's cost, it is a measurement of how long we were gone.
			//
			// Anything in between is a *slow frame* and must be counted. The
			// previous upper bound of 1.0 s threw away exactly the frames CARLA
			// produces under load: round 19 measured the chip frozen at
			// `5 fps · 185.8 ms` while the engine's own stat fps said
			// `0.60 FPS / 1657.59 ms` for the same frame -- an 8x overstatement in
			// the range that mattered, plus a tooltip blaming t.MaxFPS. A 1657 ms
			// frame is 0.6 fps, and 0.6 fps is the honest number.
			constexpr double SameInstantSeconds = 1.0e-5;
			constexpr double NotRenderingSeconds = 30.0;
			if (Raw > SameInstantSeconds && Raw < NotRenderingSeconds)
			{
				if (SmoothedFrameSeconds <= 0.0)
				{
					SmoothedFrameSeconds = Raw;
				}
				else
				{
					// Exponential moving average with a ~0.5 s time constant: alpha is
					// derived from the elapsed time, so the smoothing behaves the same
					// at 15 fps and at 120 fps instead of depending on the frame count.
					const double Alpha = FMath::Clamp(Raw / FrameRateSmoothingSeconds, 0.02, 1.0);
					SmoothedFrameSeconds += (Raw - SmoothedFrameSeconds) * Alpha;
				}
			}
		}
		LastFrameTimeSeconds = Now;
		PushFrameRateToUI();
	}

	if (GEngine == nullptr)
	{
		return true;
	}
	UGameViewportClient* ViewportClient = GEngine->GameViewport;
	if (ViewportClient == nullptr)
	{
		// In the editor, no game viewport means no PIE session is running: the
		// previous session is over, so its gate latch must not survive into the
		// next PIE. (In -game the viewport lives for the whole process; there a
		// load_world only swaps the world, which is handled below.)
		if (GIsEditor)
		{
			ResetGateForNewSession();
		}
		return true;
	}
	UWorld* World = ViewportClient->GetWorld();
	if (World == nullptr || World->WorldType == EWorldType::Editor)
	{
		return true;
	}

	// The panel is the front end of an entry level, not an overlay on every map:
	// browsing a town must stay clean. The **start** map of the game/PIE session
	// decides once, and it is the only map that can arm the panel - a stray
	// load_world into an entry level later in the run does not. The latch then
	// survives the backend's own preview load (client.load_world replaces the
	// entry level with the selected town while the config screen has to stay up),
	// which the panel recognises because it was the one requesting that map. Any
	// other world change means the user left the entry flow: the arm is dropped
	// and the panel stays off for the rest of the run.
	const FString MapId = WorldMapId(World);
	// UGameEngine creates /Temp/Untitled_N worlds for startup and for a travel;
	// they are not content maps, so they get no vote on the gate and no panel
	// work happens in them. Without this the old /Temp world would decide the
	// gate seconds before the real startup map loads.
	if (MapId.StartsWith(TEXT("/Temp/"), ESearchCase::CaseSensitive))
	{
		return true;
	}
	const bool bOnEntryMap = IsEntryMap(MapId);
	const bool bWorldChanged = !MapId.Equals(LastRuntimeMapId);
	if (!bGateDecided)
	{
		bGateDecided = true;
		bEntryMapArmed = bOnEntryMap;
		RunStartMapId = MapId;
		LastRuntimeMapId = MapId;
		// Which front end this run shows is decided once, by the map it started on:
		// the backend's preview load replaces the world with a town, and the
		// cockpit has to survive that exactly as the panel does.
		const int32 HoloSwitch = CVarHoloUi.GetValueOnGameThread();
		bHoloMode = HoloSwitch == 1 || (HoloSwitch != 0 && IsHoloMap(RunStartMapId));
		UE_LOG(LogTestPlatform, Log,
			TEXT("holographic cockpit: %s for this run (start map %s, TestPlatform.HoloUi %d)"),
			bHoloMode ? TEXT("on") : TEXT("off"), *RunStartMapId, HoloSwitch);
		UE_LOG(LogTestPlatform, Log,
			TEXT("panel gate: run started on %s: %s"),
			*MapId,
			bEntryMapArmed
				? TEXT("entry map, the panel is armed for this run")
				: TEXT("not an entry map, the panel stays off even if an entry map is loaded later"));
		GLog->Flush();
	}
	else if (bWorldChanged)
	{
		const bool bPreviewMap = bEntryMapArmed && IsBackendPreviewMap(MapId);
		if (bEntryMapArmed && !bPreviewMap && !bOnEntryMap)
		{
			bEntryMapArmed = false;
			bEntryFlowLeft = true;
			// Retain the map that ended the entry flow: the per-map audit line
			// must name it even after LastRuntimeMapId has moved on.
			EntryFlowLeftMapId = MapId;
			UE_LOG(LogTestPlatform, Log,
				TEXT("panel gate: left the entry flow: world changed %s -> %s without a panel-requested preview; the panel stays off for the rest of this run"),
				*LastRuntimeMapId, *EntryFlowLeftMapId);
			GLog->Flush();
		}
		if (bPreviewMap)
		{
			ExpectedPreviewMap.Reset(); // the requested world change has arrived
		}
		LastRuntimeMapId = MapId;
	}
	const bool bAllowed = bForceUI || bEntryMapArmed || bPanelManuallyShown || bSessionErrored || bRunLayoutActive;
	// The verdict's reason outlives the block below on purpose: the removal that
	// follows reports it, so the line that takes the panel away says what the
	// gate saw instead of leaving the operator to correlate two log lines.
	// Empty when the block is skipped, which only happens when the verdict did
	// not change and the panel is already gone (the removal returns early).
	FString Reason;
	if (bAllowed != bPanelAllowed || !MapId.Equals(LastGatedMapId))
	{
		if (bForceUI)
		{
			Reason = TEXT("-TestPlatformForceUI");
		}
		else if (bEntryMapArmed && bOnEntryMap)
		{
			Reason = TEXT("entry map");
		}
		else if (bEntryMapArmed)
		{
			Reason = TEXT("backend preview load in a run that started on an entry map");
		}
		else if (bPanelManuallyShown)
		{
			Reason = TEXT("TestPlatform.Panel");
		}
		else if (bSessionErrored)
		{
			// F2 root cause 2: an error used to be read as "the user left the entry
			// flow" (ClearExpectedPreview drops the arm), which took the panel off
			// the viewport for the rest of the run -- hiding the one place the
			// error is shown. A failed session keeps the panel.
			Reason = TEXT("the session reported an error; the panel stays to show it");
		}
		else if (bEntryFlowLeft)
		{
			Reason = FString::Printf(
				TEXT("left the entry flow at %s, now at %s, which was not a panel-requested preview"),
				*EntryFlowLeftMapId, *MapId);
		}
		else
		{
			Reason = FString::Printf(
				TEXT("this run started on %s, which is not an entry map"), *RunStartMapId);
		}
		UE_LOG(LogTestPlatform, Log, TEXT("map %s: config panel %s (%s)"),
			*MapId, bAllowed ? TEXT("enabled") : TEXT("disabled"), *Reason);
		bPanelAllowed = bAllowed;
		LastGatedMapId = MapId;
		GLog->Flush();
	}
	if (!bAllowed)
	{
		// Clean browse: no widget, no preview camera, no input capture and no
		// screen-message suppression in a map that is not the entry level.
		RemovePanelFromViewport(MapId, Reason);
		return true;
	}

	// A map load (client.load_world) rebuilds the viewport client and the player
	// controller; the widget and the input mode have to be re-bound or the UI
	// stays visible but stops receiving clicks.
	bool bRebind = false;
	if (CachedViewportClient.Get() != ViewportClient)
	{
		if (UI.IsValid() && bPanelAdded && CachedViewportClient.IsValid())
		{
			RemoveUIWidgetFrom(CachedViewportClient.Get());
			bPanelAdded = false;
		}
		if (StartupBarrierOverlay.IsValid() && CachedViewportClient.IsValid())
		{
			CachedViewportClient->RemoveViewportWidgetContent(StartupBarrierOverlay.ToSharedRef());
			StartupBarrierOverlay.Reset();
			StartupBarrierStatusText.Reset();
		}
		CachedViewportClient = ViewportClient;
		bRebind = true;
	}
	EnsureUI(ViewportClient);
	EnsureStartupBarrier(ViewportClient);
	if (bHoloMode && HoloHost.IsValid())
	{
		// The panel is headless, so nothing else drives its refresh; and the window
		// is pinned here because this is the one place the game viewport's own
		// window is known to exist.
		HoloHost->Tick(DeltaTime);
		LockViewportWindow(ViewportClient);
	}
	UpdateStartupBarrier(ViewportClient);

	APlayerController* PlayerController = World->GetFirstPlayerController();
	if (PlayerController == nullptr)
	{
		return true;
	}
	if (PlayerControllerPtr.Get() != PlayerController)
	{
		PlayerControllerPtr = PlayerController;
		bRebind = true;
	}
	EnsureCamera(World, PlayerController);

	RuntimeSeconds += DeltaTime;
	GAreScreenMessagesEnabled = false; // the platform owns the screen
	UpdateLiveFollowCameraPose(World);
	CameraRig.Tick(DeltaTime);
	UpdateEvalReportCamera(DeltaTime);
	ApplyCameraPose();
	EnsureRouteHint(World);
	EnsureRacingLine(World);
	TickRouteHint(World, DeltaTime);

	const bool bWantUI = UI.IsValid() && UI->IsUIVisible();
	const bool bInRunInput = LastSessionState == TEXT("running")
		|| LastSessionState == TEXT("paused")
		|| LastSessionState == TEXT("stopping");
	const bool bWantUIOnly = bWantUI && bInRunInput;
	if (bRebind)
	{
		bUICaptured = !bWantUI; // force the input mode to be applied again
		bUICapturedUIOnly = !bWantUIOnly;
		ApplyInputMode(bWantUI);
	}
	else if (bWantUI != bUICaptured || bWantUIOnly != bUICapturedUIOnly)
	{
		ApplyInputMode(bWantUI);
	}
	else if (bWantUI && RuntimeSeconds - LastInputAssert > 1.5)
	{
		LastInputAssert = RuntimeSeconds; // keep the cursor/slate focus honest
		bool bTypingInEditableText = false;
		if (FSlateApplication::IsInitialized())
		{
			if (TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetKeyboardFocusedWidget())
			{
				bTypingInEditableText = Focused->GetTypeAsString().Contains(TEXT("EditableText"));
			}
		}
		// Never steal focus while the operator is typing in Copilot / preset inputs.
		if (!bTypingInEditableText)
		{
			ApplyInputMode(true);
		}
	}
	return true;
}

void FTestPlatformModule::EnsureCamera(UWorld* World, APlayerController* PlayerController)
{
	ACameraActor* Camera = CameraActor.Get();
	if (Camera == nullptr)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.Name = TEXT("TestPlatformCamera");
		Camera = World->SpawnActor<ACameraActor>(
			ACameraActor::StaticClass(), FTransform::Identity, Params);
		if (Camera == nullptr)
		{
			return;
		}
		if (UCameraComponent* CameraComponent = Camera->GetCameraComponent())
		{
			CameraComponent->SetFieldOfView(90.f);
			CameraComponent->bConstrainAspectRatio = false;
		}
		CameraActor = Camera;
		UE_LOG(LogTestPlatform, Log, TEXT("spawned runtime preview camera"));
	}
	// CARLA drives the view through the possessed spectator pawn, so the view
	// target is left alone (setting it just gets overridden every frame).
}

APawn* FTestPlatformModule::ResolveLiveEgoPawn(UWorld* World)
{
	if (World == nullptr || !bPolledEgoValid)
	{
		return nullptr;
	}
	const APawn* PlayerPawn = PlayerControllerPtr.IsValid() ? PlayerControllerPtr->GetPawn() : nullptr;
	if (CachedLiveEgoPawn.IsValid()
		&& CachedLiveEgoPawn->GetWorld() == World
		&& FVector::DistSquared2D(CachedLiveEgoPawn->GetActorLocation(), PolledEgoCm) < FMath::Square(2500.f))
	{
		return CachedLiveEgoPawn.Get();
	}
	CachedLiveEgoPawn.Reset();
	APawn* BestPawn = nullptr;
	float BestDistSq = FMath::Square(1500.f);
	for (TActorIterator<APawn> It(World); It; ++It)
	{
		APawn* Candidate = *It;
		if (!IsValid(Candidate) || Candidate == PlayerPawn
			|| Candidate->IsA<ASpectatorPawn>() || Candidate->IsA<ADefaultPawn>())
		{
			continue;
		}
		const float DistSq = FVector::DistSquared2D(Candidate->GetActorLocation(), PolledEgoCm);
		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			BestPawn = Candidate;
		}
	}
	if (BestPawn != nullptr)
	{
		CachedLiveEgoPawn = BestPawn;
	}
	return BestPawn;
}

void FTestPlatformModule::UpdateLiveFollowCameraPose(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	const bool bInRun = LastSessionState == TEXT("running")
		|| LastSessionState == TEXT("paused")
		|| LastSessionState == TEXT("stopping");
	if (!bInRun)
	{
		DesiredCameraFov = 90.f;
		return;
	}
	APawn* EgoPawn = ResolveLiveEgoPawn(World);
	if (EgoPawn == nullptr)
	{
		return;
	}

	const FVector EgoLoc = EgoPawn->GetActorLocation();
	const float EgoYawDeg = EgoPawn->GetActorRotation().Yaw;
	const float YawRad = FMath::DegreesToRadians(EgoYawDeg);
	const FVector Forward(FMath::Cos(YawRad), FMath::Sin(YawRad), 0.f);
	const FVector Right(-Forward.Y, Forward.X, 0.f);

	FVector CamLoc = EgoLoc;
	FRotator CamRot(-36.f, EgoYawDeg, 0.f);
	float TargetFov = 95.f;

	// Set to false to revert 1ST camera back to the front-windshield hood mount.
	constexpr bool bUseCabinInterior1ST = true;
	static const float GBevYawOffsets[4] = { 0.f, -90.f, 180.f, 90.f }; // Up, Right, Down, Left

	switch (ActiveRuntimeCameraMode)
	{
	case 1: // 1ST 主驾视角（车内驾驶位 / 可一键切换回前风挡）
		if (bUseCabinInterior1ST)
		{
			CamLoc = EgoLoc + Forward * 15.f - Right * 36.f + FVector(0.f, 0.f, 122.f);
			CamRot = FRotator(-4.f, EgoYawDeg, 0.f);
		}
		else
		{
			CamLoc = EgoLoc + Forward * 205.f + FVector(0.f, 0.f, 140.f);
			CamRot = FRotator(-4.f, EgoYawDeg, 0.f);
		}
		TargetFov = 95.f;
		break;
	case 2: // BEV 鸟瞰俯视（支持车头朝向屏幕 上/右/下/左 切换）
		CamLoc = EgoLoc + FVector(0.f, 0.f, 5800.f);
		CamRot = FRotator(-89.5f, EgoYawDeg + GBevYawOffsets[FMath::Clamp(ActiveBevOrient, 0, 3)], 0.f);
		TargetFov = 75.f;
		break;
	case 4: // LiDAR 高位 3/4 战术俯视（CARLA 原生 sensor.lidar.ray_cast）
		CamLoc = EgoLoc - Forward * 1600.f + FVector(0.f, 0.f, 1400.f);
		CamRot = FRotator(-38.f, EgoYawDeg, 0.f);
		TargetFov = 90.f;
		break;
	case 5: // SEG 语义分割（车顶前向广角，CARLA 原生 GTMaterial）
		CamLoc = EgoLoc + Forward * 210.f + FVector(0.f, 0.f, 160.f);
		CamRot = FRotator(-6.f, EgoYawDeg, 0.f);
		TargetFov = 100.f;
		break;
	case 0: // 3RD 追车视角（抬高俯仰并拉远，兼顾主车前后方交通流）
	case 3: // 4CH 四路环视（主视口保持 3RD）
	default:
		CamLoc = EgoLoc - Forward * 1900.f + FVector(0.f, 0.f, 1600.f);
		CamRot = FRotator(-36.f, EgoYawDeg, 0.f);
		TargetFov = 95.f;
		break;
	}

	DesiredCameraFov = TargetFov;
	CameraRig.SetFollowPose(CamLoc, CamRot);
	TickRuntimeSensors(World, EgoPawn);
}

void FTestPlatformModule::EnsureSensorRig(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	if (SensorRigActor.IsValid() && SensorRigActor->GetWorld() == World)
	{
		return;
	}
	DestroySensorRig();

	FActorSpawnParameters Params;
	Params.Name = TEXT("TestPlatformSensorRig");
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Rig = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (Rig == nullptr)
	{
		return;
	}
	USceneComponent* Root = NewObject<USceneComponent>(Rig, TEXT("SensorRigRoot"));
	Rig->SetRootComponent(Root);
	Root->RegisterComponent();
	SensorRigActor = Rig;

	// Allocate 4 surround capture targets (480x270 LDR, heavy post-process off).
	for (int32 i = 0; i < 4; ++i)
	{
		UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		RT->RenderTargetFormat = RTF_RGBA8;
		RT->ClearColor = FLinearColor(0.02f, 0.05f, 0.10f, 1.f);
		RT->InitAutoFormat(480, 270);
		RT->UpdateResourceImmediate(true);
		PipRenderTargets[i].Reset(RT);

		USceneCaptureComponent2D* Cap = NewObject<USceneCaptureComponent2D>(
			Rig, *FString::Printf(TEXT("PipCapture_%d"), i));
		Cap->SetupAttachment(Root);
		Cap->TextureTarget = RT;
		Cap->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
		Cap->FOVAngle = 100.f;
		Cap->bCaptureEveryFrame = false;
		Cap->bCaptureOnMovement = false;
		// Keep rendering/eye-adaptation state across captures so CARLA's physical
		// sky lighting doesn't blow out every frame to EV=0 white.
		Cap->bAlwaysPersistRenderingState = true;
		Cap->bCameraCutThisFrame = true;
		Cap->ShowFlags.SetBloom(false);
		Cap->ShowFlags.SetMotionBlur(false);
		Cap->ShowFlags.SetVolumetricFog(false);
		Cap->ShowFlags.SetGlobalIllumination(false);
		Cap->ShowFlags.SetEyeAdaptation(true);
		Cap->PostProcessSettings.bOverride_AutoExposureMethod = true;
		Cap->PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
		Cap->PostProcessSettings.bOverride_AutoExposureSpeedUp = true;
		Cap->PostProcessSettings.AutoExposureSpeedUp = 20.f;
		Cap->PostProcessSettings.bOverride_AutoExposureSpeedDown = true;
		Cap->PostProcessSettings.AutoExposureSpeedDown = 20.f;
		Cap->PostProcessSettings.bOverride_AutoExposureBias = true;
		Cap->PostProcessSettings.AutoExposureBias = 0.f;
		Cap->PostProcessBlendWeight = 1.0f;
		Cap->RegisterComponent();
		PipCaptures[i] = Cap;
	}

	// Allocate Semantic Segmentation capture target (512x288, GTMaterial + segmentation pass).
	UTextureRenderTarget2D* SegRT = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
	SegRT->RenderTargetFormat = RTF_RGBA8;
	SegRT->ClearColor = FLinearColor::Black;
	SegRT->InitAutoFormat(512, 288);
	SegRT->UpdateResourceImmediate(true);
	SegRenderTarget.Reset(SegRT);

	UTexture2D* SegTex = UTexture2D::CreateTransient(512, 288, PF_B8G8R8A8);
	if (SegTex != nullptr)
	{
		SegTex->SRGB = true;
		SegTex->Filter = TF_Nearest;
		SegTex->NeverStream = true;
		SegTex->UpdateResource();
		SegColorTexture.Reset(SegTex);
	}

	USceneCaptureComponent2D* SCap = NewObject<USceneCaptureComponent2D>(Rig, TEXT("SegCapture"));
	SCap->SetupAttachment(Root);
	SCap->TextureTarget = SegRT;
	SCap->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	SCap->FOVAngle = 100.f;
	SCap->bCaptureEveryFrame = false;
	SCap->bCaptureOnMovement = false;
	SCap->bRequiresSegmentationPass = true;
	SCap->ShowFlags.SetBloom(false);
	SCap->ShowFlags.SetMotionBlur(false);
	SCap->ShowFlags.SetVolumetricFog(false);
	SCap->ShowFlags.SetAntiAliasing(false);
	if (UMaterialInterface* GtMat = LoadObject<UMaterialInterface>(
		nullptr, TEXT("Material'/Carla/PostProcessingMaterials/GTMaterial.GTMaterial'")))
	{
		SCap->PostProcessSettings.AddBlendable(GtMat, 1.0f);
		SCap->PostProcessBlendWeight = 1.0f;
	}
	else
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("sensor rig: GTMaterial not found; SEG view falls back to raw capture"));
	}
	SCap->RegisterComponent();
	SegCapture = SCap;
}

void FTestPlatformModule::DestroySensorRig(bool bNotifyBackend)
{
	if (AActor* Rig = SensorRigActor.Get())
	{
		if (IsValid(Rig))
		{
			Rig->Destroy();
		}
	}
	if (bNotifyBackend)
	{
		SetBackendLidarEnabled(false);
	}
	else
	{
		bLidarBackendEnabled = false;
	}
	SensorRigActor.Reset();
	for (int32 i = 0; i < 4; ++i)
	{
		PipCaptures[i].Reset();
		PipRenderTargets[i].Reset();
	}
	SegCapture.Reset();
	SegRenderTarget.Reset();
	SegColorTexture.Reset();
	CachedLidarWorldPoints.Reset();
	LastLidarPointCount = 0;
	LastLidarTotalPoints = 0;
}

void FTestPlatformModule::SetBackendLidarEnabled(bool bEnable)
{
	if (bLidarBackendEnabled == bEnable)
	{
		return;
	}
	bLidarBackendEnabled = bEnable;
	if (!bEnable)
	{
		CachedLidarWorldPoints.Reset();
		LastLidarPointCount = 0;
		LastLidarTotalPoints = 0;
	}
	if (LastPolledSessionId.IsEmpty())
	{
		return;
	}
	FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(FString::Printf(TEXT("%s/sessions/%s/lidar"),
		*FTestPlatformModule::GetPanelUrl(), *LastPolledSessionId));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(bEnable ? TEXT("{\"enabled\":true}") : TEXT("{\"enabled\":false}"));
	Request->SetTimeout(5.f);
	Request->ProcessRequest();
}

void FTestPlatformModule::PollBackendLidarPoints()
{
	if (bLidarPollInFlight || !bLidarBackendEnabled || LastPolledSessionId.IsEmpty())
	{
		return;
	}
	bLidarPollInFlight = true;
	FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(FString::Printf(TEXT("%s/sessions/%s/lidar"),
		*FTestPlatformModule::GetPanelUrl(), *LastPolledSessionId));
	Request->SetVerb(TEXT("GET"));
	Request->SetTimeout(2.f);
	LidarPollRequest = Request;
	Request->OnProcessRequestComplete().BindLambda(
		[this, Alive = ModuleAlive](FHttpRequestPtr Req, FHttpResponsePtr Response, bool bConnected)
		{
			if (!Alive.IsValid() || !(*Alive))
			{
				return;
			}
			if (Req != LidarPollRequest)
			{
				return;
			}
			LidarPollRequest.Reset();
			bLidarPollInFlight = false;
			if (!bConnected || !Response.IsValid() || Response->GetResponseCode() != 200)
			{
				return;
			}
			TSharedPtr<FJsonObject> Root;
			const TSharedRef<TJsonReader<>> Reader =
				TJsonReaderFactory<>::Create(Response->GetContentAsString());
			if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
			{
				return;
			}
			double Total = 0.0;
			Root->TryGetNumberField(TEXT("total_points"), Total);
			LastLidarTotalPoints = static_cast<int32>(Total);

			const TArray<TSharedPtr<FJsonValue>>* PtsArr = nullptr;
			if (!Root->TryGetArrayField(TEXT("points"), PtsArr) || PtsArr == nullptr)
			{
				return;
			}
			TArray<FVector4f> Parsed;
			Parsed.Reserve(PtsArr->Num());
			for (const TSharedPtr<FJsonValue>& Item : *PtsArr)
			{
				const TArray<TSharedPtr<FJsonValue>>* Coords = nullptr;
				if (Item.IsValid() && Item->TryGetArray(Coords) && Coords != nullptr && Coords->Num() >= 4)
				{
					Parsed.Emplace(
						static_cast<float>((*Coords)[0]->AsNumber()),
						static_cast<float>((*Coords)[1]->AsNumber()),
						static_cast<float>((*Coords)[2]->AsNumber()),
						static_cast<float>((*Coords)[3]->AsNumber()));
				}
			}
			CachedLidarWorldPoints = MoveTemp(Parsed);
			LastLidarPointCount = CachedLidarWorldPoints.Num();
		});
	Request->ProcessRequest();
}

void FTestPlatformModule::TickRuntimeSensors(UWorld* World, APawn* EgoPawn)
{
	if (World == nullptr || EgoPawn == nullptr)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();

	if (ActiveRuntimeCameraMode == 3) // 4CH Surround: round-robin 1 camera/tick @ 24 Hz (eliminates 4x single-frame spikes)
	{
		EnsureSensorRig(World);
		if (Now - LastPipCaptureAt >= (1.0 / 24.0))
		{
			LastPipCaptureAt = Now;
			const FVector EgoLoc = EgoPawn->GetActorLocation();
			const float EgoYaw = EgoPawn->GetActorRotation().Yaw;
			const float YawRad = FMath::DegreesToRadians(EgoYaw);
			const FVector Forward(FMath::Cos(YawRad), FMath::Sin(YawRad), 0.f);
			const FVector Right(-Forward.Y, Forward.X, 0.f);

			const FVector Offsets[4] = {
				Forward * 215.f + FVector(0.f, 0.f, 120.f),                 // 前向广角
				-Forward * 240.f + FVector(0.f, 0.f, 130.f),                // 正后倒车
				Forward * 80.f - Right * 115.f + FVector(0.f, 0.f, 120.f),  // 左翼侧视
				Forward * 80.f + Right * 115.f + FVector(0.f, 0.f, 120.f),  // 右翼侧视
			};
			const float YawOffsets[4] = { 0.f, 180.f, -90.f, 90.f };
			const int32 CamIdx = PipCaptureCursor & 3;
			PipCaptureCursor = (PipCaptureCursor + 1) & 3;
			if (USceneCaptureComponent2D* Cap = PipCaptures[CamIdx].Get())
			{
				Cap->SetWorldLocationAndRotation(
					EgoLoc + Offsets[CamIdx], FRotator(-6.f, EgoYaw + YawOffsets[CamIdx], 0.f));
				Cap->CaptureScene();
			}
		}
	}
	else if (ActiveRuntimeCameraMode == 4) // Native CARLA LiDAR
	{
		if (!bLidarBackendEnabled)
		{
			SetBackendLidarEnabled(true);
		}
		if (Now - LastLidarPollAt >= (1.0 / 10.0))
		{
			LastLidarPollAt = Now;
			PollBackendLidarPoints();
		}
		if (Now - LastLidarScanAt >= 0.10)
		{
			LastLidarScanAt = Now;
			TickLidarOverlay(World, EgoPawn);
		}
	}
	else if (ActiveRuntimeCameraMode == 5) // SEG @ 8 Hz (CARLA native GTMaterial + in-place RHI update)
	{
		EnsureSensorRig(World);
		if (Now - LastSegCaptureAt >= (1.0 / 8.0))
		{
			LastSegCaptureAt = Now;
			TickSegCapture(World, EgoPawn);
		}
	}

	if (HoloHost.IsValid())
	{
		const bool bSensorMetaChanged =
			(ActiveRuntimeCameraMode != LastPushedSensorCameraMode)
			|| (LastLidarPointCount != LastPushedLidarPointCount)
			|| (LastLidarTotalPoints != LastPushedLidarTotalPoints);
		if (bSensorMetaChanged)
		{
			LastPushedSensorCameraMode = ActiveRuntimeCameraMode;
			LastPushedLidarPointCount = LastLidarPointCount;
			LastPushedLidarTotalPoints = LastLidarTotalPoints;
			HoloHost->SetRuntimeSensorFeeds(
				PipRenderTargets[0].Get(), PipRenderTargets[1].Get(),
				PipRenderTargets[2].Get(), PipRenderTargets[3].Get(),
				SegColorTexture.Get(), LastLidarPointCount, LastLidarTotalPoints);
		}
	}
}

void FTestPlatformModule::TickLidarOverlay(UWorld* World, APawn* EgoPawn)
{
	const FVector EgoLoc = EgoPawn->GetActorLocation();
	const float BaseZ = EgoLoc.Z;
	constexpr float LifetimeS = 0.14f;

	// Draw 10 / 20 / 30 m ground distance rings
	const FVector RingCenter = EgoLoc + FVector(0.f, 0.f, 12.f);
	for (float RadiusM : { 10.f, 20.f, 30.f })
	{
		DrawDebugCircle(World, RingCenter, RadiusM * 100.f, 64,
			FColor(34, 211, 238, 120), false, LifetimeS, 0, 2.f,
			FVector(1.f, 0.f, 0.f), FVector(0.f, 1.f, 0.f), false);
	}

	// Render native CARLA sensor.lidar.ray_cast world-space point cloud.
	for (const FVector4f& Pt : CachedLidarWorldPoints)
	{
		const FVector WorldPos(Pt.X, Pt.Y, Pt.Z);
		const float RelZCm = Pt.Z - BaseZ;
		const float Intensity = Pt.W;
		FColor PtColor;
		if (RelZCm < 25.f)
		{
			PtColor = FColor(30, 120, 210); // ground
		}
		else if (Intensity > 0.72f || RelZCm > 220.f)
		{
			PtColor = FColor(251, 170, 36); // high-reflectivity / tall structures
		}
		else
		{
			PtColor = FColor(45, 235, 210); // vehicles / low obstacles
		}
		DrawDebugPoint(World, WorldPos, 5.f, PtColor, false, LifetimeS);
	}
}

void FTestPlatformModule::TickSegCapture(UWorld* World, APawn* EgoPawn)
{
	USceneCaptureComponent2D* Cap = SegCapture.Get();
	UTextureRenderTarget2D* RT = SegRenderTarget.Get();
	UTexture2D* OutTex = SegColorTexture.Get();
	if (Cap == nullptr || RT == nullptr || OutTex == nullptr)
	{
		return;
	}

	const FVector EgoLoc = EgoPawn->GetActorLocation();
	const float EgoYaw = EgoPawn->GetActorRotation().Yaw;
	const float YawRad = FMath::DegreesToRadians(EgoYaw);
	const FVector Forward(FMath::Cos(YawRad), FMath::Sin(YawRad), 0.f);
	Cap->SetWorldLocationAndRotation(EgoLoc + Forward * 210.f + FVector(0.f, 0.f, 160.f), FRotator(-6.f, EgoYaw, 0.f));
	Cap->CaptureScene();

	// Official CARLA 29-class CityScapes semantic palette (indexed by semantic tag ID in R channel).
	static const FColor CityScapesLUT[29] = {
		FColor(0, 0, 0),       // 0 Unlabeled
		FColor(128, 64, 128),  // 1 Roads
		FColor(244, 35, 232),  // 2 Sidewalks
		FColor(70, 70, 70),    // 3 Buildings
		FColor(102, 102, 156), // 4 Walls
		FColor(190, 153, 153), // 5 Fences
		FColor(153, 153, 153), // 6 Poles
		FColor(250, 170, 30),  // 7 TrafficLight
		FColor(220, 220, 0),   // 8 TrafficSign
		FColor(107, 142, 35),  // 9 Vegetation
		FColor(152, 251, 152), // 10 Terrain
		FColor(70, 130, 180),  // 11 Sky
		FColor(220, 20, 60),   // 12 Pedestrians
		FColor(255, 0, 0),     // 13 Rider
		FColor(0, 0, 142),     // 14 Car
		FColor(0, 0, 70),      // 15 Truck
		FColor(0, 60, 100),    // 16 Bus
		FColor(0, 80, 100),    // 17 Train
		FColor(0, 0, 230),     // 18 Motorcycle
		FColor(119, 11, 32),   // 19 Bicycle
		FColor(110, 190, 160), // 20 Static
		FColor(170, 120, 50),  // 21 Dynamic
		FColor(55, 90, 80),    // 22 Other
		FColor(45, 60, 150),   // 23 Water
		FColor(157, 234, 50),  // 24 RoadLines
		FColor(81, 0, 81),     // 25 Ground
		FColor(150, 100, 100), // 26 Bridge
		FColor(230, 150, 140), // 27 RailTrack
		FColor(180, 165, 180), // 28 GuardRail
	};

	FRenderTarget* TargetRes = RT->GameThread_GetRenderTargetResource();
	if (TargetRes == nullptr)
	{
		return;
	}
	const int32 W = OutTex->GetSizeX();
	const int32 H = OutTex->GetSizeY();
	const int32 PixelCount = W * H;
	SegReadBuffer.Reset();
	SegReadBuffer.Reserve(PixelCount);
	FReadSurfaceDataFlags ReadFlags(RCM_UNorm);
	ReadFlags.SetLinearToGamma(false);
	if (!TargetRes->ReadPixels(SegReadBuffer, ReadFlags) || SegReadBuffer.Num() != PixelCount)
	{
		return;
	}
	// Upload in-place via UpdateTextureRegions instead of calling UpdateResource(),
	// avoiding full GPU texture destruction/recreation on every capture.
	const uint32 DataBytes = static_cast<uint32>(PixelCount) * sizeof(FColor);
	FColor* UploadPixels = static_cast<FColor*>(FMemory::Malloc(DataBytes));
	for (int32 i = 0; i < PixelCount; ++i)
	{
		const uint8 TagId = SegReadBuffer[i].R;
		FColor C = (TagId < 29) ? CityScapesLUT[TagId] : FColor(55, 90, 80);
		C.A = 255;
		UploadPixels[i] = C;
	}
	FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, W, H);
	OutTex->UpdateTextureRegions(
		0, 1, Region, static_cast<uint32>(W * sizeof(FColor)), sizeof(FColor),
		reinterpret_cast<uint8*>(UploadPixels),
		[](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
		{
			FMemory::Free(SrcData);
			delete Regions;
		});
}

void FTestPlatformModule::UpdateEvalReportCamera(float DeltaTime)
{
	const bool bWantEval = bHoloMode && HoloHost.IsValid() && HoloHost->IsEvaluationReportVisible();
	if (!bWantEval)
	{
		if (bEvalCameraActive)
		{
			bEvalCameraActive = false;
			bHasEvalCamPose = false;
			if (HoloHost.IsValid())
			{
				HoloHost->SetEvalMapCameraProjection(FEvalMapCameraProjection());
			}
			CameraRig.EnterPreview(0.65f);
		}
		return;
	}

	bEvalCameraActive = true;

	FVector4 PlotRect(0.021f, 0.211f, 0.628f, 0.439f);
	FIntPoint ViewportPx(1920, 1080);
	if (!HoloHost->GetEvalPlotViewportRect(PlotRect, ViewportPx) || RacingLineRouteCm.Num() < 2)
	{
		FEvalMapCameraProjection Invalid;
		HoloHost->SetEvalMapCameraProjection(Invalid);
		return;
	}

	// Route bounds in world metres (matching session_runner.py::_fit_overview_camera).
	double MinX = DBL_MAX, MaxX = -DBL_MAX, MinY = DBL_MAX, MaxY = -DBL_MAX, SumZCm = 0.0;
	for (const FVector& PtCm : RacingLineRouteCm)
	{
		const double Xm = PtCm.X * 0.01;
		const double Ym = PtCm.Y * 0.01;
		MinX = FMath::Min(MinX, Xm);
		MaxX = FMath::Max(MaxX, Xm);
		MinY = FMath::Min(MinY, Ym);
		MaxY = FMath::Max(MaxY, Ym);
		SumZCm += PtCm.Z;
	}
	const double AvgZCm = SumZCm / RacingLineRouteCm.Num();
	const double AvgZM = AvgZCm * 0.01;
	const double Cx = (MinX + MaxX) * 0.5;
	const double Cy = (MinY + MaxY) * 0.5;
	EvalRouteCenterCm = FVector(Cx * 100.0, Cy * 100.0, AvgZCm);

	constexpr double EvalPitchDeg = -89.5;
	constexpr double EvalFovDeg = 90.0;
	constexpr double MarginFrac = 0.16;
	const double Vw = FMath::Max(1.0, double(ViewportPx.X));
	const double Vh = FMath::Max(1.0, double(ViewportPx.Y));
	const double Focal = (Vw * 0.5) / FMath::Tan(FMath::DegreesToRadians(EvalFovDeg * 0.5));

	const double Rx = PlotRect.X;
	const double Ry = PlotRect.Y;
	const double Rw = FMath::Max(0.05, double(PlotRect.Z));
	const double Rh = FMath::Max(0.05, double(PlotRect.W));
	const double UsableW = FMath::Max(1.0, Rw * (1.0 - MarginFrac) * Vw);
	const double UsableH = FMath::Max(1.0, Rh * (1.0 - MarginFrac) * Vh);

	const double ExtentX = FMath::Max(10.0, MaxX - MinX); // screen vertical (yaw=0 -> +X is up)
	const double ExtentY = FMath::Max(10.0, MaxY - MinY); // screen horizontal (yaw=0 -> +Y is right)
	double HeightM = FMath::Max(80.0, FMath::Max(Focal * ExtentY / UsableW, Focal * ExtentX / UsableH));

	const double OffsetPxX = ((Rx + Rw * 0.5) - 0.5) * Vw;
	const double OffsetPxY = ((Ry + Rh * 0.5) - 0.5) * Vh;
	const double PitchRad = FMath::DegreesToRadians(EvalPitchDeg);
	const double AxisX = FMath::Cos(PitchRad);
	const double AxisZ = -FMath::Sin(PitchRad);

	auto SolveXY = [&](double UseH) -> FVector2D
	{
		const double Denom = FMath::Max(1e-9, AxisZ + OffsetPxY * AxisX / Focal);
		const double Dx = UseH * (AxisX - OffsetPxY * AxisZ / Focal) / Denom;
		const double Depth = FMath::Max(1e-6, AxisX * Dx + AxisZ * UseH);
		const double Dy = OffsetPxX * Depth / Focal;
		return FVector2D(Cx - Dx, Cy - Dy);
	};

	FVector2D CamXY = SolveXY(HeightM);
	const double CentrePxX = Vw * 0.5 + OffsetPxX;
	const double CentrePxY = Vh * 0.5 + OffsetPxY;
	for (int32 Iter = 0; Iter < 6; ++Iter)
	{
		double Worst = 1.0;
		for (double CornerX : { MinX, MaxX })
		{
			for (double CornerY : { MinY, MaxY })
			{
				const double Dx = CornerX - CamXY.X;
				const double Dy = CornerY - CamXY.Y;
				const double Depth = FMath::Max(1e-6, AxisX * Dx + AxisZ * HeightM);
				const double Up = AxisZ * Dx - AxisX * HeightM;
				const double Px = Vw * 0.5 + Focal * Dy / Depth;
				const double Py = Vh * 0.5 - Focal * Up / Depth;
				Worst = FMath::Max(Worst, FMath::Abs(Px - CentrePxX) / (UsableW * 0.5));
				Worst = FMath::Max(Worst, FMath::Abs(Py - CentrePxY) / (UsableH * 0.5));
			}
		}
		if (Worst <= 1.0)
		{
			break;
		}
		HeightM *= Worst * 1.02;
		CamXY = SolveXY(HeightM);
	}

	const FVector TargetLocCm(CamXY.X * 100.0, CamXY.Y * 100.0, (AvgZM + HeightM) * 100.0);
	const FRotator TargetRot(static_cast<float>(EvalPitchDeg), 0.f, 0.f);
	if (!bHasEvalCamPose)
	{
		if (CameraRig.HasCurrentPose())
		{
			EvalCamLocCm = CameraRig.GetCurrentLocation();
			EvalCamRot = CameraRig.GetCurrentRotation();
		}
		else
		{
			EvalCamLocCm = TargetLocCm;
			EvalCamRot = TargetRot;
		}
		bHasEvalCamPose = true;
	}
	else
	{
		const float SafeDt = FMath::Clamp(DeltaTime, 0.f, 0.1f);
		const float Blend = 1.f - FMath::Exp(-9.f * SafeDt);
		EvalCamLocCm = FMath::Lerp(EvalCamLocCm, TargetLocCm, Blend);
		EvalCamRot = FQuat::Slerp(EvalCamRot.Quaternion(), TargetRot.Quaternion(), Blend).Rotator();
	}

	DesiredCameraFov = static_cast<float>(EvalFovDeg);

	// Push live projection once yaw/pitch settle near top-down so markers never drift during zoom-out.
	FEvalMapCameraProjection Proj;
	Proj.bValid = (FMath::Abs(EvalCamRot.Pitch - static_cast<float>(EvalPitchDeg)) < 2.0f
		&& FMath::Abs(FMath::FindDeltaAngleDegrees(EvalCamRot.Yaw, 0.f)) < 2.0f);
	Proj.CamLocCm = EvalCamLocCm;
	Proj.PitchDeg = static_cast<float>(EvalCamRot.Pitch);
	Proj.FovDeg = DesiredCameraFov;
	Proj.AvgRouteZCm = static_cast<float>(AvgZCm);
	Proj.ViewportPx = FVector2D(Vw, Vh);
	Proj.PlotNormRect = PlotRect;
	HoloHost->SetEvalMapCameraProjection(Proj);
}

void FTestPlatformModule::ApplyCameraPose()
{
	ACameraActor* Camera = CameraActor.Get();
	const bool bUseEval = bEvalCameraActive && bHasEvalCamPose;
	if (Camera == nullptr || (!bUseEval && !CameraRig.HasCurrentPose()))
	{
		return; // no session yet: leave the engine's own camera alone
	}
	const FVector Pose = bUseEval ? EvalCamLocCm : CameraRig.GetCurrentLocation();
	const FRotator PoseRot = bUseEval ? EvalCamRot : CameraRig.GetCurrentRotation();
	Camera->SetActorLocationAndRotation(Pose, PoseRot);
	if (UCameraComponent* CameraComponent = Camera->GetCameraComponent())
	{
		CameraComponent->SetFieldOfView(DesiredCameraFov);
	}

	// The rendered view follows the spectator pawn that the player controller
	// possesses, so that is what has to move. Teleporting it is what CARLA's own
	// spectator API does under the hood.
	if (APlayerController* PlayerController = PlayerControllerPtr.Get())
	{
		const bool bInRun = LastSessionState == TEXT("running")
			|| LastSessionState == TEXT("paused")
			|| LastSessionState == TEXT("stopping");
		const bool bLockCamera = bInRun || bUseEval;
		if (bLockCamera != bRunCameraInputLocked)
		{
			bRunCameraInputLocked = bLockCamera;
			if (bLockCamera)
			{
				PlayerController->SetIgnoreLookInput(true);
				PlayerController->SetIgnoreMoveInput(true);
			}
			else
			{
				PlayerController->ResetIgnoreLookInput();
				PlayerController->ResetIgnoreMoveInput();
			}
		}
		if (APlayerCameraManager* CamMgr = PlayerController->PlayerCameraManager)
		{
			if (bLockCamera)
			{
				CamMgr->SetFOV(DesiredCameraFov);
			}
			else
			{
				CamMgr->UnlockFOV();
			}
		}
		if (APawn* Spectator = PlayerController->GetPawn())
		{
			Spectator->SetActorLocationAndRotation(Pose, PoseRot);
		}
		else if (PlayerController->GetViewTarget() != Camera)
		{
			PlayerController->SetViewTargetWithBlend(Camera, 0.f);
		}
	}
}

void FTestPlatformModule::ApplyInputMode(bool bCaptureForUI)
{
	APlayerController* PlayerController = PlayerControllerPtr.Get();
	if (PlayerController == nullptr)
	{
		return;
	}
	const bool bInRun = LastSessionState == TEXT("running")
		|| LastSessionState == TEXT("paused")
		|| LastSessionState == TEXT("stopping");
	const bool bUseUIOnly = bCaptureForUI && bInRun;
	if (bUseUIOnly)
	{
		FInputModeUIOnly Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		bool bKeepCurrentFocus = false;
		if (FSlateApplication::IsInitialized())
		{
			if (TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetKeyboardFocusedWidget())
			{
				bKeepCurrentFocus = Focused->GetTypeAsString().Contains(TEXT("EditableText"));
			}
		}
		if (!bKeepCurrentFocus && bHoloMode && HoloHost.IsValid())
		{
			if (TSharedPtr<SWidget> Shell = HoloHost->BuiltShell())
			{
				Mode.SetWidgetToFocus(Shell);
			}
		}
		PlayerController->SetInputMode(Mode);
		PlayerController->bShowMouseCursor = true;
	}
	else if (bCaptureForUI)
	{
		FInputModeGameAndUI Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		Mode.SetHideCursorDuringCapture(false);
		PlayerController->SetInputMode(Mode);
		PlayerController->bShowMouseCursor = true;
	}
	else
	{
		PlayerController->SetInputMode(FInputModeGameOnly());
		PlayerController->bShowMouseCursor = false;
	}
	bUICaptured = bCaptureForUI;
	bUICapturedUIOnly = bUseUIOnly;
}

void FTestPlatformModule::PushFrameRateToUI()
{
	if (!UI.IsValid() || SmoothedFrameSeconds <= 0.0)
	{
		return;
	}
	// Only touch the widget when the rendered text would actually change. A steady
	// frame rate then costs two integer comparisons per frame and no Slate work;
	// the widget is never rebuilt, only its text replaced (see STestPlatformUI).
	//
	// Below 10 fps the chip shows one decimal (see SetFrameRate), so "unchanged"
	// has to be judged at that resolution too. Comparing whole fps here would
	// collapse 0.6 and 1.4 onto the same bucket and freeze the readout again --
	// silently, one layer below the guard that was just widened.
	const double RawFps = 1.0 / SmoothedFrameSeconds;
	const int32 Fps = FMath::RoundToInt(RawFps < 9.95 ? RawFps * 10.0 : RawFps);
	const int32 FrameTenthsMs = FMath::RoundToInt(SmoothedFrameSeconds * 1000.0 * 10.0);
	const bool bVisible = CVarFps.GetValueOnGameThread() != 0;
	if (Fps == LastPushedFps && FrameTenthsMs == LastPushedFrameTenthsMs
		&& bVisible == bLastPushedFpsVisible)
	{
		return;
	}
	LastPushedFps = Fps;
	LastPushedFrameTenthsMs = FrameTenthsMs;
	bLastPushedFpsVisible = bVisible;
	// GEngine->GetMaxFPS() is t.MaxFPS as the engine sees it (0 = uncapped). It
	// lets the tooltip say whether the number is the machine's own limit or a cap
	// somebody set, which is the first thing to check when the chip looks wrong.
	const float MaxFpsClamp = GEngine != nullptr ? GEngine->GetMaxFPS() : 0.f;
	UI->SetFrameRate(static_cast<float>(SmoothedFrameSeconds), bVisible, MaxFpsClamp);
}

// ---------------------------------------------------------------------- //
// session polling
// ---------------------------------------------------------------------- //
bool FTestPlatformModule::TickSessionPoll(float DeltaTime)
{
	static double LastReadyCheck = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (UI.IsValid() && (Now - LastReadyCheck) > 2.0)
	{
		LastReadyCheck = Now;
		if (!UI->IsBackendReady())
		{
			TryStartBackend();
		}
	}
	// The HTTP layer can log "HTTP request timed out" and still never call the
	// completion (seen while the game thread is blocked by a map load at a low
	// frame rate). bPollInFlight is the only thing that stops the chain, so
	// reclaim the slot on a deadline of our own: one lost answer must cost one
	// budget, never the poll itself.
	if (bPollInFlight && PollStartedAt > 0.0
		&& (Now - PollStartedAt) > static_cast<double>(SessionPollTimeoutSeconds) + 5.0)
	{
		const float Previous = SessionPollTimeoutSeconds;
		SessionPollTimeoutSeconds =
			FMath::Min(Previous * 2.0f, kSessionPollTimeoutMaxSeconds);
		UE_LOG(LogTestPlatform, Warning,
			TEXT("session poll slot reclaimed after %.1f s with no completion (the HTTP layer ")
			TEXT("dropped the answer); next poll waits up to %.0f s -- the panel stays polled"),
			Now - PollStartedAt, SessionPollTimeoutSeconds);
		GLog->Flush();
		if (PollRequest.IsValid())
		{
			PollRequest->OnProcessRequestComplete().Unbind();
			PollRequest->CancelRequest();
			PollRequest.Reset();
		}
		bPollInFlight = false;
		PollStartedAt = 0.0;
	}
	RequestSessionState();
	return true;
}

void FTestPlatformModule::RequestSessionState()
{
	if (bPollInFlight)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (LastSessionPollAt > 0.0 && (Now - LastSessionPollAt) < kSessionPollMinIntervalSeconds)
	{
		return;
	}
	bPollInFlight = true;
	FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(FTestPlatformModule::GetPanelUrl() + TEXT("/sessions/current"));
	Request->SetVerb(TEXT("GET"));
	// Intentional: a timeout is a budget, not a liveness check. The backend
	// answers this from the game thread, and at 0.5 fps one tick alone is 2 s,
	// so 2 s could never be met by a healthy but slow backend (that fixed value
	// is what starved the poll). See SessionPollTimeoutSeconds.
	Request->SetTimeout(SessionPollTimeoutSeconds);
	LastSessionPollAt = Now;
	PollStartedAt = Now;
	Request->OnProcessRequestComplete().BindRaw(
		this, &FTestPlatformModule::OnSessionStateResponse);
	PollRequest = Request;
	if (!Request->ProcessRequest())
	{
		bPollInFlight = false;
	}
}

void FTestPlatformModule::OnSessionStateResponse(
	FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnectedSuccessfully)
{
	if (Request != PollRequest)
	{
		return;
	}
	PollRequest.Reset();
	bPollInFlight = false;
	const double Elapsed = (PollStartedAt > 0.0) ? (FPlatformTime::Seconds() - PollStartedAt) : 0.0;
	PollStartedAt = 0.0;
	if (!bConnectedSuccessfully || !Response.IsValid() || Response->GetResponseCode() != 200)
	{
		// Deliberately keep the UI's in-flight flag as it is: a missed poll (the
		// panel itself is frozen during a map load) is not evidence that the load
		// ended. It clears on the next real answer, or the chip falls back to
		// 未知 on its own because /health stops answering as well.
		//
		// A miss also raises the budget instead of retrying with the same one: a
		// slow backend is still a live backend. Self-healing is not lost -- the
		// in-flight flag is already cleared, so the next tick re-issues the poll
		// by itself; this only stops it from asking forever for an answer that
		// structurally cannot fit the old budget.
		//
		// But only a miss that actually ran out of its budget is evidence of
		// slowness. A request that fails long before its budget expires did not
		// get a slow answer, it got no connection: the backend was killed. Raising
		// the budget there would make the next polls wait 60 s for a connection
		// that cannot arrive, and those 60 s are exactly the game-thread block the
		// health chip would then have to explain. A fast failure therefore resets
		// the budget instead of growing it.
		const float Previous = SessionPollTimeoutSeconds;
		const bool bRanOutOfBudget = static_cast<float>(Elapsed) >= Previous * 0.9f;
		SessionPollTimeoutSeconds = bRanOutOfBudget
			? FMath::Min(Previous * 2.0f, kSessionPollTimeoutMaxSeconds)
			: kSessionPollTimeoutMinSeconds;
		if (SessionPollTimeoutSeconds > Previous)
		{
			UE_LOG(LogTestPlatform, Warning,
				TEXT("session poll gave no answer within %.0f s (%.1f s elapsed); ")
				TEXT("next poll waits up to %.0f s -- slow backend, not a dead one"),
				Previous, Elapsed, SessionPollTimeoutSeconds);
			GLog->Flush();
		}
		else if (SessionPollTimeoutSeconds < Previous && Elapsed > 0.0)
		{
			UE_LOG(LogTestPlatform, Warning,
				TEXT("session poll failed after %.1f s of its %.0f s budget -- the backend is gone, ")
				TEXT("not slow; timeout back to %.0f s so a dead backend is not waited out"),
				Elapsed, Previous, SessionPollTimeoutSeconds);
			GLog->Flush();
		}
		return;
	}
	if (SessionPollTimeoutSeconds > kSessionPollTimeoutMinSeconds)
	{
		UE_LOG(LogTestPlatform, Log,
			TEXT("session poll answered again in %.1f s; timeout back to %.0f s"),
			Elapsed, kSessionPollTimeoutMinSeconds);
		GLog->Flush();
		SessionPollTimeoutSeconds = kSessionPollTimeoutMinSeconds;
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader =
		TJsonReaderFactory<>::Create(Response->GetContentAsString());
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return;
	}
	FString State = TEXT("none");
	Root->TryGetStringField(TEXT("state"), State);
	HandleSessionState(State, Root);
}

void FTestPlatformModule::HandleSessionState(
	const FString& State, const TSharedPtr<FJsonObject>& Root)
{
	const TSharedPtr<FJsonObject>* Cameras = nullptr;
	if (Root->TryGetObjectField(TEXT("cameras"), Cameras) && Cameras && Cameras->IsValid())
	{
		auto ReadPose = [&](const TCHAR* Key, FVector& OutLocation, FRotator& OutRotation) -> bool
		{
			const TSharedPtr<FJsonObject>* Pose = nullptr;
			if (!(*Cameras)->TryGetObjectField(Key, Pose) || Pose == nullptr || !Pose->IsValid())
			{
				return false;
			}
			double X = 0.0, Y = 0.0, Z = 0.0, Pitch = 0.0, Yaw = 0.0, Roll = 0.0;
			(*Pose)->TryGetNumberField(TEXT("x"), X);
			(*Pose)->TryGetNumberField(TEXT("y"), Y);
			(*Pose)->TryGetNumberField(TEXT("z"), Z);
			(*Pose)->TryGetNumberField(TEXT("pitch"), Pitch);
			(*Pose)->TryGetNumberField(TEXT("yaw"), Yaw);
			(*Pose)->TryGetNumberField(TEXT("roll"), Roll);
			OutLocation = FVector(X, Y, Z);
			OutRotation = FRotator(Pitch, Yaw, Roll);
			return true;
		};

		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		if (ReadPose(TEXT("preview"), Location, Rotation))
		{
			CameraRig.SetPreviewPose(Location, Rotation);
		}
		if (!CachedLiveEgoPawn.IsValid() && ReadPose(TEXT("follow"), Location, Rotation))
		{
			CameraRig.SetFollowPose(Location, Rotation);
		}
	}

	// `/sessions/current` names the session it is answering for, so an error can
	// be attributed: the id that comes back is the one the previous preview
	// request has to be compared against (B8). A poll with nothing current
	// answers `id: null`, which leaves this empty.
	FString PolledSessionId;
	Root->TryGetStringField(TEXT("id"), PolledSessionId);
	LastPolledSessionId = PolledSessionId;

	// A session that ended in error will never deliver the world change the panel
	// asked for, so that map must not stay armed as the expected preview. The arm
	// is *not* what keeps the panel up any more -- see the panel gate below.
	bSessionErrored = State == TEXT("error");
	if (bSessionErrored)
	{
		// ...but only an error of the session this request created is a verdict
		// on it. While POST /preview_map is still retiring the previous session
		// it stays `current` -- and a session that ended in `error` keeps that
		// state through destroy() -- so every poll in that window describes the
		// session the panel is replacing. Clearing the expectation on such an
		// answer is the B8 race: the preview then lands as a world change
		// nobody requested and the panel leaves the viewport. Distinct session
		// ids never collide (they carry a uuid), so an id mismatch really is
		// another session talking -- and an error of another session is never
		// a verdict on this request.
		const bool bIsRequestSession = !PreviewSessionId.IsEmpty()
			&& PolledSessionId == PreviewSessionId;
		if (!ExpectedPreviewMap.IsEmpty() && !bIsRequestSession)
		{
			UE_LOG(LogTestPlatform, Log,
				TEXT("panel gate: keeping the expected preview %s: the error is from session %s, which is not the session this request created (%s) (B8)"),
				*ExpectedPreviewMap, *PolledSessionId, *PreviewSessionId);
			GLog->Flush();
		}
		else
		{
			ClearExpectedPreview(TEXT("the session reported an error"));
		}
	}

	// The expectation is only good while its world change can still arrive: a
	// request that is older than the panel's own load budget has failed in a
	// way nobody reports, and an armed expectation would go on mislabelling
	// later loads of that town.
	if (!ExpectedPreviewMap.IsEmpty() && ExpectedPreviewArmedAt > 0.0
		&& FPlatformTime::Seconds() - ExpectedPreviewArmedAt > kExpectedPreviewMaxAgeSeconds)
	{
		ClearExpectedPreview(TEXT("the requested world change did not arrive in time"));
	}

	if (State != LastSessionState)
	{
		LastSessionState = State;

		// Run layout vs config layout. A session in `running` shows the panel's
		// minimal state (top bar + run bar); `stopping` is still a run -- the
		// backend sets it before it joins the tick thread, so treating it as
		// "not running" is exactly the gap that used to lose the panel (F2 #1).
		const bool bInRun = State == TEXT("running") || State == TEXT("paused") || State == TEXT("stopping");
		SetPanelRunMode(bInRun);
		if (State == TEXT("running") || State == TEXT("paused") || State == TEXT("stopping"))
		{
			CameraRig.EnterFollow(0.9f);
		}
		else if (State == TEXT("preview"))
		{
			ActiveRuntimeCameraMode = 0;
			ActiveBevOrient = 0;
			DesiredCameraFov = 90.f;
			SetBackendLidarEnabled(false);
			CameraRig.SetFollowTight(false);
			CameraRig.EnterPreview(0.9f);
		}
		else if (State == TEXT("stopped") || State == TEXT("finished") || State == TEXT("error"))
		{
			// Any way out of a run pulls the camera back to the overview. This is
			// deliberately not conditioned on Previous ∈ {running, preview} any
			// more: a stop goes running -> stopping -> stopped, and `error` can
			// arrive from anywhere.
			ActiveRuntimeCameraMode = 0;
			ActiveBevOrient = 0;
			DesiredCameraFov = 90.f;
			SetBackendLidarEnabled(false);
			CameraRig.SetFollowTight(false);
			CameraRig.EnterPreview(1.0f);
		}
	}

	// feed the frame so its top bar / status line follow the real backend state
	if (UI.IsValid())
	{
		FSessionStatus Status;
		Status.bValid = Root.IsValid();
		Root->TryGetStringField(TEXT("id"), Status.Id);
		Root->TryGetStringField(TEXT("state"), Status.State);
		Root->TryGetStringField(TEXT("error"), Status.Error);
		Root->TryGetStringField(TEXT("map"), Status.MapId);
		double Tick = 0.0, Events = 0.0, SimTime = 0.0, TrafficN = 0.0, WalkersN = 0.0, MaxDur = 0.0;
		if (Root->TryGetNumberField(TEXT("tick"), Tick)) { Status.Tick = static_cast<int32>(Tick); }
		if (Root->TryGetNumberField(TEXT("events"), Events)) { Status.Events = static_cast<int32>(Events); }
		if (Root->TryGetNumberField(TEXT("traffic"), TrafficN)) { Status.TrafficCount = static_cast<int32>(TrafficN); }
		if (Root->TryGetNumberField(TEXT("walkers"), WalkersN)) { Status.WalkerCount = static_cast<int32>(WalkersN); }
		if (Root->TryGetNumberField(TEXT("sim_time"), SimTime)) { Status.SimTime = static_cast<float>(SimTime); }
		if (Root->TryGetNumberField(TEXT("max_duration_s"), MaxDur)) { Status.MaxDurationS = static_cast<float>(MaxDur); }
		bool bArrivedFlag = false;
		Status.bArrived = Root->TryGetBoolField(TEXT("arrived"), bArrivedFlag) && bArrivedFlag;
		Root->TryGetStringField(TEXT("stop_reason"), Status.StopReason);
		Root->TryGetStringField(TEXT("output_dir"), Status.OutputDir);
		const TSharedPtr<FJsonObject>* RouteObj = nullptr;
		if (Root->TryGetObjectField(TEXT("route"), RouteObj) && RouteObj && RouteObj->IsValid())
		{
			const TSharedPtr<FJsonObject>* PlanObj = nullptr;
			if ((*RouteObj)->TryGetObjectField(TEXT("plan"), PlanObj) && PlanObj && PlanObj->IsValid())
			{
				double PlanLen = 0.0;
				if ((*PlanObj)->TryGetNumberField(TEXT("length_m"), PlanLen))
				{
					Status.PlanLengthM = static_cast<float>(PlanLen);
				}
			}
		}
		// The clock the session is really running at: the sync chip is painted
		// from this, so it cannot keep claiming a fixed delta the simulator has
		// dropped.
		bool bSyncMode = false;
		Status.bSyncMode = Root->TryGetBoolField(TEXT("sync_mode"), bSyncMode) && bSyncMode;
		bool bSyncLost = false;
		Status.bSyncLost = Root->TryGetBoolField(TEXT("sync_lost"), bSyncLost) && bSyncLost;
		double FixedDelta = 0.0;
		if (Root->TryGetNumberField(TEXT("fixed_delta"), FixedDelta))
		{
			Status.FixedDelta = static_cast<float>(FixedDelta);
		}
		// The measured rate, not the step: a degraded preview keeps its small fixed
		// delta and only ticks less often, and a host that cannot keep up runs
		// several times below the rate it asked for. This poll is the one that
		// feeds the panel, so it has to carry tick_hz as well as /sessions/current
		// does -- and target_tick_hz beside it, so the chip can print both when the
		// two disagree (see FSessionStatus::TargetTickHz).
		double TickHz = 0.0;
		if (Root->TryGetNumberField(TEXT("tick_hz"), TickHz))
		{
			Status.TickHz = static_cast<float>(TickHz);
		}
		double TargetTickHz = 0.0;
		if (Root->TryGetNumberField(TEXT("target_tick_hz"), TargetTickHz))
		{
			Status.TargetTickHz = static_cast<float>(TargetTickHz);
		}
		// Measured, or the target standing in for a measurement whose window has
		// not closed yet? This poll is what paints the sync chip, so it has to
		// carry that distinction too (see ETestPlatformTickRate).
		bool bTickHzMeasured = false;
		if (Root->TryGetBoolField(TEXT("tick_hz_measured"), bTickHzMeasured))
		{
			Status.TickRate = bTickHzMeasured ? ETestPlatformTickRate::Measured
			                                  : ETestPlatformTickRate::Measuring;
		}
		Root->TryGetStringField(TEXT("sync_lost_detail"), Status.SyncLostDetail);
		const TSharedPtr<FJsonObject>* Ego = nullptr;
		if (Root->TryGetObjectField(TEXT("ego"), Ego) && Ego && Ego->IsValid())
		{
			double Speed = 0.0;
			if ((*Ego)->TryGetNumberField(TEXT("speed_kmh"), Speed))
			{
				Status.SpeedKmh = static_cast<float>(Speed);
			}
		}
		UI->SetSessionStatus(Status);
	}

	// Same answer, different consumer: the route hint needs the plan's point
	// count, the width settings and where the ego is. Kept outside the UI check
	// so the hint keeps tracking the run even if the panel is not on screen.
	ApplySessionRouteState(Root);
}

// ---------------------------------------------------------------------- //
// route hint
// ---------------------------------------------------------------------- //
namespace
{
	/**
	 * Focal length of the runtime camera in pixels: how many pixels a centimetre
	 * one centimetre away spans. EnsureCamera gives it a 90 degree field of view
	 * and no aspect constraint, so the focal length is half the viewport width.
	 * It is only used to keep the hint's *screen* width stable across the two
	 * views, so an approximate fallback is good enough when no viewport exists.
	 */
	float RouteHintFocalPx()
	{
		if (GEngine != nullptr && GEngine->GameViewport != nullptr &&
			GEngine->GameViewport->Viewport != nullptr)
		{
			const FIntPoint ViewportSize = GEngine->GameViewport->Viewport->GetSizeXY();
			if (ViewportSize.X > 0)
			{
				return static_cast<float>(ViewportSize.X) * 0.5f;
			}
		}
		return 960.0f; // a 1920 px wide viewport
	}

	/** Depth the width rule falls back to, by view mode, when the ego is unknown. */
	constexpr float kOverviewStandInDepthCm = 67600.f; // 676 m, the map overview
	constexpr float kFollowStandInDepthCm = 2160.f;    // 21.6 m, the chase camera

	/** A hint narrower than this disappears at overview depth. */
	constexpr float kHintMinWidthCm = 40.f;
	/** And this is already a slab, not a line. */
	constexpr float kHintMaxWidthCm = 3000.f;
	/**
	 * Never let the band fall below this many pixels, whatever the zoom.
	 *
	 * It must stay below the overview width the panel configures (4 px): at
	 * 676 m one pixel is already 0.7 m, so a floor above the configured value
	 * silently overrides it -- 5 px became a 5.3 m slab and the configurable
	 * width never had any effect at all.
	 */
	constexpr float kHintMinScreenPx = 2.f;
	/**
	 * Depth from which the racing band is treated as "the map overview" and gets
	 * the screen-space floor, in centimetres.
	 *
	 * The floor used to hang off the camera *mode* (bFollow), which left the
	 * config screen -- no ego, rig parked at the 676 m overview pose -- with
	 * floor = 0: exactly the state the requirement ("配置界面选择路线后地图就
	 * 显示主车将要行驶的路线") is about. Depth decides instead, so every view
	 * that is 150 m or more above the world gets the floor while the chase view
	 * (21.6 m stand-in, ~18 m measured) stays strictly racing_width_m.
	 */
	constexpr float kOverviewFloorMinDepthCm = 15000.f;
	/** Floor range the backend and the module agree on, in pixels. */
	constexpr float kOverviewFloorMinPx = 0.f;
	constexpr float kOverviewFloorMaxPx = 40.f;
}

void FTestPlatformModule::EnsureRouteHint(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	if (RouteHintActor.IsValid() && RouteHintActor->GetWorld() == World)
	{
		return;
	}
	// A new world: the old actor died with the last one, and whatever geometry it
	// held is meaningless here.
	RouteHintActor = nullptr;
	RouteHintPointCount = 0;
	RouteHintSessionId.Reset();

	FActorSpawnParameters Params;
	Params.Name = TEXT("TestPlatformRouteHint");
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARouteHintActor* Actor = World->SpawnActor<ARouteHintActor>(
		ARouteHintActor::StaticClass(), FTransform::Identity, Params);
	if (Actor == nullptr)
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("route hint: spawn failed in %s"),
			*World->GetMapName());
		return;
	}
	RouteHintActor = Actor;
	Actor->SetHintVisible(bRouteHintVisible);
	UE_LOG(LogTestPlatform, Log, TEXT("route hint: spawned in %s"), *World->GetMapName());
}

void FTestPlatformModule::EnsureRacingLine(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	if (RacingLineActor.IsValid() && RacingLineActor->GetWorld() == World)
	{
		return;
	}
	// A new world: the actor died with the last one and its geometry is
	// meaningless here. The route points are re-pushed by the plan fetch.
	RacingLineActor = nullptr;
	CachedLiveEgoPawn.Reset();

	FActorSpawnParameters Params;
	Params.Name = TEXT("TestPlatformRacingLine");
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARacingLineActor* Actor = World->SpawnActor<ARacingLineActor>(
		ARacingLineActor::StaticClass(), FTransform::Identity, Params);
	if (Actor == nullptr)
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("racing line: spawn failed in %s"),
			*World->GetMapName());
		return;
	}
	RacingLineActor = Actor;
	// Visibility is recomputed from the polled switch on every TickRouteHint
	// frame, so this is only the state the first frame starts with. It still
	// has to be *correct* rather than always hidden: a spawn that nobody ticks
	// (a missing route hint actor short-circuits TickRouteHint) must not leave
	// the racing line hidden for the rest of the session.
	Actor->SetHintVisible(bRouteHintVisible && PolledRouteRenderer == TEXT("racing"));
	if (RacingLineRouteCm.Num() >= 2)
	{
		Actor->SetRoute(RacingLineRouteCm);
	}
	// A world replacement is not a new run: carry the session id so the first
	// `running` tick of the new world does not count as one and reset progress
	// that the plan fetch has already set correctly.
	RouteProgressSessionId = LastPolledSessionId;
	bRouteWasRunning = false;
	UE_LOG(LogTestPlatform, Log, TEXT("racing line: spawned in %s (%d route points)"),
		*World->GetMapName(), RacingLineRouteCm.Num());
}

void FTestPlatformModule::TickRouteHint(UWorld* World, float DeltaSeconds)
{
	ARouteHintActor* Actor = RouteHintActor.Get();
	if (Actor == nullptr || World == nullptr)
	{
		return;
	}
	// Never render a stale/ghost route floating in an empty shell entry map sky.
	if (!LastRuntimeMapId.IsEmpty() && IsEmptyEntryMap(LastRuntimeMapId))
	{
		Actor->SetHintVisible(false);
		if (ARacingLineActor* Racing = RacingLineActor.Get())
		{
			Racing->SetActorHiddenInGame(true);
		}
		return;
	}

	// The backend's show_route is the identity of this switch: the panel button
	// posts to it, tools can post to it, and it is what the run config remembers.
	// A poll therefore wins -- except for the few seconds after our own POST,
	// when the answer still carries the value we just replaced.
	{
		const double NowForSwitch = FPlatformTime::Seconds();
		// `error` is a transport/backend verdict, not the operator's show switch:
		// it must not pin a line that is already drawn to hidden. The last value
		// the operator chose therefore wins while the session is in error, and
		// the next clean poll follows the backend again.
		if (bPolledRouteVisibleKnown && PolledSessionState != TEXT("error") &&
			NowForSwitch - LastRouteToggleTime > 3.0 &&
			bRouteHintVisible != bPolledRouteVisible)
		{
			bRouteHintVisible = bPolledRouteVisible;
			Actor->SetHintVisible(bRouteHintVisible);
			UE_LOG(LogTestPlatform, Log, TEXT("route hint: followed backend visibility (%s)"),
				bRouteHintVisible ? TEXT("on") : TEXT("off"));
		}
	}

	// Refetch when the backend's plan changed -- another route preset picked in
	// the config screen, or the first plan of a fresh session. The two second
	// floor keeps a count that never agrees with the fetched geometry from
	// turning into a request per tick.
	//
	// Round 17: a stopped session keeps the polyline it just ran
	// (`route.from_last_run`), because the configuration screen has to show the
	// route after a run ends. `points` can still read 0 for a poll or two while
	// the session settles, and that is *not* "there is no route" -- so the
	// clear below is skipped for that case, and the band is rebuilt from
	// /plan.json whenever the backend still reports points.
	const double Now = FPlatformTime::Seconds();
	const bool bKeepLastRunRoute =
		PolledSessionState == TEXT("stopped") && bPolledRouteFromLastRun;
	if (PolledRoutePoints > 0 && !bRoutePlanInFlight && Now - LastRoutePlanAttempt > 2.0 &&
		(RouteHintSessionId != LastPolledSessionId || RouteHintPointCount != PolledRoutePoints))
	{
		RequestRoutePlan();
	}
	else if (!bKeepLastRunRoute && PolledRoutePoints <= 0 && RouteHintPointCount > 0)
	{
		Actor->ClearRoute();
		RouteHintPointCount = 0;
		RouteHintSessionId.Reset();
		RacingLineRouteCm.Reset();
		if (ARacingLineActor* Racing = RacingLineActor.Get())
		{
			Racing->ClearRoute();
		}
	}
	else if (bKeepLastRunRoute && !bRoutePlanInFlight && RouteHintPointCount <= 0 &&
		Now - LastRoutePlanAttempt > 2.0)
	{
		// The band has no geometry in this world yet (the actor was respawned,
		// or the clear above ran once before the backend started keeping the
		// line): rebuild it from the plan the backend still answers for the
		// finished session, instead of leaving the config screen empty. The
		// two-second floor and the in-flight flag make this idempotent -- once
		// RouteHintPointCount matches, neither branch fires again.
		RequestRoutePlan();
	}

	// Width: reproduce the backend's "N pixels at the camera" rule in world units,
	// so the ribbon keeps the same apparent thickness in the overview and in the
	// chase view even though the depths differ by a factor of thirty.
	const FPreviewCameraRig::EMode Mode = CameraRig.GetMode();
	const bool bFollow =
		Mode == FPreviewCameraRig::EMode::Follow || Mode == FPreviewCameraRig::EMode::ToFollow;
	float DepthCm = bFollow ? kFollowStandInDepthCm : kOverviewStandInDepthCm;
	if (bEvalCameraActive && bHasEvalCamPose && RacingLineRouteCm.Num() >= 2)
	{
		const float Measured = FVector::Dist(EvalCamLocCm, EvalRouteCenterCm);
		if (Measured > 100.f)
		{
			DepthCm = Measured;
		}
	}
	else if (bPolledEgoValid && CameraActor.IsValid())
	{
		// The overview has mouse pan/zoom, so its real depth is not the stand-in
		// any more: measure it, which is also what makes zooming in thicken the
		// hint the way a physical ribbon would not.
		const float Measured =
			FVector::Dist(CameraActor->GetActorLocation(), PolledEgoCm);
		if (Measured > 100.f)
		{
			DepthCm = Measured;
		}
	}

	// The band has to stay a line on screen, not a world width: from 676 m a
	// three-metre ribbon is four pixels and reads as nothing, which is exactly why
	// the old debug line looked right at overview and wrong at the wheel.
	const float PixelsPerCm = RouteHintFocalPx() / FMath::Max(DepthCm, 100.f);

	float WidthCm = 0.f;
	if (PolledRouteWidthMode == TEXT("lane_ratio"))
	{
		// Lane-relative mode is already a world measurement: ratio * lane width.
		// The pixel floor below exists to stop the *pixel* modes from vanishing at
		// overview distance; applying it here as well silently overrode the ratio
		// (0.35 * 350 cm = 122 cm lost to the 676 m floor of 2 px = 211 cm), so the
		// mode never actually took effect.
		WidthCm = PolledRouteWidthLaneRatio * PolledRouteLaneWidthCm;
	}
	else
	{
		const float Pixels = bFollow ? PolledRouteWidthFollowPx : PolledRouteWidthOverviewPx;
		WidthCm = Pixels / PixelsPerCm;
		WidthCm = FMath::Max(WidthCm, kHintMinScreenPx / PixelsPerCm);
	}
	Actor->SetTargetWidthCm(FMath::Clamp(WidthCm, kHintMinWidthCm, kHintMaxWidthCm));

	// Depth precision falls off with distance, so a fixed 20 cm lift z-fights the
	// road far away and floats visibly up close. Scale it with the view distance,
	// and keep a floor so the band never sinks into the tarmac.
	const float LiftCm = FMath::Clamp(10.f + DepthCm * 0.0008f, 10.f, 60.f);
	Actor->SetLiftCm(LiftCm);

	// Pac-man: the eaten part is only hidden while the ego is really driving
	// (or paused mid-run — pausing must NOT wipe ProgressCm back to 0). A
	// preview leaves the whole line on screen -- the ego exists there too, parked
	// at the route start, and cutting at that point would look like a bug.
	const bool bRunning =
		PolledSessionState == TEXT("running")
		|| PolledSessionState == TEXT("paused")
		|| PolledSessionState == TEXT("stopping");

	// A *new run* starts with an un-eaten line. Progress is monotonic inside a
	// run (a hairpin projection must not un-eat the band), so the actor cannot
	// detect "this ego is a fresh run" from the ego alone; the session's rise
	// into `running` is the edge that says so. Without this, the second run in
	// the same world starts with the first run's progress: every metre at or
	// behind it is masked, and the band that is still `visible 1` with a full
	// mesh and material draws nothing on the road.
	{
		const bool bNewRun = bRunning &&
			(!bRouteWasRunning ||
				(!LastPolledSessionId.IsEmpty() && LastPolledSessionId != RouteProgressSessionId));
		// The other end of the same rule: when a run ends (stopped/finished, or
		// an error) the config screen must show the whole line again, not the
		// part the last run had not eaten yet. Both edges go through the same
		// idempotent reset, so a poll sequence that repeats a state cannot
		// un-eat anything mid-run.
		const bool bRunEnded = !bRunning && bRouteWasRunning;
		if (bNewRun || bRunEnded)
		{
			CachedLiveEgoPawn.Reset();
			if (bNewRun)
			{
				RouteProgressSessionId = LastPolledSessionId;
			}
			if (ARacingLineActor* Racing = RacingLineActor.Get())
			{
				Racing->ResetProgress();
			}
		}
		bRouteWasRunning = bRunning;
	}

	// Prefer the live 60 FPS UE vehicle APawn position matched to PolledEgoCm so
	// the pac-man cut hugs the car cleanly instead of lagging behind HTTP polls.
	FVector LiveEgoCm = PolledEgoCm;
	if (bPolledEgoValid && bRunning)
	{
		if (APawn* EgoPawn = ResolveLiveEgoPawn(World))
		{
			LiveEgoCm = EgoPawn->GetActorLocation();
		}
	}

	Actor->SetEgoPose(LiveEgoCm, bPolledEgoValid && bRunning);

	// Three renderers, one switch each: the backend draws the debug overlay
	// itself when it is told "debug", this actor draws the hint mesh when it is
	// told "mesh", and ARacingLineActor (the T-008 material) draws when it is
	// told "racing". Visibility is therefore "the operator wants it" *and*
	// "this renderer is the one in charge" -- exactly one of the three paints.
	const bool bRendererIsRacing = PolledRouteRenderer == TEXT("racing");
	const bool bRendererIsMesh = PolledRouteRenderer != TEXT("debug") && !bRendererIsRacing;
	if (bRendererIsMesh != bRouteRendererIsMesh)
	{
		bRouteRendererIsMesh = bRendererIsMesh;
		// The name is the renderer actually polled, not a mesh/debug pair: this
		// line used to print "debug (world.debug.draw_line)" for *any* non-mesh
		// renderer, so a switch to the racing line read as a switch to debug in
		// the log -- and evidence was taken from that line.
		UE_LOG(LogTestPlatform, Log,
			TEXT("route hint: renderer is %s, the mesh %s"),
			bRendererIsRacing ? TEXT("racing")
				: (bRendererIsMesh ? TEXT("mesh") : TEXT("debug (world.debug.draw_line)")),
			bRendererIsMesh ? TEXT("paints") : TEXT("stays hidden"));
	}
	if (bRendererIsRacing != bRouteRendererIsRacing)
	{
		bRouteRendererIsRacing = bRendererIsRacing;
		UE_LOG(LogTestPlatform, Log,
			TEXT("route hint: renderer is %s, the racing line %s"),
			bRendererIsRacing ? TEXT("racing") : TEXT("not racing"),
			bRendererIsRacing ? TEXT("paints") : TEXT("stays hidden"));
	}
	Actor->SetHintVisible((bRouteHintVisible || bEvalCameraActive) && bRouteRendererIsMesh);
	if (bPolledRouteColorKnown)
	{
		Actor->SetHintColor(PolledRouteColor);
	}
	if (!PolledRouteMaterial.IsEmpty())
	{
		Actor->SetMaterialPath(PolledRouteMaterial);
	}

	// The racing line takes the same polled route/ego/visibility, but its width
	// is a *world* width (a physical band on the road), not the hint's screen
	// width: `racing_width_m` in metres is the authority, and lane_ratio * lane
	// width is used only when the operator asked for a lane-relative band via
	// racing_width_mode == "lane_ratio". It never reads the shared width_mode:
	// that field describes the hint band and defaults to lane_ratio, which is
	// exactly how a 3.5 m racing line used to ship as 0.98 m. This is the only
	// clamp it gets -- no module/actor floor below it.
	if (ARacingLineActor* Racing = RacingLineActor.Get())
	{
		const bool bRacingLaneRatio = PolledRacingWidthMode == TEXT("lane_ratio");
		float RacingWidthCm = bRacingLaneRatio
			? PolledRouteWidthLaneRatio * PolledRouteLaneWidthCm
			: PolledRacingWidthCm;
		// Overview only: keep the band readable as a band at the 676 m config
		// view. It goes to the actor as a *separate* floor, not into the width:
		// `width N cm` in the geometry log and everything the operator sets stay
		// the world width, and the log prints the floor beside it.
		//
		// "Overview" is a *depth*, not a rig mode: the config screen has no ego
		// (so no measured distance) yet its stand-in depth is already the 676 m
		// map overview, and that is where the requirement lives. Anything below
		// 150 m -- the chase view at 21.6 m -- keeps exactly racing_width_m.
		const bool bOverviewDepth = DepthCm > kOverviewFloorMinDepthCm;
		const float FloorPx = FMath::Clamp(
			bPolledRacingOverviewFloorKnown ? PolledRacingOverviewFloorPx
				: RacingOverviewMinPx,
			kOverviewFloorMinPx, kOverviewFloorMaxPx);
		const float OverviewFloorCm = bOverviewDepth
			? FloorPx / FMath::Max(PixelsPerCm, 1.e-4f)
			: 0.f;
		// Floor first, then width: the actor rebuilds on the next tick when the
		// effective width changed, and a rebuild triggered by the width must
		// already see the floor (otherwise the geometry log prints the pair
		// "width 350 cm | overview floor 0 cm" and reads like "the floor is off").
		Racing->SetOverviewFloorCm(OverviewFloorCm);
		Racing->SetWidthCm(FMath::Clamp(RacingWidthCm, 50.f, 2000.f));
		// Arrow LOD: at the 676 m overview a fixed spacing turns the chevrons
		// into noise, so keep them at least 14 screen pixels apart (~4 m at that
		// depth) and never below the material's 4 m floor.
		Racing->SetChevronSpacingCm(FMath::Max(400.f, 14.f / FMath::Max(PixelsPerCm, 1.e-4f)));
		Racing->SetEgoPose(LiveEgoCm, bPolledEgoValid && bRunning);
		Racing->SetHintVisible((bRouteHintVisible || bEvalCameraActive) && bRendererIsRacing);
		if (!PolledRouteMaterial.IsEmpty())
		{
			Racing->SetMaterialPath(PolledRouteMaterial);
		}
	}

	if (UI.IsValid())
	{
		UI->SetRouteHintVisible(bRouteHintVisible);
		// The chip shows which of the three is painting, so it takes the string,
		// not the mesh/debug bool (racing is "not mesh" and would label wrong).
		UI->SetRouteRenderer(PolledRouteRenderer);
		// Mirror the racing width so the panel's field/chip pair shows what the
		// band is actually drawn at (the module is the only one that polls).
		UI->SetRacingLineWidth(PolledRacingWidthCm * 0.01f, PolledRacingWidthMode);
	}

	// Diagnostics: one line every five seconds. A capture is only evidence if it
	// can be paired with what the camera, the viewport and the actor actually
	// held at that instant, so log them together rather than guessing from pixels.
	const double DiagNow = FPlatformTime::Seconds();
	if (DiagNow - LastRouteHintDiagTime > 5.0)
	{
		LastRouteHintDiagTime = DiagNow;
		FVector Origin = FVector::ZeroVector;
		FVector Extent = FVector::ZeroVector;
		Actor->GetActorBounds(false, Origin, Extent);
		const FVector CamLoc = CameraRig.HasCurrentPose() ? CameraRig.GetCurrentLocation() : FVector::ZeroVector;
		FIntPoint ViewSize = FIntPoint::ZeroValue;
		if (GEngine != nullptr && GEngine->GameViewport != nullptr && GEngine->GameViewport->Viewport != nullptr)
		{
			ViewSize = GEngine->GameViewport->Viewport->GetSizeXY();
		}
		// The racing actor has its own visibility, separate from the hint mesh
		// above (which is expected to read `hidden (mesh 0)` whenever the racing
		// renderer paints). Print its three independent facts together -- the
		// requested switch, the actor-level hidden flag, and how much of the
		// route the material's pac-man mask has eaten -- because the round-16
		// failure had `visible 1` plus a full mesh while the actor was hidden /
		// the mask was saturated, and no single one of them showed the bug.
		const ARacingLineActor* RacingLine = RacingLineActor.Get();
		UE_LOG(LogTestPlatform, Log,
			TEXT("route hint: state %s | cam %s mode %s viewport %dx%d | hint %s (mesh %d) target width %.0f cm ")
			TEXT("| actor bounds centre %s extent %s | points %d ")
			TEXT("| backend route points %d visible %d from last run %d ")
			TEXT("| racing %s (actor hidden %d progress %.0f/%.0f m)"),
			*PolledSessionState, *CamLoc.ToCompactString(), *CameraRig.DescribeMode(),
			ViewSize.X, ViewSize.Y, Actor->IsHintVisible() ? TEXT("visible") : TEXT("hidden"),
			bRouteRendererIsMesh ? 1 : 0,
			Actor->GetTargetWidthCm(), *Origin.ToCompactString(), *Extent.ToCompactString(),
			Actor->GetRoutePointCount(),
			PolledRoutePoints, bPolledRouteVisible ? 1 : 0, bPolledRouteFromLastRun ? 1 : 0,
			RacingLine != nullptr && RacingLine->IsHintVisible() ? TEXT("visible") : TEXT("hidden"),
			RacingLine != nullptr && RacingLine->IsHidden() ? 1 : 0,
			RacingLine != nullptr ? RacingLine->GetProgressCm() * 0.01f : 0.f,
			RacingLine != nullptr ? RacingLine->GetTotalLengthCm() * 0.01f : 0.f);

		// What the renderer is actually looking through: the rig pose above is only
		// what the module *asked* for, and those two have disagreed on screen.
		if (APlayerController* DiagnosticPC = PlayerControllerPtr.Get())
		{
			const APlayerCameraManager* Pcam = DiagnosticPC->PlayerCameraManager;
			const AActor* ViewTarget = DiagnosticPC->GetViewTarget();
			const APawn* Pawn = DiagnosticPC->GetPawn();
			UE_LOG(LogTestPlatform, Log,
				TEXT("route hint: render camera %s fov %.1f | view target %s | pawn %s %s"),
				Pcam != nullptr ? *Pcam->GetCameraLocation().ToCompactString() : TEXT("none"),
				Pcam != nullptr ? Pcam->GetFOVAngle() : 0.f,
				ViewTarget != nullptr ? *ViewTarget->GetName() : TEXT("none"),
				Pawn != nullptr ? *Pawn->GetName() : TEXT("none"),
				Pawn != nullptr ? *Pawn->GetActorLocation().ToCompactString() : TEXT(""));
		}
	}
}

void FTestPlatformModule::RequestRoutePlan()
{
	const FString SessionId = LastPolledSessionId;
	if (SessionId.IsEmpty() || bRoutePlanInFlight)
	{
		return;
	}
	bRoutePlanInFlight = true;
	LastRoutePlanAttempt = FPlatformTime::Seconds();
	if (!RouteHintApi.IsValid())
	{
		// A private instance: the panel's API object carries its own pending-request
		// counters, and a plan fetch must not disturb them.
		RouteHintApi = MakeShared<FTestPlatformApi>();
	}
	RouteHintApi->FetchPlan(SessionId,
		[this, Alive = ModuleAlive, SessionId](bool bOk, const TArray<FVector>& PointsCm, const FString& Error)
		{
			if (!Alive.IsValid() || !(*Alive))
			{
				return;
			}
			OnRoutePlanResponse(SessionId, bOk, PointsCm, Error);
		});
}

void FTestPlatformModule::OnRoutePlanResponse(const FString& SessionId, bool bOk,
	const TArray<FVector>& PointsCm, const FString& Error)
{
	bRoutePlanInFlight = false;
	if (!bOk)
	{
		UE_LOG(LogTestPlatform, Warning, TEXT("route hint: plan %s failed: %s"),
			*SessionId, *Error);
		return;
	}
	RouteHintSessionId = SessionId;
	RouteHintPointCount = PointsCm.Num();
	RouteHintLengthCm = 0.f;
	for (int32 Index = 1; Index < PointsCm.Num(); ++Index)
	{
		RouteHintLengthCm += FVector::Dist(PointsCm[Index - 1], PointsCm[Index]);
	}
	if (ARouteHintActor* Actor = RouteHintActor.Get())
	{
		Actor->SetRoute(PointsCm);
		Actor->SetHintVisible(bRouteHintVisible);
	}
	// The racing line follows the same plan: one fetch, two renderers, so the
	// two can never disagree about where the route is.
	RacingLineRouteCm = PointsCm;
	if (ARacingLineActor* Racing = RacingLineActor.Get())
	{
		Racing->SetRoute(PointsCm);
	}
	UE_LOG(LogTestPlatform, Log, TEXT("route hint: plan %s -> %d points, %.0f m"),
		*SessionId, PointsCm.Num(), RouteHintLengthCm / 100.f);
}

void FTestPlatformModule::ApplySessionRouteState(const TSharedPtr<FJsonObject>& Root)
{
	if (!Root.IsValid())
	{
		return;
	}
	Root->TryGetStringField(TEXT("state"), PolledSessionState);

	const TSharedPtr<FJsonObject>* Route = nullptr;
	if (Root->TryGetObjectField(TEXT("route"), Route) && Route && Route->IsValid())
	{
		int32 Points = 0;
		if ((*Route)->TryGetNumberField(TEXT("points"), Points))
		{
			PolledRoutePoints = Points;
		}
		bool bVisible = false;
		if ((*Route)->TryGetBoolField(TEXT("visible"), bVisible))
		{
			bPolledRouteVisible = bVisible;
			bPolledRouteVisibleKnown = true;
		}
		// "These points are the run that just ended, not the active plan." The
		// backend keeps the finished polyline on purpose so the configuration
		// screen still shows the route; TickRouteHint reads this to tell that
		// apart from "there is no route at all".
		bool bFromLastRun = false;
		if ((*Route)->TryGetBoolField(TEXT("from_last_run"), bFromLastRun))
		{
			bPolledRouteFromLastRun = bFromLastRun;
		}
		double Value = 0.0;
		if ((*Route)->TryGetNumberField(TEXT("width_px_overview"), Value))
		{
			PolledRouteWidthOverviewPx = static_cast<float>(Value);
		}
		if ((*Route)->TryGetNumberField(TEXT("width_px_follow"), Value))
		{
			PolledRouteWidthFollowPx = static_cast<float>(Value);
		}
		if ((*Route)->TryGetNumberField(TEXT("width_lane_ratio"), Value))
		{
			PolledRouteWidthLaneRatio = static_cast<float>(Value);
		}
		if ((*Route)->TryGetNumberField(TEXT("lane_width_m"), Value) && Value > 0.0)
		{
			PolledRouteLaneWidthCm = static_cast<float>(Value) * 100.f;
		}
		// World width of the racing-line renderer, in metres. Separate from the
		// hint's px/ratio fields because it means a different thing: a physical
		// band, not a screen width. The clamp lives in TickRouteHint, once.
		if ((*Route)->TryGetNumberField(TEXT("racing_width_m"), Value) && Value > 0.0)
		{
			PolledRacingWidthCm = static_cast<float>(Value) * 100.f;
		}
		// Screen-space floor the band is lifted to in the map overview, in
		// pixels. Polled so the operator can lower it (0 = paint the true world
		// width everywhere) without a rebuild; the module clamps it to [0, 40]
		// like the backend does, so a stale or wild value cannot make a slab.
		if ((*Route)->TryGetNumberField(TEXT("racing_overview_floor_px"), Value))
		{
			PolledRacingOverviewFloorPx =
				FMath::Clamp(static_cast<float>(Value), 0.f, 40.f);
			bPolledRacingOverviewFloorKnown = true;
		}
		(*Route)->TryGetStringField(TEXT("width_mode"), PolledRouteWidthMode);
		// Which field decides the racing band's width. Separate from width_mode
		// on purpose: the hint band's mode defaults to lane_ratio while the
		// racing line's default is the world size the user asked for.
		(*Route)->TryGetStringField(TEXT("racing_width_mode"), PolledRacingWidthMode);
		// Which renderer the backend says is painting. "debug" means the old
		// world.debug.draw_line overlay is drawing the route and this actor must
		// stay hidden, so the two never paint the same line twice.
		(*Route)->TryGetStringField(TEXT("renderer"), PolledRouteRenderer);
		// Material asset of the band ("" = the actor's default). Swappable while
		// a run is live, which is how the band's look is compared without a
		// rebuild; an empty value leaves the current material alone.
		(*Route)->TryGetStringField(TEXT("material"), PolledRouteMaterial);
		// Colour travels beside the width and is shared by both renderers; the
		// mesh takes it as its band tint. Parsed here so a bad value falls back
		// to the actor's own default instead of blanking the hint out.
		FString ColourHex;
		if ((*Route)->TryGetStringField(TEXT("color"), ColourHex) && ColourHex.Len() >= 6)
		{
			ColourHex.RemoveFromStart(TEXT("#"));
			if (ColourHex.Len() == 6
				&& ColourHex.IsNumeric())
			{
				const int32 R = FParse::HexNumber(*ColourHex.Mid(0, 2));
				const int32 G = FParse::HexNumber(*ColourHex.Mid(2, 2));
				const int32 B = FParse::HexNumber(*ColourHex.Mid(4, 2));
				PolledRouteColor = FLinearColor::FromSRGBColor(
					FColor(static_cast<uint8>(R), static_cast<uint8>(G), static_cast<uint8>(B)));
				bPolledRouteColorKnown = true;
			}
		}
	}
	else
	{
		PolledRoutePoints = 0;
	}

	// The ego pose is what the pac-man cut is made of, so it has to survive a
	// poll that carries no ego (session still starting): the previous pose stays
	// valid until the next answer replaces it.
	const TSharedPtr<FJsonObject>* Ego = nullptr;
	if (Root->TryGetObjectField(TEXT("ego"), Ego) && Ego && Ego->IsValid())
	{
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		const bool bHasX = (*Ego)->TryGetNumberField(TEXT("x"), X);
		const bool bHasY = (*Ego)->TryGetNumberField(TEXT("y"), Y);
		if (bHasX && bHasY)
		{
			(*Ego)->TryGetNumberField(TEXT("z"), Z);
			double Yaw = 0.0;
			(*Ego)->TryGetNumberField(TEXT("yaw"), Yaw);
			// CARLA metres -> world centimetres.
			PolledEgoCm = FVector(X * 100.0, Y * 100.0, Z * 100.0);
			bPolledEgoValid = true;
			CameraRig.SetVehicleInspectTarget(PolledEgoCm, static_cast<float>(Yaw));
			const TSharedPtr<FJsonObject>* BBox = nullptr;
			if ((*Ego)->TryGetObjectField(TEXT("bbox"), BBox) && BBox && BBox->IsValid())
			{
				double Ex = 0.0, Ey = 0.0, Ez = 0.0, Cz = 0.0;
				if ((*BBox)->TryGetNumberField(TEXT("ex"), Ex)
					&& (*BBox)->TryGetNumberField(TEXT("ey"), Ey)
					&& (*BBox)->TryGetNumberField(TEXT("ez"), Ez))
				{
					(*BBox)->TryGetNumberField(TEXT("cz"), Cz);
					CameraRig.SetVehicleInspectBounds(
						FVector(Ex * 100.0, Ey * 100.0, Ez * 100.0),
						static_cast<float>(Cz * 100.0));
				}
			}
			return;
		}
	}
	if (PolledSessionState == TEXT("none"))
	{
		bPolledEgoValid = false;
	}
}

void FTestPlatformModule::SetRouteHintVisible(bool bVisible, bool bPostToBackend)
{
	if (bRouteHintVisible != bVisible)
	{
		UE_LOG(LogTestPlatform, Log, TEXT("route hint: %s"),
			bVisible ? TEXT("shown") : TEXT("hidden"));
	}
	bRouteHintVisible = bVisible;
	// The backend copy of this switch is posted below; ignore the poll's echo of
	// the old value until it has had time to land.
	LastRouteToggleTime = FPlatformTime::Seconds();
	if (ARouteHintActor* Actor = RouteHintActor.Get())
	{
		Actor->SetHintVisible(bVisible);
	}
	if (bPostToBackend && !LastPolledSessionId.IsEmpty())
	{
		if (!RouteHintApi.IsValid())
		{
			RouteHintApi = MakeShared<FTestPlatformApi>();
		}
		// Same endpoint the panel's old 显示/隐藏路线 chips used, so the backend's
		// run config remembers the choice for the next launch.
		RouteHintApi->SetRoute(LastPolledSessionId, bVisible, true, FString(),
			[](bool bOk, const FString& Error)
			{
				if (!bOk)
				{
					UE_LOG(LogTestPlatform, Warning,
						TEXT("route hint: backend did not take the switch: %s"), *Error);
				}
			});
	}
}

IMPLEMENT_MODULE(FTestPlatformModule, TestPlatform)

#undef LOCTEXT_NAMESPACE










