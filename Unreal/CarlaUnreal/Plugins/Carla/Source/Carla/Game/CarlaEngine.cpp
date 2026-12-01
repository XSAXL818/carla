// Copyright (c) 2026 Computer Vision Center (CVC) at the Universitat Autonoma
// de Barcelona (UAB).
//
// This work is licensed under the terms of the MIT license.
// For a copy, see <https://opensource.org/licenses/MIT>.

#include "Carla/Game/CarlaEngine.h"
#include "Carla.h"
#include "Carla/ContentPacks/ContentPackManager.h"
#include "Carla/Game/CarlaEpisode.h"
#include "Carla/Game/CarlaGameModeBase.h"
#include "Carla/Game/CarlaStaticDelegates.h"
#include "Carla/Game/CarlaStatics.h"
#include "Carla/Lights/CarlaLightSubsystem.h"
#include "Carla/Recorder/CarlaRecorder.h"
#include "Carla/Settings/CarlaSettings.h"
#include "Carla/Settings/EpisodeSettings.h"
#include "Carla/MapGen/LargeMapManager.h"
#include "Carla/OpenDrive/OpenDrive.h"
#include "Carla/OpenDrive/OpenDriveGenerator.h"
#include "Carla/Traffic/TrafficLightManager.h"
#include "Carla/Actor/ActorData.h"
#include "Carla/Sensor/Sensor.h"

#include <util/disable-ue4-macros.h>
#include <carla/Logging.h>
#include <carla/MsgPack.h>
#include <carla/multigpu/primaryCommands.h>
#include <carla/multigpu/commands.h>
#include <carla/multigpu/frameGate.h>
#include <carla/multigpu/secondary.h>
#include <carla/multigpu/secondaryCommands.h>
#include <carla/ros2/ROS2.h>
#include <carla/ros2/middleware/Middleware.h>
#include <carla/ros2/middleware/MiddlewareConfig.h>
#include <carla/ros2/middleware/ActiveMiddleware.h>
#include <carla/streaming/EndPoint.h>
#include <carla/streaming/Server.h>
#include <util/enable-ue4-macros.h>

#include <util/ue-header-guard-begin.h>
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "SceneInterface.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include <util/ue-header-guard-end.h>

#if PLATFORM_WINDOWS
// GetExtendedTcpTable: is a client still connected to the RPC port? (see
// QuerySyncClientPresence below). IPHlpApi is included the way Core does it,
// under the same platform-type guards; the explicit #pragma keeps the plugin's
// Build.cs untouched.
THIRD_PARTY_INCLUDES_START
#include "Windows/AllowWindowsPlatformTypes.h"
#include <IPHlpApi.h>
#include "Windows/HideWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_END
#pragma comment(lib, "iphlpapi.lib")
#endif // PLATFORM_WINDOWS

#include <cstdlib>
#include <cstring>
#include <optional>
#include <thread>

// =============================================================================
// -- Static local methods -----------------------------------------------------
// =============================================================================

// init static variables
uint64_t FCarlaEngine::FrameCounter = 0;

static uint32 FCarlaEngine_GetNumberOfThreadsForRPCServer()
{
  return std::max(std::thread::hardware_concurrency(), 4u) - 2u;
}

#if !UE_BUILD_SHIPPING
static TAutoConsoleVariable<int32> CVarCarlaMultiGpuVerifyFrames(
    TEXT("carla.MultiGpu.VerifyFrames"),
    1,
    TEXT("Multi-GPU primary: read every frame sent to the secondaries back and log an error when it ")
    TEXT("does not parse completely with this build (1 = on, 0 = off)."),
    ECVF_Default);
#endif // !UE_BUILD_SHIPPING

/// Synchronous mode: how long to wait for the next tick cue before returning to
/// asynchronous mode. Four independent thresholds, all in seconds, all disabled
/// by 0 — and all bounded, because the game thread cannot wait forever:
///
///  - carla.SyncCueGrace: the polite threshold. It only fires once the RPC port
///    has no client connection left (see QuerySyncClientPresence).
///  - carla.SyncCueSilenceGrace: the "connected but silent" threshold. A client
///    whose rpclib session is still ESTABLISHED but that has not cued for this
///    long is hung, not slow: a normal synchronous frame is the fixed delta
///    (20-30 Hz, i.e. tens of milliseconds), and the one legitimate multi-second
///    gap — a map load the backend is waiting for — is exempted while a world
///    travel is pending. Without this, a suspended backend sat out
///    carla.SyncCueCeiling (300 s): the panel could not paint for five minutes,
///    the same freeze the 60 s grace exists to stop, just with the process alive
///    instead of killed (2026-12-01 stop/outage review, finding 2).
///  - carla.SyncCueCeiling: the guarantee. It fires regardless of connections.
///    "Any connection exists" is not "the client that cues is alive": a second
///    client (a monitor, a notebook, another tool) holding the RPC port keeps
///    the grace from ever firing, so a killed cue-ing client would freeze the
///    editor forever. The ceiling bounds that wait unconditionally.
///
/// All at 0 is upstream CARLA's "wait forever".
///
/// carla.SyncCueAbsentGrace is the fourth, much smaller threshold: how long an
/// already-absent client is given before the wait is abandoned. The grace above
/// answers "how long may a silent-but-connected client keep me waiting"; this one
/// answers "how long may a *disconnected* one", and the two are not the same
/// question. Presence is decided by the OS in microseconds, so an absent client
/// used to cost the full 60 s grace before anybody looked — the panel saw a
/// 60.1 s freeze for an outage the socket table had already described.
static TAutoConsoleVariable<float> CVarCarlaSyncCueGrace(
    TEXT("carla.SyncCueGrace"),
    60.0f,
    TEXT("Synchronous mode: seconds without a tick cue before the simulator returns to asynchronous mode, ")
    TEXT("once no client is connected to the RPC port any more (0 = no grace-based recovery; default 60). ")
    TEXT("A still-connected client is not ejected by this threshold; carla.SyncCueSilenceGrace (connected ")
    TEXT("but silent) and carla.SyncCueCeiling (unconditional) bound that case."),
    ECVF_Default);

static TAutoConsoleVariable<float> CVarCarlaSyncCueCeiling(
    TEXT("carla.SyncCueCeiling"),
    300.0f,
    TEXT("Synchronous mode: seconds without a tick cue after which the simulator returns to asynchronous ")
    TEXT("mode regardless of any client still connected to the RPC port (0 = never; default 300). ")
    TEXT("This is the guarantee that a cue-ing client that died cannot freeze the game thread forever ")
    TEXT("just because another client holds a connection. Firing logs an Error and clears ")
    TEXT("synchronous_mode and fixed_delta_seconds under the clients."),
    ECVF_Default);

/// Pre-ceiling name of the grace threshold, kept so an existing
/// `carla.SyncCueTimeout` setting still means what it did: unset (-1) defers to
/// carla.SyncCueGrace; 0 disables the whole watchdog (every threshold), which is
/// upstream CARLA's wait forever; a value above 0 overrides the grace.
static TAutoConsoleVariable<float> CVarCarlaSyncCueTimeout(
    TEXT("carla.SyncCueTimeout"),
    -1.0f,
    TEXT("Legacy alias of carla.SyncCueGrace: -1 (default) defers to it; 0 disables the whole synchronous ")
    TEXT("watchdog, every threshold included, i.e. waits forever as upstream CARLA does; a value above 0 ")
    TEXT("overrides the grace threshold (the ceiling and the silence grace still bound the wait)."),
    ECVF_Default);

/// How long a wait survives *after* the OS says no client is connected to the RPC
/// port any more. This is what turns a killed client from a 60 s freeze into a
/// ~2 s one: the presence query runs from the first second of the wait instead of
/// only after carla.SyncCueGrace has already expired.
///
/// It stays a threshold rather than "abandon on the first absent reading" on
/// purpose: a connection is re-established by a client that reconnects, and a
/// query taken in the half-second a restarted client needs would otherwise eject
/// a client that is coming right back. 0 restores the old behaviour, where
/// absence is only consulted once the grace is spent.
static TAutoConsoleVariable<float> CVarCarlaSyncCueAbsentGrace(
    TEXT("carla.SyncCueAbsentGrace"),
    2.0f,
    TEXT("Synchronous mode: seconds to wait after no client is connected to the RPC port any more before ")
    TEXT("returning to asynchronous mode (0 = only consult absence once carla.SyncCueGrace is spent; ")
    TEXT("default 2). Presence is read from the OS socket table from the first second of the wait, so this ")
    TEXT("is the whole cost of a killed client. A client that is still connected is never affected -- ")
    TEXT("carla.SyncCueSilenceGrace, carla.SyncCueGrace and carla.SyncCueCeiling bound that case."),
    ECVF_Default);

/// How long a client that is still connected may stay silent before the wait is
/// abandoned. This is the hung-process counterpart of carla.SyncCueAbsentGrace:
/// the socket is ESTABLISHED (so the process is there and no reconnect is
/// coming), but nothing cues. A backend that is suspended — or stuck in a
/// Python call nobody will time out — looks exactly like this, and before this
/// threshold the only exit was carla.SyncCueCeiling at 300 s, which left the
/// editor's game thread, and with it the panel, frozen for five minutes.
///
/// Why a "slow frame" cannot be mistaken for this: a synchronous frame is the
/// fixed delta the client asked for (the panel's runs are 20-30 Hz, 33-50 ms),
/// and the backend degrades its rate instead of letting one tick run long. The
/// one legitimate gap of this scale is a map load the backend is waiting for;
/// the check is skipped while FCarlaEngine_IsWorldTravelPending() says the load
/// is still in flight, so a 30-90 s (or cold-cache longer) load is never cut.
/// A debugger held on a breakpoint longer than this *will* now lose synchronous
/// mode — that is the documented cost of an unattended server; raise the value
/// or set 0 (which falls back to carla.SyncCueCeiling) when debugging that way.
static TAutoConsoleVariable<float> CVarCarlaSyncCueSilenceGrace(
    TEXT("carla.SyncCueSilenceGrace"),
    120.0f,
    TEXT("Synchronous mode: seconds without a tick cue after which the simulator returns to asynchronous ")
    TEXT("mode even though a client is still connected to the RPC port (0 = never; default 120). This is ")
    TEXT("the hung-client case, not the slow one: a synchronous frame is tens of milliseconds and a map ")
    TEXT("load is exempted while a world travel is pending. Firing logs an Error naming this criterion and ")
    TEXT("clears synchronous_mode and fixed_delta_seconds under the clients."),
    ECVF_Default);

namespace
{

/// Whether a client is still connected to this server's RPC port.
///
/// carla::rpc::Server (LibCarla/source/carla/rpc/Server.h:40-78) wraps rpclib's
/// server and exposes neither its session list nor a client count, so "is
/// anybody connected" is read from the OS instead: a slow client keeps its TCP
/// connection ESTABLISHED for as long as it is alive, and the connection is
/// gone once it is not. That is the cheap signal that separates "slow" from
/// "gone"; an "RPC arrived recently" test cannot, because a paused client sends
/// nothing either.
enum class ESyncClientPresence : uint8
{
  Unknown, ///< this platform (or the OS call) cannot tell: the timeout decides
  Present, ///< a client is connected: waiting for its cue is legitimate
  Absent   ///< nothing is connected to the RPC port
};

ESyncClientPresence QuerySyncClientPresence(uint16 RPCPort)
{
#if PLATFORM_WINDOWS
  // ulAf = AF_INET (2). TCP_TABLE_OWNER_PID_CONNECTIONS lists every IPv4 TCP
  // endpoint with its state.
  DWORD Size = 0u;
  if (::GetExtendedTcpTable(nullptr, &Size, 0, 2u,
        TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != ERROR_INSUFFICIENT_BUFFER || Size == 0u)
  {
    return ESyncClientPresence::Unknown;
  }
  TArray<uint8> Rows;
  Rows.SetNumUninitialized(static_cast<int32>(Size));
  if (::GetExtendedTcpTable(Rows.GetData(), &Size, 0, 2u,
        TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != NO_ERROR)
  {
    return ESyncClientPresence::Unknown;
  }
  const auto *Table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(Rows.GetData());
  for (DWORD Index = 0u; Index < Table->dwNumEntries; ++Index)
  {
    const MIB_TCPROW_OWNER_PID &Row = Table->table[Index];
    // dwLocalPort carries the port number in network byte order.
    const uint16 LocalPort = static_cast<uint16>(
        ((Row.dwLocalPort & 0x00FFu) << 8u) | ((Row.dwLocalPort & 0xFF00u) >> 8u));
    if (LocalPort == RPCPort && Row.dwState == 5u /* MIB_TCP_STATE_ESTAB */)
    {
      return ESyncClientPresence::Present;
    }
  }
  return ESyncClientPresence::Absent;
#else
  (void) RPCPort;
  // No cheap, portable "is anybody connected" query is available here, so the
  // timeout alone decides (documented trade-off: a merely-slow client can then
  // hit it). Set carla.SyncCueTimeout=0 to wait forever.
  return ESyncClientPresence::Unknown;
#endif // PLATFORM_WINDOWS
}

} // namespace

static TOptional<double> FCarlaEngine_GetFixedDeltaSeconds()
{
  return FApp::IsBenchmarking() ? FApp::GetFixedDeltaTime() : TOptional<double>{};
}

static void FCarlaEngine_SetFixedDeltaSeconds(TOptional<double> FixedDeltaSeconds)
{
  FApp::SetBenchmarking(FixedDeltaSeconds.IsSet());
  FApp::SetFixedDeltaTime(FixedDeltaSeconds.Get(0.0));
}

/// Whether a travel to another map is scheduled for @a World: load_world()
/// only schedules it, and the engine performs it at the start of the next
/// engine frame, before ticking any world.
static bool FCarlaEngine_IsWorldTravelPending(const UWorld *World)
{
  const FWorldContext *Context = (GEngine && World) ? GEngine->GetWorldContextFromWorld(World) : nullptr;
  return (Context != nullptr) && !Context->TravelURL.IsEmpty();
}

static bool FCarlaEngine_SameSettings(const FEpisodeSettings &A, const FEpisodeSettings &B)
{
  return
      (A.bSynchronousMode == B.bSynchronousMode) &&
      (A.bNoRenderingMode == B.bNoRenderingMode) &&
      (A.bSubstepping == B.bSubstepping) &&
      (A.FixedDeltaSeconds == B.FixedDeltaSeconds) &&
      (A.MaxSubstepDeltaTime == B.MaxSubstepDeltaTime) &&
      (A.MaxSubsteps == B.MaxSubsteps) &&
      (A.MaxCullingDistance == B.MaxCullingDistance) &&
      (A.bDeterministicRagdolls == B.bDeterministicRagdolls) &&
      (A.TileStreamingDistance == B.TileStreamingDistance) &&
      (A.ActorActiveDistance == B.ActorActiveDistance) &&
      (A.SpectatorAsEgo == B.SpectatorAsEgo) &&
      (A.bAdjustSignsHeightToGround == B.bAdjustSignsHeightToGround);
}

/// Multi-GPU secondary: the world the primary generated from OpenDRIVE, where
/// this server's OpenDriveMap reads it and with the same parameters, before
/// the map opens; for any other map, no generated world of an earlier load.
static void FCarlaEngine_PrepareGeneratedWorld(UWorld *World, const carla::multigpu::LoadMapExtras &Extras)
{
  const FString XODRPath = UOpenDrive::GetSavedXODRPath(TEXT("OpenDriveMap"));
  IFileManager::Get().Delete(*XODRPath, false, true, true);
  if (!Extras.opendrive)
  {
    return;
  }
  TArray<uint8> OpenDrive;
  OpenDrive.Append(reinterpret_cast<const uint8 *>(Extras.opendrive->data()),
      static_cast<int32>(Extras.opendrive->size()));
  if (!FFileHelper::SaveArrayToFile(OpenDrive, *XODRPath))
  {
    UE_LOG(LogCarla, Error, TEXT("Multi-GPU: cannot write the primary's OpenDRIVE world to %s"), *XODRPath);
    return;
  }
  UCarlaGameInstance *GameInstance = UCarlaStatics::GetGameInstance(World);
  if ((GameInstance == nullptr) || !Extras.generation_parameters)
  {
    return;
  }
  try
  {
    GameInstance->SetOpendriveGenerationParameters(
        carla::MsgPack::UnPack<carla::rpc::OpendriveGenerationParameters>(
            reinterpret_cast<const unsigned char *>(Extras.generation_parameters->data()),
            Extras.generation_parameters->size()));
  }
  catch (const std::exception &e)
  {
    UE_LOG(LogCarla, Error, TEXT("Multi-GPU: the primary's OpenDRIVE generation parameters do not read: %s"),
        UTF8_TO_TCHAR(e.what()));
  }
}

// =============================================================================
// -- FCarlaEngine -------------------------------------------------------------
// =============================================================================

FCarlaEngine::~FCarlaEngine()
{
  // The command callback captures this engine and outlives it otherwise
  // (Secondary is kept alive by its own commander).
  if (Secondary)
  {
    Secondary->Stop();
    // OnBeginFrame took over the process-wide time step; give it back (the
    // editor keeps running after a PIE secondary ends).
    FApp::SetUseFixedTimeStep(false);
    // The generated worlds the primary sent are of no use to anyone else.
    IFileManager::Get().DeleteDirectory(
        *FPaths::GetPath(UOpenDrive::GetSavedXODRPath(TEXT("OpenDriveMap"))), false, true);
    UOpenDrive::SetSavedXODRDirectory(FString());
  }
  if (bIsRunning)
  {
    #if defined(WITH_ROS2)
    auto ROS2 = carla::ros2::ROS2::GetInstance();
    if (ROS2->IsEnabled())
      ROS2->Shutdown();
    #endif
    FWorldDelegates::OnWorldTickStart.Remove(OnPreTickHandle);
    FWorldDelegates::OnWorldPostActorTick.Remove(OnPostTickHandle);
    FCarlaStaticDelegates::OnEpisodeSettingsChange.Remove(OnEpisodeSettingsChangeHandle);
    FCoreDelegates::OnBeginFrame.Remove(OnBeginFrameHandle);
    if (GEngine)
    {
      GEngine->OnTravelFailure().Remove(OnTravelFailureHandle);
    }
    FWorldDelegates::OnPreWorldInitialization.Remove(OnPreWorldInitializationHandle);
  }
}

void FCarlaEngine::NotifyInitGame(const UCarlaSettings &Settings)
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  if (!bIsRunning)
  {
    // Content packs are discovered when the engine subsystem initializes;
    // this is the no-op safety net that guarantees they are mounted before
    // the RPC server answers its first get_available_maps.
    if (UCarlaContentPackManager *ContentPacks = UCarlaContentPackManager::Get())
    {
      ContentPacks->Discover();
    }
    // A previous run's generated OpenDRIVE files must not shadow the cooked
    // OpenDriveMap stub in this one. A Multi-GPU secondary keeps the worlds
    // the primary sends in a folder of its own and leaves the shared files
    // alone: the primary may run from the same installation.
    if (Settings.PrimaryIP.empty())
    {
      UCarlaEpisode::ClearGeneratedWorldFiles();
    }
    else
    {
      // Unique to this process even across PID namespaces (containers that
      // share an installation).
      UOpenDrive::SetSavedXODRDirectory(FPaths::ProjectSavedDir() / FString::Printf(
          TEXT("OpenDrive/MultiGpuSecondary-%s"), *FApp::GetInstanceId().ToString()));
    }

    const auto StreamingPort = Settings.StreamingPort;
    const auto SecondaryPort = Settings.SecondaryPort;
    const auto PrimaryIP     = Settings.PrimaryIP;
    const auto PrimaryPort   = Settings.PrimaryPort;

    // Kept for the synchronous wait: it asks the OS whether a client is still
    // connected to this port before it gives up on a tick cue.
    RPCPort = Settings.RPCPort;

    // rpclib's asio acceptor throws (std::system_error, "address already
    // in use") when the RPC port is taken -- typically another CARLA
    // instance still running. Unhandled it aborts the whole editor with
    // SIGABRT and a core dump; fail with a readable message instead.
    try
    {
      auto BroadcastStream = Server.Start(Settings.RPCPort, StreamingPort, SecondaryPort);
      Server.AsyncRun(FCarlaEngine_GetNumberOfThreadsForRPCServer());
      WorldObserver.SetStream(BroadcastStream);
    }
    catch (const std::exception &e)
    {
      UE_LOG(LogCarla, Error,
          TEXT("CARLA server failed to start on RPC port %d: %s. "
               "Another CARLA server is probably running on this port -- "
               "close it or launch with a different -carla-rpc-port. "
               "Shutting down."),
          Settings.RPCPort, UTF8_TO_TCHAR(e.what()));
      // Immediate exit: a deferred RequestExit lets the engine keep
      // initializing this half-built game instance and it segfaults in
      // teardown before ever reaching the main loop. The UE log mirror
      // may not flush before _exit, so also print straight to stderr.
      fprintf(stderr,
          "ERROR: CARLA server failed to start on RPC port %d: %s. "
          "Another CARLA server is probably running on this port -- "
          "close it or launch with a different -carla-rpc-port.\n",
          static_cast<int>(Settings.RPCPort), e.what());
      fflush(stderr);
      GLog->Flush();
      FPlatformMisc::RequestExit(true);
      return;
    }

    OnPreTickHandle = FWorldDelegates::OnWorldTickStart.AddRaw(
        this,
        &FCarlaEngine::OnPreTick);
    OnPostTickHandle = FWorldDelegates::OnWorldPostActorTick.AddRaw(
        this,
        &FCarlaEngine::OnPostTick);
    OnEpisodeSettingsChangeHandle = FCarlaStaticDelegates::OnEpisodeSettingsChange.AddRaw(
        this,
        &FCarlaEngine::OnEpisodeSettingsChanged);
    OnPreWorldInitializationHandle = FWorldDelegates::OnPreWorldInitialization.AddRaw(
        this,
        &FCarlaEngine::OnPreWorldInitialization);

    bIsRunning = true;

    // check to convert this as secondary server
    if (!PrimaryIP.empty())
    {
      // we are secondary server, connecting to primary server
      bIsPrimaryServer = false;
      Server.SetIsSecondaryServer(true);

      // Clients subscribe with the primary's stream ids only (see GET_TOKEN).
      Server.GetStreamingServer().SetSessionsUseStreamAliases(true);
      // Except for this server's own world snapshots, which direct clients of
      // this server read; the primary never routes its stream 1 here.
      {
        const auto BroadcastStreamId =
            carla::streaming::detail::token_type(WorldObserver.GetToken()).get_stream_id();
        Server.GetStreamingServer().SetStreamAlias(BroadcastStreamId, BroadcastStreamId);
      }

      // ROS commands address the sensor by the primary's stream id.
      auto FindAliasedStream = [this](const carla::Buffer &Data)
          -> std::optional<carla::streaming::detail::stream_id_type>
      {
        carla::streaming::detail::stream_id_type PrimaryStreamId = 0u;
        if (Data.size() < sizeof(PrimaryStreamId))
        {
          return std::nullopt;
        }
        std::memcpy(&PrimaryStreamId, Data.data(), sizeof(PrimaryStreamId));
        return Server.GetStreamingServer().FindStreamAlias(PrimaryStreamId);
      };

      // define the commands executor (when a command comes from the primary server)
      auto CommandExecutor = [=, this](carla::multigpu::MultiGPUCommand Id, carla::Buffer Data) {
        switch (Id) {
          case carla::multigpu::MultiGPUCommand::SEND_FRAME:
          {
            TRACE_CPUPROFILER_EVENT_SCOPE_STR("MultiGPUCommand::SEND_FRAME");
            // Parsed outside the lock, so a large frame does not hold up the
            // game thread. Only a complete frame is queued: a frame is never
            // played in part.
            FFrameData Frame;
            const carla::multigpu::FrameDataReadResult Result = Frame.Read(Data.data(), Data.size());
            const uint64_t FrameNumber = Frame.GetFrameNumber();
            bool bReportDrop = false;
            bool bReportFormat = false;
            {
              std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
              if (CurrentEpisode && !Result.IsComplete())
              {
                bReportDrop = (DroppedFrames++ == 0u);
                // This server missed the primary's state: get all of it again.
                bResyncRequested = true;
              }
              else if (CurrentEpisode)
              {
                bReportFormat = ((Result.skipped > 0u) || (Result.grown > 0u)) && !bWarnedFrameFormat;
                bWarnedFrameFormat = bWarnedFrameFormat || bReportFormat;
                {
                  TRACE_CPUPROFILER_EVENT_SCOPE_STR("FramesToProcess.emplace_back");
                  FramesToProcess.emplace_back(std::move(Frame));
                  QueuedFrames = FramesToProcess.size();
                }
                // SEND_FRAME has no acknowledgement or backpressure, so a growing
                // backlog means this secondary is falling behind; surface it.
                // Logged only on state change, with separate warn/recovery
                // thresholds (hysteresis) so a backlog oscillating near one
                // value can't flip the log every tick.
                static constexpr int32 BacklogWarningThreshold = 5;
                static constexpr int32 BacklogRecoveryThreshold = 2;
                const int32 BacklogSize = static_cast<int32>(FramesToProcess.size());
                if (BacklogSize > BacklogWarningThreshold && !bFramesToProcessBacklogged)
                {
                  UE_LOG(LogCarla, Warning,
                      TEXT("Secondary server is falling behind the primary: %d frames queued"),
                      BacklogSize);
                  bFramesToProcessBacklogged = true;
                }
                else if (BacklogSize <= BacklogRecoveryThreshold && bFramesToProcessBacklogged)
                {
                  UE_LOG(LogCarla, Log, TEXT("Secondary server has caught up with the primary"));
                  bFramesToProcessBacklogged = false;
                }
              }
            }
            // carla::log_* rather than UE_LOG, so that Shipping logs show them too.
            if (bReportDrop)
            {
              carla::log_error("multigpu: dropping a frame from the primary:",
                  carla::multigpu::FrameDataStatusName(Result.status), "at packet",
                  static_cast<uint32_t>(Result.packet_id), "(offset", Result.offset, "declaring",
                  Result.packet_size, "bytes) of a", Data.size(),
                  "byte frame. Every server must run the same CARLA build.");
            }
            if (bReportFormat)
            {
              carla::log_warning("multigpu: frame", FrameNumber, "from the primary carries",
                  Result.skipped, "packets this build does not know (first id",
                  static_cast<uint32_t>(Result.first_skipped_id), ") and", Result.grown,
                  "packets longer than it reads. Every server must run the same CARLA build.");
            }
            break;
          }
          case carla::multigpu::MultiGPUCommand::LOAD_MAP:
          {
            const carla::multigpu::LoadMapRequest Request = carla::multigpu::ParseLoadMapPayload(
                std::string_view(reinterpret_cast<const char *>(Data.data()), Data.size()));
            {
              std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
              PendingLoadMap = UTF8_TO_TCHAR(Request.map.c_str());
              PendingLoadMapExtras = Request.extras;
              PendingLoadMapId = Request.load_id;
              PendingLoadEpoch = SensorStreams.BeginEpisodeChange(Server.GetStreamingServer());
              bLoadMapPending = true;
            }
            break;
          }
          case carla::multigpu::MultiGPUCommand::GET_TOKEN:
          {
            // Resolved by actor id: local stream ids follow this secondary's own creation order.
            carla::multigpu::GetTokenRequest Request{};
            std::optional<carla::streaming::detail::token_type> Token;
            if (Data.size() >= sizeof(Request))
            {
              std::memcpy(&Request, Data.data(), sizeof(Request));
              Token = SensorStreams.Resolve(Server.GetStreamingServer(), Request.actor_id, Request.stream_id);
            }
            if (!Token)
            {
              carla::log_warning("multigpu: cannot provide a token for sensor actor ", Request.actor_id,
                  " (", Data.size(), "-byte request); replying not ready");
              carla::Buffer Reply(
                  reinterpret_cast<const unsigned char *>(carla::multigpu::kTokenNotReadyMarker.data()),
                  carla::multigpu::kTokenNotReadyMarker.size());
              Secondary->Write(std::move(Reply));
              break;
            }
            carla::Buffer Reply(reinterpret_cast<const unsigned char *>(&*Token), sizeof(*Token));
            carla::log_info("responding with a token for port ", Token->get_port());
            Secondary->Write(std::move(Reply));
            break;
          }
          case carla::multigpu::MultiGPUCommand::YOU_ALIVE:
          {
            std::string msg("Yes, I'm alive");
            carla::Buffer buf((unsigned char *) msg.c_str(), (size_t) msg.size());
            carla::log_info("responding is alive command");
            Secondary->Write(std::move(buf));
            break;
          }
          case carla::multigpu::MultiGPUCommand::ENABLE_ROS:
          {
            const auto sensor_id = FindAliasedStream(Data);
            if (sensor_id)
            {
              Server.GetStreamingServer().EnableForROS(*sensor_id);
            }
            const bool res = sensor_id.has_value();
            carla::Buffer buf(reinterpret_cast<const unsigned char *>(&res), sizeof(res));
            carla::log_info("responding ENABLE_ROS with: ", res);
            Secondary->Write(std::move(buf));
            break;
          }
          case carla::multigpu::MultiGPUCommand::DISABLE_ROS:
          {
            const auto sensor_id = FindAliasedStream(Data);
            if (sensor_id)
            {
              Server.GetStreamingServer().DisableForROS(*sensor_id);
            }
            const bool res = sensor_id.has_value();
            carla::Buffer buf(reinterpret_cast<const unsigned char *>(&res), sizeof(res));
            carla::log_info("responding DISABLE_ROS with: ", res);
            Secondary->Write(std::move(buf));
            break;
          }
          case carla::multigpu::MultiGPUCommand::IS_ENABLED_ROS:
          {
            const auto sensor_id = FindAliasedStream(Data);
            const bool res = sensor_id && Server.GetStreamingServer().IsEnabledForROS(*sensor_id);
            carla::Buffer buf(reinterpret_cast<const unsigned char *>(&res), sizeof(res));
            carla::log_info("responding IS_ENABLED_ROS with: ", res);
            Secondary->Write(std::move(buf));
            break;
          }
        }
      };

      Secondary = std::make_shared<carla::multigpu::Secondary>(PrimaryIP, PrimaryPort, CommandExecutor);
      Secondary->Connect();
      // set this server in synchronous mode
      bSynchronousMode = true;
      // From here on, OnBeginFrame sets this server's time step from every
      // primary frame; the benchmarking switch must not override it.
      FApp::SetBenchmarking(false);
      OnBeginFrameHandle = FCoreDelegates::OnBeginFrame.AddRaw(this, &FCarlaEngine::OnBeginFrame);
      if (GEngine)
      {
        OnTravelFailureHandle = GEngine->OnTravelFailure().AddLambda(
            [this](UWorld *, ETravelFailure::Type, const FString &Error)
            {
              bTravelFailed = true;
              carla::log_error("multigpu: failed to load the map the primary loaded:", TCHAR_TO_UTF8(*Error));
            });
      }
      if (!FApp::CanEverRender())
      {
        UE_LOG(LogCarla, Warning,
            TEXT("Multi-GPU secondary started without rendering (-nullrhi): camera sensors routed here will produce no data"));
      }
    }
    else
    {
      // we are primary server, starting server
      bIsPrimaryServer = true;
      SecondaryServer = Server.GetSecondaryServer();
      SecondaryServer->SetNewConnectionCallback([this]()
      {
        this->bNewConnection = true;
        UE_LOG(LogCarla, Log, TEXT("New secondary connection detected"));
      });
      if (!FApp::CanEverRender())
      {
        UE_LOG(LogCarla, Log,
            TEXT("Rendering disabled (-nullrhi): running as a non-rendering, authority-only primary. Camera sensors need a connected rendering secondary server to produce data."));
      }
    }
  }

  // create ROS2 manager
  #if defined(WITH_ROS2)
  if (Settings.ROS2)
  {
    UE_LOG(LogCarla, Log, TEXT("ROS2: Creating ROS2 Instance..."));
    auto ROS2 = carla::ros2::ROS2::GetInstance();
    const std::string Rmw = TCHAR_TO_UTF8(*Settings.RmwName);
    const auto Parsed = carla::ros2::MiddlewareFromString(Rmw);
    if (!Parsed.valid)
    {
      UE_LOG(LogCarla, Error,
          TEXT("ROS2: unrecognized --rmw value '%s'. Available: %s. ROS2 is DISABLED for this session."),
          *Settings.RmwName,
          UTF8_TO_TCHAR(carla::ros2::GetAvailableMiddleware().c_str()));
    }
    else
    {
      int32 DomainId = Settings.ROS2DomainId;
      if (DomainId != carla::ros2::kUnsetDomainId && !carla::ros2::IsValidDomainId(DomainId))
      {
        UE_LOG(LogCarla, Error,
            TEXT("ROS2: --ros-domain-id=%d is out of range [%d, %d]; using the default domain."),
            DomainId, carla::ros2::kMinDomainId, carla::ros2::kMaxDomainId);
        DomainId = carla::ros2::kUnsetDomainId;
      }
      if (!ROS2->Enable(true, Parsed.middleware, DomainId))
      {
        UE_LOG(LogCarla, Error,
            TEXT("ROS2: --rmw='%s' is not compiled into this binary. Available: %s. ROS2 is DISABLED for this session."),
            *Settings.RmwName,
            UTF8_TO_TCHAR(carla::ros2::GetAvailableMiddleware().c_str()));
      }
      else
      {
        UE_LOG(LogCarla, Log, TEXT("ROS2: enabled with middleware '%s'."), *Settings.RmwName);
        if (Settings.RmwName == TEXT("fastdds"))
        {
          // Mirrors the transport default applied in FastDDSSharedParticipant:
          // UDPv4-only unless FASTDDS_BUILTIN_TRANSPORTS is set (Fast-DDS
          // shared memory silently drops data across container/uid/version
          // boundaries, so it is opt-in).
          const char *TransportsEnv = std::getenv("FASTDDS_BUILTIN_TRANSPORTS");
          if (TransportsEnv != nullptr)
          {
            UE_LOG(LogCarla, Log,
                TEXT("ROS2: Fast-DDS builtin transports set from FASTDDS_BUILTIN_TRANSPORTS='%s'."),
                UTF8_TO_TCHAR(TransportsEnv));
          }
          else
          {
            UE_LOG(LogCarla, Log,
                TEXT("ROS2: Fast-DDS transport: UDPv4 only (default; set FASTDDS_BUILTIN_TRANSPORTS=DEFAULT to re-enable shared memory)."));
          }
        }
        // Apply the configured default topic visibility before any sensor stream is
        // created. Gated on Settings.ROS2 so non-ROS2 runs never force every stream
        // active (which would make every sensor produce data each tick).
        Server.GetStreamingServer().SetROS2TopicVisibilityDefaultEnabled(Settings.ROS2TopicVisibility);
      }
    }
  } else {
    UE_LOG(LogCarla, Log, TEXT("ROS2: ROS2 enabled..."));
  }
  #else
    UE_LOG(LogCarla, Log, TEXT("ROS2: ROS2 extension not build..."));
  #endif

  bMapChanged = true;
}

void FCarlaEngine::NotifyBeginEpisode(UCarlaEpisode &Episode)
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  Episode.EpisodeSettings.FixedDeltaSeconds = FCarlaEngine_GetFixedDeltaSeconds();
  {
    std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
    CurrentEpisode = &Episode;
    // The new episode has a new actor registry.
    MappedId.clear();
    MirrorState.Reset();
    DroppedFrames = 0u;
    bWarnedFrameFormat = false;
  }

  // Reset map settings
  UWorld* World = CurrentEpisode->GetWorld();
  ALargeMapManager* LargeMapManager = UCarlaStatics::GetLargeMapManager(World);
  if (LargeMapManager)
  {
    CurrentSettings.TileStreamingDistance = LargeMapManager->GetLayerStreamingDistance();
    CurrentSettings.ActorActiveDistance = LargeMapManager->GetActorStreamingDistance();
  }

  // The settings survive load_world(reset_settings=False) but the traffic
  // light manager is new with every map, and a map can enable sign snapping
  // on its own. Enable it on whichever side lacks it so that they agree.
  ACarlaGameModeBase* GameMode = UCarlaStatics::GetGameMode(World);
  if (ATrafficLightManager* TrafficLightManager =
          GameMode ? GameMode->GetTrafficLightManager() : nullptr)
  {
    if (CurrentSettings.bAdjustSignsHeightToGround)
    {
      TrafficLightManager->SetAdjustSignsHeightToGround(true);
    }
    else
    {
      CurrentSettings.bAdjustSignsHeightToGround =
          TrafficLightManager->GetAdjustSignsHeightToGround();
    }
  }

  if (!bIsPrimaryServer)
  {
    // set this secondary server with no-rendering mode
    CurrentSettings.bNoRenderingMode = true;
    // and synchronous, as it plays the primary's frames: its own clients (read-only
    // queries) then never wait for a tick that only the primary triggers
    CurrentSettings.bSynchronousMode = true;
  }

  CurrentEpisode->ApplySettings(CurrentSettings);

  ResetFrameCounter(GFrameNumber);

  // make connection between Episode and Recorder
  if (Recorder)
  {
    Recorder->SetEpisode(&Episode);
    Episode.SetRecorder(Recorder);
    Recorder->GetReplayer()->CheckPlayAfterMapLoaded();
  }

  Server.NotifyBeginEpisode(Episode);

  Episode.bIsPrimaryServer = bIsPrimaryServer;

  if (!bIsPrimaryServer && Secondary)
  {
    PreparedFrame.reset();
    LastPlayedFrame.reset();
    bWarnedUntimedFrame = false;
    bWarnedUnpairedFrame = false;
    bWarnedNoSensorTicks = false;
    RestoredPoses = 0u;
    RestoredPoseClasses.Reset();
    // Map actors that simulate physics (movable props) would fall or drift on
    // their own here; the primary's frames move them instead.
    for (auto &It : Episode.GetActorRegistry())
    {
      FCarlaActor *CarlaActor = It.Value.Get();
      if ((CarlaActor != nullptr) && (CarlaActor->GetActorType() == FCarlaActor::ActorType::Other) &&
          !CarlaActor->IsDormant() && (CarlaActor->GetActor() != nullptr))
      {
        if (auto *Root = Cast<UPrimitiveComponent>(CarlaActor->GetActor()->GetRootComponent()))
        {
          if (Root->IsSimulatingPhysics())
          {
            Root->SetSimulatePhysics(false);
          }
        }
      }
    }
    if (bTravelFailed)
    {
      // The engine fell back to another map: playing the primary's frames here
      // would mirror them onto the wrong world.
      bTravelFailed = false;
      DetachFromPrimary("could not load the primary's map; all servers must run the same build with the same content");
      return;
    }
    if (!LoadingMap.IsEmpty() &&
        !FPaths::GetBaseFilename(LoadingMap).Equals(Episode.GetMapName(), ESearchCase::IgnoreCase))
    {
      UE_LOG(LogCarla, Warning, TEXT("Multi-GPU: the primary loaded %s and this secondary is on %s"),
          *LoadingMap, *Episode.GetMapName());
    }

    SensorStreams.OpenEpisode(LoadingEpoch);
    bWarnedSensorBindRefused = false;

    // Re-arms the primary's full-resync flag (see Router::HandleResponse),
    // since connect-time arming predates this secondary's own level load.
    bEpisodeReadyPending = true;
    EpisodeReadyPendingSince = FPlatformTime::Seconds();
    SendEpisodeReadyWhenContentReady();
  }
}

void FCarlaEngine::SendEpisodeReadyWhenContentReady()
{
  if (!bEpisodeReadyPending || CurrentEpisode == nullptr)
  {
    return;
  }
  // The primary mirrors frames only after EPISODE_READY, so its first frame finds the furniture spawned.
  for (TActorIterator<AOpenDriveGenerator> It(CurrentEpisode->GetWorld()); It; ++It)
  {
    if (It->IsStreetFurnitureGenerating())
    {
      return;
    }
  }
  bEpisodeReadyPending = false;
  UE_LOG(LogCarla, Log, TEXT("Multi-GPU: episode content ready after %.2f s, sending EPISODE_READY"),
      FPlatformTime::Seconds() - EpisodeReadyPendingSince);
  SendEpisodeReady();
}

void FCarlaEngine::SendEpisodeReady()
{
  const std::string Ready = carla::multigpu::MakeEpisodeReadyMessage(LoadingLoadMapId);
  Secondary->Write(carla::Buffer(reinterpret_cast<const unsigned char *>(Ready.data()), Ready.size()));
}

void FCarlaEngine::DetachFromPrimary(const char *Reason)
{
  carla::log_error("multigpu:", Reason, "- this secondary stops mirroring the primary until it is restarted");
  if (Secondary)
  {
    // Joins the command threads; nothing they run waits on this thread.
    Secondary->Stop();
  }
  {
    std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
    FramesToProcess.clear();
    QueuedFrames = 0u;
  }
  PreparedFrame.reset();
  LastPlayedFrame.reset();
  FApp::SetUseFixedTimeStep(false);
}

void FCarlaEngine::NotifyEndEpisode()
{
  SensorStreams.CloseEpisode();
  Server.NotifyEndEpisode();
  uint64_t Dropped = 0u;
  {
    std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
    CurrentEpisode = nullptr;
    FramesToProcess.clear();
    QueuedFrames = 0u;
    bFramesToProcessBacklogged = false;
    Dropped = DroppedFrames;
    DroppedFrames = 0u;
  }
  if (Dropped > 1u)
  {
    carla::log_error("multigpu: dropped", Dropped, "incomplete frames from the primary in this episode");
  }
  if (DeltaMismatches > 0u)
  {
    carla::log_warning("multigpu:", DeltaMismatches, "frames of this episode ran with another time step than the primary's");
    DeltaMismatches = 0u;
  }
  if (RestoredPoses > 0u)
  {
    carla::log_warning("multigpu:", RestoredPoses, "mirror poses had moved before their capture in this episode and were restored");
    RestoredPoses = 0u;
  }
  PreparedFrame.reset();
  LastPlayedFrame.reset();
}

void FCarlaEngine::BindReplayedSensor(uint32_t PrimaryActorId, uint32_t LocalActorId, bool bCreated)
{
  FCarlaActor *CarlaActor = CurrentEpisode->FindCarlaActor(LocalActorId);
  if ((CarlaActor == nullptr) || (CarlaActor->GetActorType() != FCarlaActor::ActorType::Sensor))
  {
    return;
  }

  if (!SensorStreams.IsEpisodeOpen())
  {
    if (!bWarnedSensorBindRefused)
    {
      UE_LOG(LogCarla, Warning,
          TEXT("Multi-GPU: ignoring replayed sensor %u (primary actor %u): the episode of the latest map load is not open here (did the level load fail?); its clients get no data until it is"),
          LocalActorId, PrimaryActorId);
      bWarnedSensorBindRefused = true;
    }
    return;
  }

  ASensor *Sensor = Cast<ASensor>(CarlaActor->GetActor());
  const bool bSensorHasStream = (Sensor != nullptr) && Sensor->IsStreamReady();
  std::optional<carla::streaming::detail::stream_id_type> OwnStreamId;
  if (bSensorHasStream)
  {
    OwnStreamId = carla::streaming::detail::token_type(Sensor->GetToken()).get_stream_id();
  }
  else if (FActorSensorData *DormantData = CarlaActor->GetActorData<FActorSensorData>())
  {
    if (DormantData->Stream.IsStreamReady())
    {
      OwnStreamId = carla::streaming::detail::token_type(DormantData->Stream.GetToken()).get_stream_id();
    }
  }
  if (!OwnStreamId)
  {
    UE_LOG(LogCarla, Warning,
        TEXT("Multi-GPU: replayed sensor %u (primary actor %u) has no stream; its clients get no data"),
        LocalActorId, PrimaryActorId);
    return;
  }

  // Only a sensor created by this replay step has never ticked; a live
  // sensor's stream must not be replaced (its capture reads it concurrently).
  const bool bCanAdopt = bCreated && bSensorHasStream;
  auto ReservedStream = SensorStreams.Bind(Server.GetStreamingServer(), PrimaryActorId, *OwnStreamId, bCanAdopt);
  if (!ReservedStream)
  {
    return;
  }
  Sensor->SetDataStream(FDataStream(std::move(*ReservedStream)));
  Server.GetStreamingServer().CloseStream(*OwnStreamId);
}

void FCarlaEngine::WaitForSecondaryEpisodes()
{
  if (!SecondaryServer || !SecondaryServer->IsAnySecondaryLoading())
  {
    return;
  }
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  static constexpr double TimeoutSeconds = 30.0;
  const double Start = FPlatformTime::Seconds();
  const double Deadline = Start + TimeoutSeconds;
  UE_LOG(LogCarla, Log, TEXT("Multi-GPU: waiting for secondary servers to load the new episode"));
  while (SecondaryServer->IsAnySecondaryLoading())
  {
    if (CurrentEpisode && FCarlaEngine_IsWorldTravelPending(CurrentEpisode->GetWorld()))
    {
      // This frame belongs to a world being left: the new one waits instead.
      return;
    }
    if (FPlatformTime::Seconds() >= Deadline)
    {
      UE_LOG(LogCarla, Warning,
          TEXT("Multi-GPU: secondary servers did not load the new episode within %.0f s (waited %.0f ms); ticking without waiting"),
          TimeoutSeconds, (FPlatformTime::Seconds() - Start) * 1000.0);
      SecondaryServer->StopWaitingForSecondaryLoads();
      return;
    }
    Server.RunSome(1u);
  }
  UE_LOG(LogCarla, Log, TEXT("Multi-GPU: all secondary servers loaded the new episode after %.0f ms"),
      (FPlatformTime::Seconds() - Start) * 1000.0);
}

void FCarlaEngine::OnPreTick(UWorld *World, ELevelTick TickType, float DeltaSeconds)
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  if (TickType != ELevelTick::LEVELTICK_All)
  {
    return;
  }

  if (!bIsPrimaryServer)
  {
    const carla::multigpu::PreTickAction Action = carla::multigpu::DecidePreTick(
        bLoadMapPending,
        CurrentEpisode != nullptr,
        PreparedFrame.has_value(),
        (CurrentEpisode != nullptr) && (World == CurrentEpisode->GetWorld()));
    if (Action == carla::multigpu::PreTickAction::OpenLevel)
    {
      FString MapToLoad;
      carla::multigpu::LoadMapExtras Extras;
      {
        std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
        MapToLoad = std::move(PendingLoadMap);
        PendingLoadMap.Reset();
        Extras = std::move(PendingLoadMapExtras);
        PendingLoadMapExtras = {};
        LoadingEpoch = PendingLoadEpoch;
        LoadingLoadMapId = PendingLoadMapId;
        bLoadMapPending = false;
      }
      PreparedFrame.reset();
      LoadingMap = MapToLoad;
      // A map this package lacks would make the engine fall back to another
      // one, and frames of the primary's world would then be played there.
      if (UCarlaStatics::FindMapPath(FPaths::GetBaseFilename(MapToLoad)).IsEmpty())
      {
        DetachFromPrimary(TCHAR_TO_UTF8(*FString::Printf(
            TEXT("the primary loaded %s, which this server does not have"), *MapToLoad)));
        return;
      }
      FCarlaEngine_PrepareGeneratedWorld(CurrentEpisode->GetWorld(), Extras);
      UGameplayStatics::OpenLevel(CurrentEpisode->GetWorld(), *MapToLoad, true);
      // Frames still queued belong to the world being left; NotifyEndEpisode drops them.
      return;
    }

    if (Action == carla::multigpu::PreTickAction::Skip)
    {
      // An engine frame on this server's own clock: no primary frame, so no
      // simulation time passes either.
      return;
    }

    std::optional<FFrameData> Frame;
    {
      std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
      if (!FramesToProcess.empty() && (FramesToProcess.front().GetFrameNumber() == *PreparedFrame))
      {
        Frame.emplace(std::move(FramesToProcess.front()));
        FramesToProcess.erase(FramesToProcess.begin());
        QueuedFrames = FramesToProcess.size();
      }
    }
    if (Frame)
    {
      // Played outside the lock, so the command thread is never held up by
      // a large resync.
      PlayPrimaryFrame(*World, DeltaSeconds, *Frame);
    }
    else if (!bWarnedUnpairedFrame)
    {
      bWarnedUnpairedFrame = true;
      UE_LOG(LogCarla, Warning, TEXT("Multi-GPU: primary frame %llu, prepared for this engine frame, is gone"),
          static_cast<uint64>(*PreparedFrame));
    }
    PreparedFrame.reset();
    return;
  }

  PendingFrameTime.reset();
  if (CurrentEpisode && !bSynchronousMode && SecondaryServer->HasClientsConnected())
  {
    // set synchronous mode
    CurrentSettings.bSynchronousMode = true;
    CurrentSettings.FixedDeltaSeconds = 1 / 20.0f;
    OnEpisodeSettingsChanged(CurrentSettings);
    CurrentEpisode->ApplySettings(CurrentSettings);
    Server.GetStreamingServer().SetSynchronousMode(true);
  }

  // process RPC commands
  //
  // A synchronous client that dies (the test platform backend window is closed,
  // or the process is killed) can never send the next tick cue, and waiting for
  // it freezes the game thread, and with it the panel that has to report the
  // disconnection. Three thresholds bound that wait (see the cvars above):
  //
  //  - carla.SyncCueAbsentGrace: give up ~2 s after the port stopped having any
  //    client at all. This is the client the OS already told us is gone, checked
  //    from the first second of the wait rather than after the grace.
  //  - carla.SyncCueSilenceGrace: give up once a client that is *still*
  //    connected has been silent long enough to be hung rather than slow. The
  //    socket says the process exists; the silence says it will not cue again.
  //    Skipped while a world travel is pending (a map load is the one legitimate
  //    long gap), so this cannot cut a load.
  //  - carla.SyncCueGrace: give up once no client is connected to the RPC port
  //    any more (the polite, slow path kept for anyone who disabled the two
  //    fast ones).
  //  - carla.SyncCueCeiling: give up regardless of connections. "Somebody is
  //    connected" is not "the client that cues is alive": a second client
  //    holding the port (a monitor, a notebook, another tool) must not turn a
  //    dead cue-ing client into an unbounded freeze. This is the guarantee.
  //
  // 0 disables a threshold; carla.SyncCueTimeout=0 disables all of them
  // (upstream CARLA's wait forever).
  const double SyncWaitStarted = FPlatformTime::Seconds();
  ESyncClientPresence ClientPresence = ESyncClientPresence::Unknown;
  double PresenceCheckedAt = 0.0;
  // When the port first read "no client", 0 while it reads "connected" or
  // before the first read; the absence is clocked so a client that reconnects
  // inside carla.SyncCueAbsentGrace is not ejected for it.
  double AbsentSince = 0.0;
  bool bReportedWaitingForLiveClient = false;
  do
  {
    Server.RunSome(1u);
    // carla.SyncCueTimeout is the pre-ceiling name of the grace: unset (-1)
    // defers to carla.SyncCueGrace, 0 turns the whole watchdog off, and a
    // value above 0 overrides the grace.
    const float LegacySyncCueTimeoutSeconds = CVarCarlaSyncCueTimeout.GetValueOnGameThread();
    float SyncCueGraceSeconds = CVarCarlaSyncCueGrace.GetValueOnGameThread();
    if (LegacySyncCueTimeoutSeconds > 0.0f)
    {
      SyncCueGraceSeconds = LegacySyncCueTimeoutSeconds;
    }
    const TCHAR *const GraceCvarName = (LegacySyncCueTimeoutSeconds > 0.0f)
        ? TEXT("carla.SyncCueTimeout")
        : TEXT("carla.SyncCueGrace");
    const float SyncCueCeilingSeconds = CVarCarlaSyncCueCeiling.GetValueOnGameThread();
    const float SyncCueAbsentGraceSeconds = CVarCarlaSyncCueAbsentGrace.GetValueOnGameThread();
    const float SyncCueSilenceGraceSeconds = CVarCarlaSyncCueSilenceGrace.GetValueOnGameThread();
    const bool bWatchdogEnabled = LegacySyncCueTimeoutSeconds != 0.0f;
    const bool bGraceEnabled = bWatchdogEnabled && (SyncCueGraceSeconds > 0.0f);
    const bool bCeilingEnabled = bWatchdogEnabled && (SyncCueCeilingSeconds > 0.0f);
    const bool bAbsentGraceEnabled = bWatchdogEnabled && (SyncCueAbsentGraceSeconds > 0.0f);
    // Tied to bGraceEnabled so carla.SyncCueGrace=0 keeps its meaning: "wait for
    // a connected client, bounded only by the ceiling".
    const bool bSilenceGraceEnabled =
        bWatchdogEnabled && bGraceEnabled && (SyncCueSilenceGraceSeconds > 0.0f);
    if (bSynchronousMode && (bGraceEnabled || bCeilingEnabled || bSilenceGraceEnabled))
    {
      const double Now = FPlatformTime::Seconds();
      const double WaitedSeconds = Now - SyncWaitStarted;
      bool bAbandonWait = false;
      // The presence query is cheap but not free. While somebody is connected it
      // runs once a second (that is all a connection loss needs); the moment it
      // reads "nobody", the countdown is short enough to warrant four reads a
      // second, so a client that reconnects is noticed before AbsentGrace runs
      // out. The silence grace needs the same reading, because "connected" is
      // half of its criterion.
      if (bAbsentGraceEnabled || bSilenceGraceEnabled)
      {
        const double PresenceInterval =
            (ClientPresence == ESyncClientPresence::Absent) ? 0.25 : 1.0;
        if (Now - PresenceCheckedAt >= PresenceInterval)
        {
          PresenceCheckedAt = Now;
          ClientPresence = QuerySyncClientPresence(RPCPort);
        }
      }
      if (bAbsentGraceEnabled && (ClientPresence == ESyncClientPresence::Absent))
      {
        if (AbsentSince == 0.0)
        {
          AbsentSince = Now;
          UE_LOG(LogCarla, Log,
              TEXT("Synchronous mode: no client is connected to RPC port %u any more (%.1f s into the wait "
                   "for a tick cue); returning to asynchronous mode in %.0f s unless one reconnects "
                   "(carla.SyncCueAbsentGrace=%.0f s, 0 = only wait for the grace)."),
              static_cast<uint32>(RPCPort), WaitedSeconds, SyncCueAbsentGraceSeconds,
              SyncCueAbsentGraceSeconds);
        }
        else if (Now - AbsentSince >= SyncCueAbsentGraceSeconds)
        {
          // Same verdict as the grace path below, reached without making the
          // game thread (and the panel that reports it) pay for the grace: the
          // client is gone, nothing is connected, and no cue can arrive.
          UE_LOG(LogCarla, Error,
              TEXT("Synchronous mode lost: no tick cue for %.0f s and no client is connected to RPC port %u "
                   "any more (carla.SyncCueAbsentGrace=%.0f s). Returning to asynchronous mode so the game "
                   "thread keeps running: clients now read synchronous_mode=false and "
                   "fixed_delta_seconds=None, so a client that samples or records at a fixed delta is no "
                   "longer driven by this server. Raise carla.SyncCueAbsentGrace to wait longer after a "
                   "disconnect, or set it to 0 to only consult absence once %s (currently %.0f s) is spent."),
              WaitedSeconds, static_cast<uint32>(RPCPort), SyncCueAbsentGraceSeconds,
              GraceCvarName, SyncCueGraceSeconds);
          bAbandonWait = true;
        }
      }
      else
      {
        AbsentSince = 0.0;
      }
      // A connected client that has been silent this long is hung, not slow:
      // the socket rules out "it was killed" (the absent-grace case) and rules
      // in "the process is still there, it just stopped cue-ing" — a suspended
      // backend, or one blocked in a call with no timeout. A normal synchronous
      // frame is the fixed delta (tens of milliseconds) and the panel's backend
      // degrades its rate rather than letting a tick run long; the one
      // legitimate gap of this scale is a map load, which is why a pending
      // world travel skips the check.
      if (!bAbandonWait && bSilenceGraceEnabled &&
          (ClientPresence == ESyncClientPresence::Present) &&
          (WaitedSeconds > SyncCueSilenceGraceSeconds) &&
          !FCarlaEngine_IsWorldTravelPending(World))
      {
        UE_LOG(LogCarla, Error,
            TEXT("Synchronous mode lost: a client is still connected to RPC port %u, but no tick cue has "
                 "arrived for %.0f s, which reached carla.SyncCueSilenceGrace (%.0f s) -- criterion: "
                 "connected but silent, i.e. the process is there and hung rather than gone or slow, and "
                 "no world travel is pending that would explain the gap. Returning to asynchronous mode "
                 "so the game thread keeps running: clients now read synchronous_mode=false and "
                 "fixed_delta_seconds=None, so a client that samples or records at a fixed delta is no "
                 "longer driven by this server. Raise carla.SyncCueSilenceGrace (currently %.0f s) if a "
                 "live client legitimately pauses that long, or set it to 0 to only bound this case with "
                 "carla.SyncCueCeiling (%.0f s)."),
            static_cast<uint32>(RPCPort), WaitedSeconds, SyncCueSilenceGraceSeconds,
            SyncCueSilenceGraceSeconds, SyncCueCeilingSeconds);
        bAbandonWait = true;
      }
      if (!bAbandonWait && bCeilingEnabled && (WaitedSeconds > SyncCueCeilingSeconds))
      {
        // The guarantee. Say plainly that connections may still exist: this is
        // not "the client is gone", it is "the cue-ing client has been silent
        // beyond the ceiling".
        UE_LOG(LogCarla, Error,
            TEXT("Synchronous mode lost: no tick cue for %.0f s, which reached carla.SyncCueCeiling "
                 "(%.0f s). A client may still be connected to RPC port %u, but a client that has not "
                 "cued for this long is treated as gone so the game thread cannot stay frozen forever. "
                 "Returning to asynchronous mode: clients now read synchronous_mode=false and "
                 "fixed_delta_seconds=None, so a client that samples or records at a fixed delta is no "
                 "longer driven by this server. Raise carla.SyncCueCeiling (currently %.0f s) if a live "
                 "client legitimately pauses that long, or set it to 0 to never bound the wait."),
            WaitedSeconds, SyncCueCeilingSeconds, static_cast<uint32>(RPCPort),
            SyncCueCeilingSeconds);
        bAbandonWait = true;
      }
      else if (!bAbandonWait && bGraceEnabled && (WaitedSeconds > SyncCueGraceSeconds))
      {
        // The OS query is cheap but not free: once a second is far more than
        // enough to notice a connection that went away. (With the absent grace
        // on, the value is already fresh from the poll above.)
        if (!bAbsentGraceEnabled && (Now - PresenceCheckedAt >= 1.0))
        {
          PresenceCheckedAt = Now;
          ClientPresence = QuerySyncClientPresence(RPCPort);
        }
        if (ClientPresence == ESyncClientPresence::Present)
        {
          if (!bReportedWaitingForLiveClient)
          {
            bReportedWaitingForLiveClient = true;
            UE_LOG(LogCarla, Warning,
                TEXT("No tick cue for %.0f s in synchronous mode, but a client is still connected "
                     "to RPC port %u: waiting for it (synchronous mode lets a live client set the pace, "
                     "so the world is paused, not wedged). %s=%.0f s. carla.SyncCueSilenceGrace=%.0f s "
                     "(0 = only the ceiling applies) ends the wait once a connected client has been "
                     "silent that long, and carla.SyncCueCeiling=%.0f s bounds it unconditionally "
                     "(0 = never) even while clients stay connected."),
                WaitedSeconds, static_cast<uint32>(RPCPort), GraceCvarName, SyncCueGraceSeconds,
                SyncCueSilenceGraceSeconds, SyncCueCeilingSeconds);
          }
        }
        else
        {
          // Absent, or Unknown because this platform cannot tell: the client is
          // gone as far as this process can establish. Say exactly what it costs.
          UE_LOG(LogCarla, Error,
              TEXT("Synchronous mode lost: no tick cue for %.0f s and %s. Returning to asynchronous "
                   "mode so the game thread keeps running: clients now read synchronous_mode=false "
                   "and fixed_delta_seconds=None, so a client that samples or records at a fixed "
                   "delta is no longer driven by this server. Raise %s (currently %.0f s), raise "
                   "carla.SyncCueSilenceGrace, or set carla.SyncCueGrace, carla.SyncCueSilenceGrace "
                   "and carla.SyncCueCeiling to 0 (or carla.SyncCueTimeout=0) to wait forever."),
              WaitedSeconds,
              (ClientPresence == ESyncClientPresence::Absent)
                  ? TEXT("no client is connected to the RPC port any more")
                  : TEXT("this platform cannot tell whether a client is connected"),
              GraceCvarName, SyncCueGraceSeconds);
          bAbandonWait = true;
        }
      }
      if (bAbandonWait)
      {
        CurrentSettings.bSynchronousMode = false;
        CurrentSettings.FixedDeltaSeconds.Reset();
        bSynchronousMode = false;
        Server.GetStreamingServer().SetSynchronousMode(false);
        if (CurrentEpisode != nullptr)
        {
          CurrentEpisode->ApplySettings(CurrentSettings);
        }
        break;
      }
    }
  }
  while (bSynchronousMode && !Server.TickCueReceived());

  // load_world() only schedules the travel, for the next engine frame: this
  // frame still belongs to the world being left, and is never sent.
  bool bLeavingWorld = FCarlaEngine_IsWorldTravelPending(World);

  // Frames sent while a secondary is still loading are dropped there.
  if (bSynchronousMode && !bLeavingWorld)
  {
    WaitForSecondaryEpisodes();
    // Another client's load_world can be served while waiting.
    bLeavingWorld = FCarlaEngine_IsWorldTravelPending(World);
  }

  if (CurrentEpisode && (World == CurrentEpisode->GetWorld()) && !bLeavingWorld)
  {
    // The world's clocks before UWorld::Tick adds this frame's delta to them.
    const AWorldSettings *WorldSettings = World->GetWorldSettings();
    FPendingFrameTime Time;
    Time.DeltaSeconds = DeltaSeconds;
    Time.TimeSeconds = World->TimeSeconds;
    Time.UnpausedTimeSeconds = World->UnpausedTimeSeconds;
    Time.RealTimeSeconds = World->RealTimeSeconds;
    Time.AudioTimeSeconds = World->AudioTimeSeconds;
    Time.TimeDilation = WorldSettings ? WorldSettings->GetEffectiveTimeDilation() : 1.0f;
    PendingFrameTime = Time;
  }

  // update frame counter
  UpdateFrameCounter();

  if (CurrentEpisode)
  {
    CurrentEpisode->TickTimers(DeltaSeconds);
  }
}

void FCarlaEngine::OnBeginFrame()
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  bFramePlayedThisTick = false;
  PreparedFrame.reset();
  if (!Secondary)
  {
    return;
  }

  const bool bConnected = Secondary->IsConnected();
  if (bWasConnectedToPrimary && !bConnected)
  {
    carla::log_warning("multigpu: lost the connection to the primary; this secondary stops mirroring "
        "it and runs on its own clock until it is restarted");
  }
  bWasConnectedToPrimary = bConnected;

  if (bResyncRequested && bConnected && CurrentEpisode && SensorStreams.IsEpisodeOpen())
  {
    const double Now = FPlatformTime::Seconds();
    if (Now - LastResyncRequestSeconds >= 1.0)
    {
      LastResyncRequestSeconds = Now;
      bResyncRequested = false;
      UE_LOG(LogCarla, Log, TEXT("Multi-GPU: missed state of the primary; asking it for a resync"));
      SendEpisodeReady();
    }
  }

  SendEpisodeReadyWhenContentReady();

  carla::multigpu::BeginFrameState State;
  State.connected = bConnected;
  State.has_episode = (CurrentEpisode != nullptr);
  State.travel_pending = State.has_episode && FCarlaEngine_IsWorldTravelPending(CurrentEpisode->GetWorld());
  // While EPISODE_READY is held back, frames run on this server's own clock so the content can finish.
  State.load_map_pending = bLoadMapPending || bEpisodeReadyPending;
  State.exit_requested = IsEngineExitRequested();
  const carla::multigpu::BeginFrameAction Action = carla::multigpu::DecideBeginFrame(State);

  if (Action == carla::multigpu::BeginFrameAction::OwnClock)
  {
    // Not mirroring anything: serve RPCs on this server's own clock, without
    // spinning (RunSome returns at once when there is no work).
    Server.RunSome(1u);
    static constexpr double MinFrameSeconds = 1.0 / 50.0;
    const double Elapsed = FPlatformTime::Seconds() - LastOwnClockFrameSeconds;
    if (Elapsed < MinFrameSeconds)
    {
      FPlatformProcess::Sleep(static_cast<float>(MinFrameSeconds - Elapsed));
    }
    LastOwnClockFrameSeconds = FPlatformTime::Seconds();
    FApp::SetUseFixedTimeStep(false);
    return;
  }

  // Never wait without an episode or while a map load is pending or a travel
  // is scheduled: the primary waits for this server's EPISODE_READY, which is
  // only sent from NotifyBeginEpisode, inside the travel.
  const bool bCanWait = (Action == carla::multigpu::BeginFrameAction::Wait);
  std::optional<uint64_t> Frame;
  std::optional<float> Delta;
  do
  {
    Server.RunSome(1u);
    if (!bCanWait || bLoadMapPending || IsEngineExitRequested() || !Secondary->IsConnected())
    {
      break;
    }
    if (QueuedFrames.load() == 0u)
    {
      // RunSome returns at once when it has nothing to do: without this the
      // loop spins a core until the command thread queues a frame. A sleep on
      // the monotonic clock, unlike a timed condition wait with this libc++.
      FPlatformProcess::SleepNoStats(0.0005f);
      continue;
    }
    std::scoped_lock<std::mutex> Lock(FrameToProcessMutex);
    if (!FramesToProcess.empty())
    {
      Frame = FramesToProcess.front().GetFrameNumber();
      if (const carla::multigpu::FrameTime *Time = FramesToProcess.front().GetFrameTime())
      {
        Delta = Time->delta_seconds;
      }
    }
  }
  while (!Frame);

  // This engine frame's time step: UEngine::UpdateTimeAndHandleMaxTickRate,
  // which runs right after this delegate, turns it back into this very float,
  // so the world ticks with exactly the primary's delta.
  const bool bTimed = Delta && carla::multigpu::IsUsableDelta(*Delta);
  FApp::SetUseFixedTimeStep(bTimed);
  if (bTimed)
  {
    FApp::SetFixedDeltaTime(static_cast<double>(*Delta));
  }
  PreparedFrame = Frame;
}

void FCarlaEngine::PlayPrimaryFrame(UWorld &World, float DeltaSeconds, FFrameData &Frame)
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  const uint64_t FrameNumber = Frame.GetFrameNumber();
  const carla::multigpu::FrameTime *Time = Frame.GetFrameTime();
  if (Time)
  {
    if (DeltaSeconds != Time->delta_seconds)
    {
      if (DeltaMismatches++ == 0u)
      {
        carla::log_warning("multigpu: frame", FrameNumber, "ran with a", DeltaSeconds,
            "s time step instead of the primary's", Time->delta_seconds, "s");
      }
    }

    // The primary's world clocks before this frame's accumulation: UWorld::Tick
    // then adds the same float to the same doubles, so the world time materials,
    // animations and tick intervals see is the primary's, bit for bit.
    World.TimeSeconds = Time->world_time_seconds;
    World.UnpausedTimeSeconds = Time->world_unpaused_time_seconds;
    World.RealTimeSeconds = Time->world_real_time_seconds;
    World.AudioTimeSeconds = Time->world_audio_time_seconds;
    if (AWorldSettings *WorldSettings = World.GetWorldSettings())
    {
      if (WorldSettings->TimeDilation != Time->time_dilation)
      {
        WorldSettings->TimeDilation = Time->time_dilation;
      }
    }

    const bool bConsecutive = carla::multigpu::IsConsecutive(LastPlayedFrame, FrameNumber);
    if (carla::multigpu::NeedsResync(LastPlayedFrame, FrameNumber, Time->full_resync))
    {
      // A frame went missing: this server lacks whatever it carried.
      bResyncRequested = true;
    }
    if (!bConsecutive)
    {
      // What the primary's clocks read while it served the RPCs this frame
      // replays (spawns, attachments): before its TickTimers of this frame.
      CurrentEpisode->SetTimers(
          Time->elapsed_game_time - Time->delta_seconds,
          Time->visual_game_time - Time->delta_seconds);
      FCarlaEngine::ResetFrameCounter(FrameNumber - 1u);
      UE_LOG(LogCarla, Log, TEXT("Multi-GPU: following the primary's clock from frame %llu (elapsed %.6f s)"),
          static_cast<uint64>(FrameNumber), Time->elapsed_game_time);
    }
    MirrorPrimarySettings(*Time);
    if (!Frame.HasSensorTicks() && !bWarnedNoSensorTicks)
    {
      bWarnedNoSensorTicks = true;
      carla::log_warning("multigpu: the primary does not say which sensors tick; no sensor of this "
          "secondary will produce data. Every server must run the same CARLA build.");
    }
  }

  {
    TRACE_CPUPROFILER_EVENT_SCOPE_STR("FramesToProcess.PlayFrameData");
    // Ends with the frame counter set to the primary's frame number.
    Frame.PlayFrameData(
        CurrentEpisode,
        MappedId,
        MirrorState,
        [this](uint32_t PrimaryActorId, uint32_t LocalActorId, bool bCreated)
        {
          BindReplayedSensor(PrimaryActorId, LocalActorId, bCreated);
        },
        [this](uint32_t PrimaryActorId)
        {
          SensorStreams.Unbind(Server.GetStreamingServer(), PrimaryActorId);
        });
  }

  if (Time)
  {
    CurrentEpisode->SetTimers(Time->elapsed_game_time, Time->visual_game_time);
    LastPlayedFrame = FrameNumber;
  }
  else
  {
    if (!bWarnedUntimedFrame)
    {
      bWarnedUntimedFrame = true;
      carla::log_warning("multigpu: the primary sends frames without its clock (an older build?); "
          "this secondary stamps them with its own. Every server must run the same CARLA build.");
    }
    CurrentEpisode->TickTimers(DeltaSeconds);
    LastPlayedFrame.reset();
  }
  bFramePlayedThisTick = true;
}

void FCarlaEngine::RestorePlayedPoses()
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  for (const auto &Played : MirrorState.PlayedPoses)
  {
    FCarlaActor *CarlaActor = CurrentEpisode->FindCarlaActor(Played.first);
    if ((CarlaActor == nullptr) || CarlaActor->IsDormant() || (CarlaActor->GetActor() == nullptr))
    {
      continue;
    }
    const FTransform Current = CarlaActor->GetActorGlobalTransform();
    const FTransform &Pose = Played.second;
    // 1e-3 cm and about 1e-4 degrees
    const bool bMoved =
        !Current.GetLocation().Equals(Pose.GetLocation(), 1e-3) ||
        (Current.GetRotation().AngularDistance(Pose.GetRotation()) > FMath::DegreesToRadians(1e-4));
    if (!bMoved)
    {
      continue;
    }
    AActor *Actor = CarlaActor->GetActor();
    FTransform Restored = Pose;
    Restored.SetScale3D(Actor->GetActorScale3D());
    CarlaActor->SetActorGlobalTransform(Restored, ETeleportType::None);
    ++RestoredPoses;
    const FName ClassName = Actor->GetClass()->GetFName();
    if (!RestoredPoseClasses.Contains(ClassName))
    {
      RestoredPoseClasses.Add(ClassName);
      UE_LOG(LogCarla, Warning,
          TEXT("Multi-GPU: a %s mirror moved on its own between playing frame %llu and its capture; restored the primary's pose"),
          *ClassName.ToString(), static_cast<uint64>(FCarlaEngine::GetFrameCounter()));
    }
  }
}

void FCarlaEngine::MirrorPrimarySettings(const carla::multigpu::FrameTime &Time)
{
  FEpisodeSettings Settings = CurrentEpisode->GetSettings();
  SettingsFromFrameTime(Time, Settings);
  // A secondary plays the primary's frames, so it is synchronous whatever the
  // primary runs, and never renders its own viewport.
  Settings.bSynchronousMode = true;
  Settings.bNoRenderingMode = true;
  if (FCarlaEngine_SameSettings(Settings, CurrentEpisode->GetSettings()))
  {
    return;
  }
  CurrentEpisode->ApplySettings(Settings);
  // set_episode_settings applies these two itself; do the same here.
  if (ACarlaGameModeBase *GameMode = UCarlaStatics::GetGameMode(CurrentEpisode->GetWorld()))
  {
    if (ALargeMapManager *LargeMap = GameMode->GetLMManager())
    {
      LargeMap->ConsiderSpectatorAsEgo(Settings.SpectatorAsEgo);
    }
    if (ATrafficLightManager *TrafficLightManager = GameMode->GetTrafficLightManager())
    {
      TrafficLightManager->SetAdjustSignsHeightToGround(Settings.bAdjustSignsHeightToGround);
    }
  }
  UE_LOG(LogCarla, Log, TEXT("Multi-GPU: mirroring the primary's settings (fixed delta %s, substepping %s)"),
      Settings.FixedDeltaSeconds.IsSet() ? *FString::SanitizeFloat(Settings.FixedDeltaSeconds.GetValue()) : TEXT("none"),
      Settings.bSubstepping ? TEXT("on") : TEXT("off"));
}


void FCarlaEngine::OnPostTick(UWorld *World, ELevelTick TickType, float DeltaSeconds)
{
  TRACE_CPUPROFILER_EVENT_SCOPE_STR(__FUNCTION__);
  // With -RenderOffScreen nobody can see the main viewport, but its world
  // render still costs a full scene pass (Lumen, shadows, clouds) every frame
  // next to the sensors' own captures. Keep it disabled in that mode; sensors
  // are independent scene captures and are unaffected.
  static const bool bRenderOffScreen =
      FParse::Param(FCommandLine::Get(), TEXT("RenderOffScreen"));
  if (bRenderOffScreen && GEngine && GEngine->GameViewport &&
      !GEngine->GameViewport->bDisableWorldRendering)
  {
    GEngine->GameViewport->bDisableWorldRendering = true;
  }
  // FScene::SceneFrameNumber normally advances once per main-viewport world
  // render (FRendererModule::BeginRenderingViewFamilies). With the viewport's
  // world render disabled it freezes, every scene capture gets
  // ViewFamily.FrameNumber == 0, and all frame-keyed renderer caches (global
  // distance field, virtual shadow maps, Lumen temporal state) treat every
  // capture as "never rendered" and rebuild from scratch. Advance it manually
  // so sensors keep the normal per-frame cache behavior.
  if (World && World->Scene && GEngine && GEngine->GameViewport &&
      GEngine->GameViewport->bDisableWorldRendering)
  {
    World->Scene->IncrementFrameNumber();
  }
  // tick the recorder/replayer system
  if (GetCurrentEpisode())
  {
    // First, so that the frame sent below carries what a replay just set
    // (actor poses, visual time), as the primary's own snapshot does.
    auto* EpisodeRecorder = GetCurrentEpisode()->GetRecorder();
    if (EpisodeRecorder)
    {
      EpisodeRecorder->Ticking(DeltaSeconds);
    }

    // Only frames whose start OnPreTick recorded, of the episode's world, and
    // never the frame that leaves it.
    if (bIsPrimaryServer && PendingFrameTime && SecondaryServer->HasClientsConnected() &&
        (World == GetCurrentEpisode()->GetWorld()) && !FCarlaEngine_IsWorldTravelPending(World))
    {
      const bool bWasNewConnection = bNewConnection.exchange(false);
      FFrameData &FrameData = GetCurrentEpisode()->GetFrameData();
      FrameData.GetFrameData(GetCurrentEpisode(), true, bWasNewConnection);

      carla::multigpu::FrameTime Time;
      Time.frame = FCarlaEngine::GetFrameCounter();
      Time.delta_seconds = PendingFrameTime->DeltaSeconds;
      Time.elapsed_game_time = GetCurrentEpisode()->GetElapsedGameTime();
      Time.visual_game_time = GetCurrentEpisode()->GetVisualGameTime();
      Time.world_time_seconds = PendingFrameTime->TimeSeconds;
      Time.world_unpaused_time_seconds = PendingFrameTime->UnpausedTimeSeconds;
      Time.world_real_time_seconds = PendingFrameTime->RealTimeSeconds;
      Time.world_audio_time_seconds = PendingFrameTime->AudioTimeSeconds;
      Time.time_dilation = PendingFrameTime->TimeDilation;
      Time.full_resync = bWasNewConnection;
      FrameTimeFromSettings(GetCurrentEpisode()->GetSettings(), Time);
      FrameData.SetFrameTime(Time);

      std::ostringstream OutStream;
      FrameData.Write(OutStream);

      // send frame data to secondary
      std::string Tmp(OutStream.str());
      SecondaryServer->GetCommander().SendFrameData(carla::Buffer(std::move((unsigned char *) Tmp.c_str()), (size_t) Tmp.size()));

#if !UE_BUILD_SHIPPING
      if (CVarCarlaMultiGpuVerifyFrames.GetValueOnGameThread() != 0)
      {
        FFrameData Check;
        const carla::multigpu::FrameDataReadResult Result =
            Check.Read(reinterpret_cast<const uint8_t *>(Tmp.data()), Tmp.size());
        if (!Result.IsComplete() || (Result.skipped > 0u) || (Result.grown > 0u))
        {
          UE_LOG(LogCarla, Error,
              TEXT("Multi-GPU: the frame sent to the secondaries does not read back: %s at packet %u (offset %llu), %u unknown and %u longer packets"),
              UTF8_TO_TCHAR(carla::multigpu::FrameDataStatusName(Result.status)),
              static_cast<uint32>(Result.packet_id), static_cast<uint64>(Result.offset),
              Result.skipped, Result.grown);
        }
      }
#endif // !UE_BUILD_SHIPPING

      // Game thread, like the get_sensor_token RPC: it must not run inside a
      // Router callback, and the secondary answers GET_TOKEN on its command
      // thread, so this cannot wait on either game thread.
      if (bWasNewConnection)
      {
        const std::size_t Rerouted = SecondaryServer->GetCommander().RerouteLostSensors();
        if (Rerouted > 0u)
        {
          UE_LOG(LogCarla, Log, TEXT("Multi-GPU: routed %d sensors of a lost secondary to a new one"),
              static_cast<int32>(Rerouted));
        }
      }
    }

    // Every server records its own events here, with or without secondaries
    // (a secondary never sends them), so they never pile up.
    GetCurrentEpisode()->GetFrameData().Clear();
  }
  PendingFrameTime.reset();

  // A secondary only captures and broadcasts frames that carry the primary's
  // state, on the world it was played on.
  const bool bCaptureThisFrame = bIsPrimaryServer ||
      (bFramePlayedThisTick && CurrentEpisode && (World == CurrentEpisode->GetWorld()));
  if ((TickType == ELevelTick::LEVELTICK_All) && (CurrentEpisode != nullptr) && bCaptureThisFrame)
  {
    if (!bIsPrimaryServer)
    {
      RestorePlayedPoses();
    }

    // Look for lightsubsystem
    bool LightUpdatePending = false;
    if (World)
    {
      UCarlaLightSubsystem* CarlaLightSubsystem = World->GetSubsystem<UCarlaLightSubsystem>();
      if (CarlaLightSubsystem)
      {
        LightUpdatePending = CarlaLightSubsystem->IsUpdatePending();
      }
    }

    // send the worldsnapshot
    WorldObserver.BroadcastTick(*CurrentEpisode, DeltaSeconds, bMapChanged, LightUpdatePending);
    CurrentEpisode->GetSensorManager().PostPhysTick(World, TickType, DeltaSeconds);
    ResetSimulationState();
  }
  bFramePlayedThisTick = false;
}

void FCarlaEngine::OnPreWorldInitialization(UWorld *World, const UWorld::InitializationValues IVS)
{
  // Chaos rebuilds its dynamic BVH tree in an async task and swaps it in only
  // when that task has finished, so the frame a contact is first detected
  // depends on wall-clock timing. Its grid has no such history. Chaos reads
  // this cvar when it builds a world's acceleration structures, and changing
  // it while they exist breaks the swap (a check in
  // CopyUnBuiltDynamicAccelerationStructures), hence here and not on
  // apply_settings.
  static const TCHAR *CVarName = TEXT("p.Chaos.AccelerationStructureUseDynamicTree");
  IConsoleVariable *CVar = IConsoleManager::Get().FindConsoleVariable(CVarName);
  if (CVar == nullptr)
  {
    if (CurrentSettings.bDeterministicCollisions)
    {
      UE_LOG(LogCarla, Warning, TEXT("%s not found: collisions are not deterministic"), CVarName);
    }
    return;
  }
  if (CurrentSettings.bDeterministicCollisions)
  {
    if (!DynamicTreeBeforeDeterministicCollisions.IsSet())
    {
      DynamicTreeBeforeDeterministicCollisions = CVar->GetInt();
    }
    CVar->Set(0, ECVF_SetByCode);
  }
  else if (DynamicTreeBeforeDeterministicCollisions.IsSet())
  {
    CVar->Set(DynamicTreeBeforeDeterministicCollisions.GetValue(), ECVF_SetByCode);
    DynamicTreeBeforeDeterministicCollisions.Reset();
  }
}

void FCarlaEngine::OnEpisodeSettingsChanged(const FEpisodeSettings &Settings)
{
  CurrentSettings = FEpisodeSettings(Settings);

  // A secondary plays the primary's frames: it is synchronous whatever it is told.
  bSynchronousMode = bIsPrimaryServer ? Settings.bSynchronousMode : true;

#if WITH_EDITOR
  if (GEngine && GEngine->GameViewport)
  {
    // -RenderOffScreen keeps the invisible main viewport's world render off
    // regardless of the episode's no-rendering setting (see OnPostTick).
    GEngine->GameViewport->bDisableWorldRendering = Settings.bNoRenderingMode ||
        FParse::Param(FCommandLine::Get(), TEXT("RenderOffScreen"));
  }
#endif
  if (bIsPrimaryServer)
  {
    FCarlaEngine_SetFixedDeltaSeconds(Settings.FixedDeltaSeconds);
  }
  else
  {
    // OnBeginFrame sets this server's time step from every primary frame. Its
    // sensor streams wait for slow clients instead of dropping their data.
    Server.GetStreamingServer().SetSynchronousMode(true);
  }

  // Setting parameters for physics substepping
  UPhysicsSettings* PhysSett = UPhysicsSettings::Get();
  PhysSett->bSubstepping = Settings.bSubstepping;
  PhysSett->MaxSubstepDeltaTime = Settings.MaxSubstepDeltaTime;
  PhysSett->MaxSubsteps = Settings.MaxSubsteps;

  UWorld* World = CurrentEpisode->GetWorld();
  ALargeMapManager* LargeMapManager = UCarlaStatics::GetLargeMapManager(World);
  if (LargeMapManager)
  {
    LargeMapManager->SetLayerStreamingDistance(Settings.TileStreamingDistance);
    LargeMapManager->SetActorStreamingDistance(Settings.ActorActiveDistance);
  }
}

void FCarlaEngine::ResetSimulationState()
{
  bMapChanged = false;
}
