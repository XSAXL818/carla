#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"

/** One route preset of a map (as served by GET /maps). */
struct FMapPreset
{
	FString Id;
	FString Name;
	FString Kind;
	float LengthKm = 0.f;
	int32 Waypoints = 0;
};

struct FMapInfo
{
	FString Id;
	FString Name;
	int32 Roads = 0;
	int32 Junctions = 0;
	TArray<FMapPreset> Presets;
};

struct FVehicleInfo
{
	FString Id;
	FString Name;
	FString Cls;
};

struct FWeatherInfo
{
	FString Id;
	FString Name;
	FString Desc;
};

/**
 * One knob of the backend's custom weather block, exactly as GET /weather
 * describes it (`custom.params`). The panel renders whatever the schema
 * declares, so the ranges and labels never live in the UI: a parameter added
 * or re-ranged in `catalog.WEATHER_CUSTOM_KEYS` reaches the sliders on the next
 * catalog load without touching C++.
 */
struct FWeatherParam
{
	FString Key;
	FString Label;
	FString Unit;
	float Min = 0.f;
	float Max = 100.f;
	float Step = 1.f;
	/** True when the schema carried both min and max, i.e. a slider is possible. */
	bool bHasRange = false;
	/** The backend's ClearNoon baseline for this key (0 when it declared none). */
	float Default = 0.f;
};

/** The `custom` half of GET /weather: the synthetic preset and its knobs. */
struct FWeatherCustomInfo
{
	/** The id to post as `preset` when the sliders are in use ("custom"). */
	FString Id;
	FString Name;
	TArray<FWeatherParam> Params;
};

struct FTrafficInfo
{
	FString Id;
	FString Name;
	int32 Vehicles = 0;
	int32 Walkers = 0;
};

struct FAlgoOption
{
	FString Value;
	FString Label;
};

/**
 * One parameter of an algorithm, exactly as GET /algorithms describes it.
 *
 * Nothing here names a specific parameter: the panel dispatches on Type and
 * renders from Group / Min / Max / Step / Unit / Default, so a new algorithm or
 * a new parameter only needs the backend catalogue changed.
 */
struct FAlgoParam
{
	FString Key;
	FString Label;
	/** enum | number | bool. Any other value is rendered read-only (see
	 *  STestPlatformUI::UnknownParamRow) instead of being dropped or crashing. */
	FString Type;
	FString Unit;
	/** Schema grouping; empty means "no group heading". */
	FString Group;
	float Min = 0.f;
	float Max = 100.f;
	float Step = 1.f;
	/** True when the schema carried both min and max, i.e. a slider is possible. */
	bool bHasRange = false;
	float NumberDefault = 0.f;
	bool bBoolDefault = false;
	FString StringDefault;
	TArray<FAlgoOption> Options;
};

/**
 * One algorithm parameter's value as the panel holds it.
 *
 * Which field matters is decided by the schema's Type, never by the key, so the
 * panel can carry parameters it has never heard of.
 */
struct FAlgoParamValue
{
	/** The schema Type this value was created for, so a value cannot be read
	 *  back as the wrong kind after the schema changed underneath it. */
	FString Type;
	FString StringValue; // enum (and any string-shaped type)
	float Number = 0.f;
	bool bBool = false;
	/** True once the user moved the control. False means "still the schema
	 *  default", which is what makes switching algorithms pick up the new
	 *  schema's default instead of the old algorithm's value. */
	bool bUserSet = false;
};

/** The schema's default for one parameter. */
FAlgoParamValue DefaultAlgoParamValue(const FAlgoParam& Param);

/**
 * The value the config must carry for Param: the user's when they set one, the
 * schema default otherwise. The panel renders with this same call, so what the
 * user sees and what is posted cannot drift apart.
 */
FAlgoParamValue ResolveAlgoParamValue(const FAlgoParam& Param,
	const TMap<FString, FAlgoParamValue>& Values);

/** The schema's label, or a readable fallback derived from the key. */
FString AlgoParamLabel(const FAlgoParam& Param);

struct FAlgoInfo
{
	FString Id;
	FString Name;
	FString Desc;
	TArray<FAlgoParam> Params;
};

/** Custom vehicle configuration applied on spawn and live during preview. */
struct FEgoCustomConfig
{
	// ---- Appearance & Lights ----
	bool bUseCustomColor = false;
	FColor PaintColor = FColor(28, 178, 224, 255);
	/** Bitmask of the 11 VehicleLightState flags (indexed 0..10). */
	uint32 LightMask = 0;
	/** Bitmask of open doors: bit0=FL, bit1=FR, bit2=RL, bit3=RR. */
	uint32 DoorMask = 0;
	/** Preview-only front-wheel steering showcase angle in degrees (-35..+35). */
	float PreviewSteerDeg = 0.f;

	// ---- Powertrain & Chassis & Tires (verified UE 5.8 Chaos fields) ----
	bool bCustomPhysics = false;
	float MaxTorque = 360.f;           // Nm (100..1200)
	float MaxRPM = 6000.f;             // rpm (3000..10000)
	int32 DifferentialType = 1;        // 1=AWD, 2=FWD, 3=RWD (EVehicleDifferential)
	float FrontRearSplit = 0.5f;       // 0..1
	bool bUseAutomaticGears = true;
	float FinalRatio = 4.0f;           // 2.0..6.5
	float GearChangeTime = 0.35f;      // 0.05..1.20 s
	float Mass = 1650.f;               // kg (600..4000)
	float DragCoefficient = 0.28f;     // 0.15..0.80
	float DownforceCoefficient = 0.30f;// 0.00..1.50
	float CenterOfMassX = 0.f;         // -0.80..+0.80 m
	float CenterOfMassZ = 0.f;         // -0.50..+0.50 m
	float FrictionMultiplier = 1.0f;   // 0.30..2.50
	float MaxSteerAngle = 60.f;        // 25..75 deg
	float MaxBrakeTorque = 1800.f;     // 400..4000 Nm
	bool bAbsEnabled = true;
	bool bTractionControlEnabled = true;
	bool bUseSweepWheelCollision = false;

	// ---- Blueprint & Interface Attributes ----
	bool bStickyControl = true;
	bool bTerramechanics = false;
	bool bRos2Ackermann = false;
	bool bRos2Autoware = false;

	// ---- Ackermann PID ----
	bool bCustomAckermann = false;
	float SpeedKp = 0.15f;
	float SpeedKi = 0.00f;
	float SpeedKd = 0.00f;
	float AccelKp = 0.01f;
	float AccelKi = 0.00f;
	float AccelKd = 0.00f;

	bool HasAnyCustomization() const
	{
		return bUseCustomColor || LightMask != 0 || DoorMask != 0
			|| !FMath::IsNearlyZero(PreviewSteerDeg, 0.25f)
			|| bCustomPhysics || bCustomAckermann
			|| !bStickyControl || bTerramechanics || bRos2Ackermann || bRos2Autoware;
	}
};

/** What the UI currently has selected. */
struct FPlatformSelection
{
	FString MapId;
	FString RoutePresetId;
	FString EgoBlueprint;
	FEgoCustomConfig EgoCustom;
	FString WeatherId;
	FString TrafficId;
	FString AlgoId;
	/**
	 * Every algorithm parameter the selected algorithm's schema declared, keyed
	 * by the schema key. There is no per-parameter field: adding a parameter is a
	 * backend-only change (see FAlgoParam).
	 */
	TMap<FString, FAlgoParamValue> AlgoParams;
	/**
	 * The custom-weather knobs the user has dialled in, keyed by the schema key
	 * (see FWeatherParam). Only meaningful while WeatherId is the custom preset
	 * id; selecting a named preset clears it so no stale custom block can be
	 * posted or shown after the user went back to "晴·正午".
	 */
	TMap<FString, float> WeatherCustomParams;
};

/**
 * Whether `FSessionStatus::TickHz` is something the backend observed or the rate
 * it is aiming at.
 *
 * The backend cannot measure the loop's real rate until its first window closes
 * (~1.1 s at 20 Hz), and until then it sends the pacing target in `tick_hz` so
 * the number is never absent. That stand-in used to reach the sync chip, which
 * therefore stated "同步模式 · 20 Hz" for a second and then quietly revised
 * itself. `Unknown` is the compat case: a backend old enough not to send the
 * flag at all, where the chip keeps its previous fallback (1/FixedDelta).
 */
enum class ETestPlatformTickRate : uint8
{
	Unknown,
	Measuring,
	Measured,
};

/** One event row returned by GET /sessions/{id}/events.json. */
struct FSessionEventItem
{
	FString Type;
	float SimTime = 0.f;
	FString Severity;
	FString Detail;
};

/** Live session state polled from the backend. */
struct FSessionStatus
{
	bool bValid = false;
	FString Id;
	FString State = TEXT("none");
	FString Error;
	FString MapId;
	int32 Tick = 0;
	int32 Events = 0;
	int32 TrafficCount = 0;
	int32 WalkerCount = 0;
	float SimTime = 0.f;
	float MaxDurationS = 0.f;
	float PlanLengthM = 0.f;
	float SpeedKmh = 0.f;
	float Throttle = 0.f;
	float Brake = 0.f;
	float Steer = 0.f;
	int32 Gear = 0;
	bool bArrived = false;
	FString StopReason;
	FString OutputDir;
	/**
	 * The clock the backend says the session is really running at. The simulator
	 * can drop synchronous mode under a live session (the engine's
	 * carla.SyncCueTimeout, or another client applying settings), and then there
	 * is no fixed delta any more: the panel must stop printing one rather than
	 * keep the value it saw when the session started.
	 */
	bool bSyncMode = false;
	bool bSyncLost = false;
	float FixedDelta = 0.f;
	/**
	 * The rate the backend's tick loop was *observed* running at, in Hz -- counted
	 * from the ticks themselves over a short window, not derived from the step it
	 * asked for. It is not always 1/FixedDelta (a degraded preview keeps the
	 * engine's small step on purpose and only ticks less often), and on a host
	 * that cannot keep up it is far below the target: an independently observed
	 * session stepped 5.4 times a wall second while the backend wanted 20, and
	 * this field used to carry the 20.
	 *
	 * 0 means the backend did not report it (older builds, or before the first
	 * measurement window closed); callers then fall back to 1/FixedDelta.
	 */
	float TickHz = 0.f;
	/**
	 * The rate the backend wants, in Hz. Equal to TickHz when the host keeps up;
	 * printed beside it when it does not, so the chip cannot claim 20 Hz while the
	 * same panel row says "5.4 fps". 0 for older backends.
	 */
	float TargetTickHz = 0.f;
	/**
	 * Is TickHz measured, or is it the target standing in for a measurement the
	 * backend has not finished taking yet? See ETestPlatformTickRate.
	 */
	ETestPlatformTickRate TickRate = ETestPlatformTickRate::Unknown;
	FString SyncLostDetail;

	bool IsRunning() const { return State == TEXT("running") || State == TEXT("paused"); }
	bool IsPaused() const { return State == TEXT("paused"); }
	bool IsPreviewing() const { return State == TEXT("preview") || State == TEXT("preview_loading"); }
	bool IsActive() const { return IsRunning() || IsPreviewing(); }
};

/**
 * Thin client for the Python backend: catalog data + session lifecycle.
 * All callbacks fire on the game thread (UE's HTTP module tick).
 */
class FTestPlatformApi : public TSharedFromThis<FTestPlatformApi>
{
public:
	void LoadCatalog();
	void SelectMap(const FString& MapId);

	/**
	 * GET /health and read carla.connected. The catalog endpoints answer with
	 * the simulator closed, so IsReady() only means "the backend answered" —
	 * this is the one signal that says whether CARLA's RPC server is actually
	 * up. Asynchronous; poll it rather than awaiting it.
	 *
	 * bForce asks the backend to re-probe instead of serving its 5 s cache: an
	 * answer produced while the simulator was blocked (a 30-90 s map load) says
	 * nothing about CARLA now, so the first poll after such a window forces it.
	 */
	void LoadHealth(bool bForce = false);
	/** What the last /health answer said about carla.connected. */
	bool IsCarlaConnected() const { return bCarlaConnected; }
	/** False until a /health answer has been parsed (backend down or starting). */
	bool HasCarlaState() const { return bCarlaKnown; }

	/**
	 * The CARLA RPC endpoint the backend says it is probing (/health ->
	 * carla.host / carla.port). The UI prints this instead of assuming 2000.
	 * False until an answer carrying both fields has been parsed.
	 */
	bool HasCarlaEndpoint() const { return bCarlaEndpointKnown; }
	const FString& CarlaHost() const { return CarlaProbeHost; }
	int32 CarlaPort() const { return CarlaProbePort; }

	/**
	 * Forget what /health last said about carla.connected (the endpoint stays
	 * known). Called while a map load blocks the simulator: a probe that runs
	 * then can only measure the block, so its "connected: false" must not be
	 * shown as 未连接. Answers already in flight when this is called are
	 * discarded instead of being applied afterwards.
	 */
	void InvalidateCarlaState();

	/**
	 * Tick liveness, as last reported by /health -> carla_rpc (see the backend's
	 * carla_bridge.py). A different question from IsCarlaConnected(): that one
	 * says "the RPC endpoint answered", this one says "the world the session
	 * asked to tick is still ticking". A suspended editor cannot answer on its
	 * game thread, so the backend flags `stalled` long before this panel can
	 * repaint -- the panel's own game-thread gap is the witness it has.
	 */
	bool HasTickState() const { return bCarlaTickStateKnown; }
	const FString& TickState() const { return CarlaTickState; }
	bool IsTickStalledNow() const { return bCarlaTickStateKnown && bCarlaTickStalled; }
	/**
	 * The carla session the backend's tick block describes. It is the only
	 * evidence a map load left behind while the game thread was blocked: a
	 * backend-initiated load (a script posting preview_map) cannot be observed by
	 * a poll, because the poll cannot run while the load holds the thread -- but
	 * the *next* answer names a different session, and that is what tells a load
	 * apart from a freeze. Empty when the backend did not report one.
	 */
	bool HasCarlaTickSession() const { return bCarlaTickSessionKnown; }
	const FString& CarlaTickSessionId() const { return CarlaTickSessionIdValue; }
	const FString& CarlaTickSessionState() const { return CarlaTickSessionStateValue; }
	bool HasSecondsSinceLastTick() const { return bHasSecondsSinceLastTick; }
	double SecondsSinceLastTick() const { return LastSecondsSinceLastTick; }
	bool HasExpectedTickPeriod() const { return bHasExpectedTickPeriod; }
	double ExpectedTickPeriod() const { return ExpectedTickPeriodSeconds; }
	bool HasTickStallThreshold() const { return bHasTickStallThreshold; }
	double TickStallThreshold() const { return TickStallThresholdSeconds; }
	const FString& TickStallReason() const { return TickStallReasonText; }

	/**
	 * The retained "it broke" trace: how long the last tick interruption lasted
	 * and when it ended.
	 *
	 * Why the panel keeps it instead of only showing the live state: this panel
	 * is Slate on the game thread, so during the freeze it cannot paint at all.
	 * When the editor comes back, `stalled` is false again and the bar would
	 * look healthy -- exactly the "it looked fine while it was dead" complaint
	 * this exists for. The trace therefore outlives the stall, and
	 * ClearTickInterruption() is the only thing that removes it (a click on the
	 * chip): a timer would erase it while the operator is not looking, and
	 * "clear when the session ends" would erase it at the very moment the run
	 * ends, which is when someone looks at the panel again.
	 *
	 * TickTraceRevision() lets the top bar repaint on change without comparing
	 * the numbers on every tick.
	 */
	bool HasTickInterruption() const { return bTickInterruptionKnown; }
	double TickInterruptionSeconds() const { return TickInterruptionSecondsValue; }
	const FDateTime& TickInterruptionAt() const { return TickInterruptionAtValue; }
	uint64 TickTraceRevision() const { return TickTraceRevisionCounter; }
	/**
	 * A freeze this panel measured end-to-end with FPlatformTime: a complete
	 * measurement of one interruption, so it always replaces the number and
	 * the timestamp the chip shows (the chip reads the most recent break; the
	 * largest since the last clear is kept separately for the tooltip).
	 */
	void RecordTickInterruption(double Seconds);
	/**
	 * A tick-interruption sample reported by the backend (/health ->
	 * carla_rpc.seconds_since_last_tick). That number is a live counter: it
	 * grows during a stall and shrinks on recovery, and the same stall is
	 * sampled repeatedly. It may therefore only *raise* the trace -- a 6 s
	 * sample must never replace a 25 s freeze the panel measured itself.
	 */
	void RecordTickInterruptionFromBackend(double Seconds);
	/** Largest interruption since the last clear (see the chip tooltip). */
	double MaxTickInterruptionSeconds() const { return MaxTickInterruptionSecondsValue; }
	void ClearTickInterruption();

	/**
	 * Monotonic count of completed GET /health requests, successful or not.
	 *
	 * A freeze verdict has to be based on an answer from *after* the gap: the
	 * last answer is stale by definition (it was produced before the freeze),
	 * and only a completed request can say whether run.py is still there once
	 * the game thread runs again. A ConnectionError completing in ~2 s is
	 * exactly the evidence that the backend is gone.
	 */
	uint64 BackendAnswerSerial() const { return BackendAnswerSerialValue; }

	/**
	 * Liveness of the backend process itself, as last reported by GET /health.
	 * IsReady() only means "the catalog was loaded once" and stays true after
	 * the backend dies; this is the signal that follows the process.
	 */
	bool IsBackendResponding() const { return bBackendResponding; }
	/** False until a /health request has completed, so "not running" is not claimed before the first probe. */
	bool HasBackendAnswer() const { return bBackendAnswerKnown; }

	/**
	 * Whether anything is listening on the backend's TCP port, read from the OS
	 * socket table: no request, no socket of our own, and no dependence on the
	 * game thread being responsive while the read happens.
	 *
	 * This is the one fact that separates "the backend process is gone" from
	 * "the backend is slow". A request that has not been answered yet says
	 * nothing either way -- a slow /health and a dead one look identical in
	 * flight -- but a port nobody listens on cannot be answered by anybody, now
	 * or in 12 s. The panel uses it to conclude an outage on the tick it is
	 * seen instead of after the HTTP timeout, and to label the gate
	 * 「后端进程已退出」 instead of the generic 「等待后端应答」.
	 */
	enum class EBackendPortState : uint8
	{
		/** not probed yet, or this platform cannot tell: only the answer decides */
		Unknown,
		/** something is bound to the port: the process is there, it may just be slow */
		Listening,
		/** nothing is bound: no process can answer on that port */
		Closed
	};
	/** Re-read the socket table. Rate limited to twice a second; no network I/O. */
	void RefreshBackendPortState();
	EBackendPortState BackendPortState() const { return BackendPortStateValue; }
	/** True only when the OS positively said "nobody listens on that port". */
	bool IsBackendPortClosed() const
	{
		return BackendPortStateValue == EBackendPortState::Closed;
	}
	/** The port of RootUrl(); 0 until it has been parsed. */
	int32 BackendPort() const { return BackendPortValue; }
	/** True while the five catalog requests of a LoadCatalog() call are still outstanding. */
	bool IsCatalogLoadInFlight() const { return PendingCatalogRequests > 0; }

	/**
	 * Bumped every time a /algorithms answer has been parsed into AlgoCache.
	 *
	 * The panel rebuilds its lists from this rather than from "the catalog was
	 * loaded once": ReloadCatalog() used to clear the built flag, which made the
	 * very next tick rebuild from the *old* cache (the new answer had not arrived
	 * yet), so a schema change on the backend never reached the panel without an
	 * editor restart. A revision the answers themselves advance cannot race that
	 * way.
	 */
	uint64 CatalogRevision() const { return AlgoCatalogRevision; }

	bool IsReady() const { return bReady; }
	const TArray<FMapInfo>& Maps() const { return MapsCache; }
	const TArray<FVehicleInfo>& Vehicles() const { return VehiclesCache; }
	const TArray<FWeatherInfo>& Weather() const { return WeatherCache; }
	/** GET /weather -> custom: the preset id, its name and its knob schema. */
	const FWeatherCustomInfo& WeatherCustom() const { return WeatherCustomCache; }
	/** True once /weather has described at least one custom knob. */
	bool HasWeatherCustom() const { return WeatherCustomCache.Params.Num() > 0; }
	const TArray<FTrafficInfo>& Traffic() const { return TrafficCache; }
	const TArray<FAlgoInfo>& Algorithms() const { return AlgoCache; }

	const FMapInfo* FindMap(const FString& MapId) const;
	const TArray<FMapPreset>& PresetsFor(const FString& MapId) const;
	const FAlgoInfo* SelectedAlgorithm(const FString& AlgoId) const;

	using FStatusCallback = TFunction<void(bool /*bOk*/, const FSessionStatus&, const FString& /*Error*/)>;
	using FSimpleCallback = TFunction<void(bool /*bOk*/, const FString& /*Error*/)>;

	/**
	 * The single resolved backend root URL. -TestPlatformBackend= overrides it;
	 * without the switch it is http://127.0.0.1:8765.
	 */
	static FString RootUrl();

	void CreateSession(const FPlatformSelection& Selection, FStatusCallback Done);
	/** One call: tear down the old session, load this map (live switch). */
	void PreviewMap(const FPlatformSelection& Selection, FStatusCallback Done);
	/** Raw bytes, used for map/vehicle card art (PNG). */
	void FetchBytes(const FString& Path, TFunction<void(bool, const TArray<uint8>&)> Done);
	/** Live control of the running preview: weather and route overlay. */
	void SetWeather(const FString& SessionId, const FString& Preset, FSimpleCallback Done);
	/**
	 * The same call with the custom block: `{"preset":..., "custom":{...}}`.
	 *
	 * Keys/values come straight from the panel's schema-driven sliders, so a new
	 * knob needs no change here either. An empty map posts the preset alone --
	 * the backend then keeps whatever block it already stored, which is what a
	 * named preset wants.
	 */
	void SetWeather(const FString& SessionId, const FString& Preset,
		const TMap<FString, float>& Custom, FSimpleCallback Done);
	/**
	 * Replace the live session's algorithm + parameter block without reloading
	 * anything. The panel's controls can be changed after the map preview has
	 * been posted, and /start builds the agent from the config the backend
	 * holds -- so without this the parameters a user sees are not the ones that
	 * run. Same schema-driven payload as the config (see BuildAlgorithmJson).
	 */
	void SetAlgorithm(const FString& SessionId, const FPlatformSelection& Selection,
		FSimpleCallback Done);
	/** Push ego blueprint & custom paint/lights/doors/physics live during preview. */
	void SetEgo(const FString& SessionId, const FPlatformSelection& Selection,
		FSimpleCallback Done);
	void SetRoute(const FString& SessionId, bool bVisible, bool bApplyVisible,
		const FString& PresetId, FSimpleCallback Done);
	/**
	 * Which renderer paints the route: POST /route/width with only `renderer`
	 * set ("mesh" = the panel's geometry actor, "debug" = the backend's original
	 * world.debug.draw_line overlay). The width fields are untouched.
	 */
	void SetRouteRenderer(const FString& Renderer, FSimpleCallback Done);
	/**
	 * The racing line's width: POST /route/width with only the two racing fields
	 * (`racing_width_m` in metres, `racing_width_mode` = "racing_width" or
	 * "lane_ratio"). Sent as one patch so the number and its meaning cannot
	 * disagree; the hint band's px/ratio fields are untouched.
	 */
	void SetRacingLineWidth(float WidthM, const FString& Mode, FSimpleCallback Done);
	/**
	 * Where the overview camera may draw: POST /route/view_rect with the panel's
	 * free rectangle, normalized 0..1 origin top-left, plus the viewport it was
	 * measured in.
	 *
	 * The backend frames the route inside it. Nothing about the panel changes --
	 * this is a report of the layout that already exists, which is the only way
	 * the backend can know that the bottom 60 % of the configuration screen is
	 * opaque vehicle cards (round 13: the route was drawn correctly and
	 * completely covered).
	 */
	void SetRouteViewRect(const FVector4& Rect, const FVector2D& ViewportPx,
		FSimpleCallback Done);
	/**
	 * The planned route geometry: GET /sessions/{id}/plan.json.
	 *
	 * Callback points are world centimetres (the backend plans in CARLA metres,
	 * and one metre is one hundred world units -- the same scale the follow
	 * camera offsets use). The route hint actor draws exactly this polyline.
	 */
	using FPlanCallback = TFunction<void(bool /*bOk*/,
		const TArray<FVector>& /*PointsCm*/, const FString& /*Error*/)>;
	void FetchPlan(const FString& SessionId, FPlanCallback Done);
	using FEventsCallback = TFunction<void(bool /*bOk*/,
		const TArray<FSessionEventItem>& /*Events*/, const FString& /*Error*/)>;
	void FetchEvents(const FString& SessionId, FEventsCallback Done);
	void PreviewSession(const FString& SessionId, FStatusCallback Done);
	void StartSession(const FString& SessionId, FStatusCallback Done);
	void PauseSession(const FString& SessionId, FStatusCallback Done);
	void ResumeSession(const FString& SessionId, FStatusCallback Done);
	void StopSession(const FString& SessionId, FStatusCallback Done);
	void FetchCurrent(FStatusCallback Done);

	FString LastError;

private:
	void GetJson(const FString& Path, TFunction<void(bool, const TSharedPtr<class FJsonObject>&)> Done);
	void PostJson(const FString& Path, const FString& Body,
		TFunction<void(bool, const TSharedPtr<FJsonObject>&, const FString&)> Done);
	FString BuildConfigJson(const FPlatformSelection& Selection) const;
	/** {"id":..., "params":{...}} straight from the selected algorithm's schema. */
	FString BuildAlgorithmJson(const FPlatformSelection& Selection) const;
	/** {"blueprint":..., "spawn":..., "custom":{...}} for config and live /ego updates. */
	FString BuildEgoJson(const FPlatformSelection& Selection, bool bIncludeSpawn) const;
	static FSessionStatus ParseStatus(const TSharedPtr<class FJsonObject>& Root);

	TArray<FMapInfo> MapsCache;
	TArray<FVehicleInfo> VehiclesCache;
	TArray<FWeatherInfo> WeatherCache;
	FWeatherCustomInfo WeatherCustomCache;
	TArray<FTrafficInfo> TrafficCache;
	TArray<FAlgoInfo> AlgoCache;
	/** Advanced by every parsed /algorithms answer; see CatalogRevision(). */
	uint64 AlgoCatalogRevision = 0;
	TMap<FString, TArray<FMapPreset>> PresetsByMap;
	bool bReady = false;
	/** outcome of the last GET /health: the backend process answered (2xx JSON) */
	bool bBackendResponding = false;
	bool bBackendAnswerKnown = false;
	/** outstanding requests of LoadCatalog(), so the poller cannot pile attempts up */
	int32 PendingCatalogRequests = 0;
	bool bCarlaConnected = false;
	bool bCarlaKnown = false;
	/** carla.host / carla.port from the last /health answer that carried them */
	bool bCarlaEndpointKnown = false;
	FString CarlaProbeHost;
	int32 CarlaProbePort = 0;
	/**
	 * /health -> carla_rpc. bCarlaTickStateKnown requires both tick_state and
	 * stalled: the block itself is absent while the backend has no CARLA
	 * endpoint to report on, and a partial block must not read as "not
	 * stalled". The individual number fields stay optional.
	 */
	bool bCarlaTickStateKnown = false;
	FString CarlaTickState;
	bool bCarlaTickStalled = false;
	/** carla_rpc.session_id / .session_state, see HasCarlaTickSession(). */
	bool bCarlaTickSessionKnown = false;
	FString CarlaTickSessionIdValue;
	FString CarlaTickSessionStateValue;
	bool bHasSecondsSinceLastTick = false;
	double LastSecondsSinceLastTick = 0.0;
	bool bHasExpectedTickPeriod = false;
	double ExpectedTickPeriodSeconds = 0.0;
	bool bHasTickStallThreshold = false;
	double TickStallThresholdSeconds = 0.0;
	FString TickStallReasonText;
	/** last interruption the top bar still shows; see RecordTickInterruption() */
	bool bTickInterruptionKnown = false;
	double TickInterruptionSecondsValue = 0.0;
	/** largest interruption since the last clear; the chip shows the most recent */
	double MaxTickInterruptionSecondsValue = 0.0;
	FDateTime TickInterruptionAtValue;
	uint64 TickTraceRevisionCounter = 0;
	/** bumped by every completed GET /health; see BackendAnswerSerial() */
	uint64 BackendAnswerSerialValue = 0;
	/**
	 * Result of the OS socket-table read (see RefreshBackendPortState) and the
	 * clock of the read that produced it. Unknown on platforms that cannot tell,
	 * which leaves the /health answer as the only evidence there.
	 */
	EBackendPortState BackendPortStateValue = EBackendPortState::Unknown;
	double LastPortProbeAt = 0.0;
	int32 BackendPortValue = 0;
	/**
	 * Bumped by InvalidateCarlaState(). A /health answer captures it when the
	 * request is issued and is dropped on arrival if it no longer matches, so a
	 * probe from before the invalidation cannot resurrect a stale verdict.
	 */
	uint64 HealthEpoch = 0;
};



