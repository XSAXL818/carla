#include "RacingLineActor.h"

#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Modules/ModuleManager.h"
#include "ProceduralMeshComponent.h"
#include "UnrealClient.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "TestPlatformLog.h"
#include "TestPlatformModule.h"

// ---------------------------------------------------------------------------
// Editor-viewport bisect switch (TestPlatform.RacingBisect)
//
// The band is drawn in -game and not in the real editor viewport, while every
// readback (sections, material slot, visibility, bounds) is normal. The
// remaining difference is the *data* this actor hands to the procedural mesh,
// so the ladder below reverts one item at a time -- at run time, from the
// console, without a rebuild -- and each step is one screenshot:
//
//   0  as shipped
//   1  constant white vertex colours   (what it already is: the ladder's floor)
//   2  UV.x normalised to 0..1         (instead of metres of arc length)
//   3  tangents constant (1,0,0)
//   4  winding reversed
//   5  no vertex-colour stream at all  (bHasVertexColors = false)
//
// It is a diagnostic, not a feature: default 0 is the shipping path, and the
// actor rebuilds itself when the value changes (see Tick).
// ---------------------------------------------------------------------------
static TAutoConsoleVariable<int32> CVarRacingBisect(
	TEXT("TestPlatform.RacingBisect"),
	0,
	TEXT("racing line editor-viewport bisect: 0 shipped, 1 white vertex colours, ")
	TEXT("2 UV.x 0..1, 3 constant tangent, 4 reversed winding, 5 no vertex colours"),
	ECVF_Cheat);

ARacingLineActor::ARacingLineActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	// One component, one section, one material slot: the whole band is a single
	// continuous mesh. Splitting it (rounds 2-4) restarted the UV on every
	// segment, which is what turned the chevrons into stacked blocks.
	Band = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RacingLineBand"));
	Band->SetMobility(EComponentMobility::Movable);
	Band->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Band->SetGenerateOverlapEvents(false);
	Band->bUseComplexAsSimpleCollision = false;
	// A translucent unlit band still casts a full shadow, and the parts the
	// material hides keep casting it: on the ground that reads as a black
	// stripe, which was mistaken for a broken material once already.
	// See Docs/UE-PLAYBOOK.md, "半透明线条网格默认投阴影".
	Band->SetCastShadow(false);
	// One loose band over a road full of translucent decals: draw it late so it
	// is not occluded by something that is actually behind it.
	Band->SetTranslucentSortPriority(10);
	SetRootComponent(Band);

	// Round 8: the hand-drawn route. A spline component, not a list of numbers,
	// because the point of this round is that a human drags the route in the
	// level viewport and sees the band follow -- and only a spline component
	// gives the editor the handles to drag.
	PreviewSpline = CreateDefaultSubobject<USplineComponent>(TEXT("PreviewSpline"));
	PreviewSpline->SetupAttachment(Band);
	PreviewSpline->SetMobility(EComponentMobility::Movable);
	// Closed loop off: a racing line placed by hand is a run of road, not a ring.
	PreviewSpline->SetClosedLoop(false);
	// Drawn but not hit: the component is an editing aid, not world geometry.
	PreviewSpline->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	SetActorEnableCollision(false);
}

void ARacingLineActor::BeginPlay()
{
	Super::BeginPlay();

	// The reference project's own capture switch. A window grab of a -game
	// process depends on focus, z-order and PrintWindow support; a screenshot
	// taken by the engine at the end of the frame does not, which is what makes
	// it evidence rather than a picture of a window.
	bShotsEnabled = FParse::Param(FCommandLine::Get(), TEXT("PathLineShots"));
	RegisterShotCommand();
	UE_LOG(LogTestPlatform, Log,
		TEXT("racing line: in-game screenshots %s | shots=%d interval=%.1f max=%d"),
		bShotsEnabled
			? *FString::Printf(TEXT("armed (-PathLineShots: %d shots at +%.0f/+%.0f s after the band first draws)"),
				ShotSeconds.Num(),
				ShotSeconds.Num() > 0 ? ShotSeconds[0] : 0.f,
				ShotSeconds.Num() > 1 ? ShotSeconds[1] : 0.f)
			: TEXT("off (pass -PathLineShots, or run TestPlatform.Shot in the console)"),
		ShotSeconds.Num(), ShotIntervalSeconds, MaxShots);
}

void ARacingLineActor::RegisterShotCommand()
{
	// One registration per process: the actor is respawned on every world load,
	// and registering the same console command twice asserts.
	static bool bShotCommandRegistered = false;
	if (bShotCommandRegistered)
	{
		return;
	}
	bShotCommandRegistered = true;
	IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("TestPlatform.Shot"),
		TEXT("Take a high-res screenshot of the running view into Saved/Screenshots."),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			// Same request the timed capture makes; the optional argument is the
			// multiplier the old HighResShot syntax used, and is ignored here.
			FScreenshotRequest::RequestScreenshot(FString(), /*bShowUI=*/false, /*bAddFilenameSuffix=*/true);
		}));
}

void ARacingLineActor::ServiceSelfScreenshots(float DeltaSeconds)
{
	if (!bShotsEnabled || ShotsTaken >= MaxShots || !HasRoute() || Band == nullptr)
	{
		return;
	}
	if (!bShotsStarted)
	{
		bShotsStarted = true;
		ShotsClock = 0.f;
		return;
	}

	ShotsClock += DeltaSeconds;
	if (ShotsClock >= ShotDueSeconds(ShotsTaken))
	{
		// The screenshot request is the engine's own path (the one `Shot` and
		// `HighResShot` end in). `GEngine->Exec("HighResShot 1")` was tried first
		// and fired sixteen times without writing a single file: in -game with a
		// null world it never reaches the game viewport client that handles it.
		FScreenshotRequest::RequestScreenshot(FString(), /*bShowUI=*/false, /*bAddFilenameSuffix=*/true);
		UE_LOG(LogTestPlatform, Log,
			TEXT("racing line: self screenshot %d at %.1f s | path distance %.2f of %.2f m (%.3f) | saved under Saved/Screenshots"),
			ShotsTaken + 1, ShotsClock, AppliedPathDistanceM, TotalLengthCm * 0.01f,
			GetProgressRatio());
		++ShotsTaken;
	}
}

float ARacingLineActor::ShotDueSeconds(int32 Index) const
{
	if (ShotSeconds.IsValidIndex(Index))
	{
		return ShotSeconds[Index];
	}
	// Past the authored schedule the capture keeps going at a steady interval:
	// the interesting moments of an unattended run are not the first ten seconds.
	const float Last = ShotSeconds.Num() > 0 ? ShotSeconds.Last() : 0.f;
	return Last + FMath::Max(1.f, ShotIntervalSeconds) * (Index - ShotSeconds.Num() + 1);
}

void ARacingLineActor::ServicePanelHidden()
{
	// Two conditions, and both matter:
	//
	//  * HasRoute(): the panel is what *drives* the preview load (its map card
	//    POSTs /sessions/preview_map and arms the gate with the map it expects).
	//    Hiding it earlier means the backend loads the world on our request
	//    instead, the gate reads that as "a world change nobody asked the panel
	//    for", and from then on it keeps the whole platform - preview camera,
	//    route hint and this actor - off for the rest of the run.
	//  * bShotsEnabled: only the capture path wants the overlay gone.
	//
	// The panel is a Slate overlay on the game viewport, so it lands in the
	// screenshot along with the band. `TestPlatform.Panel 0` is the operator's
	// way to take it away, but this run is unattended and the -game window is at
	// 0.5 fps (Windows will not give it the foreground), so the armed capture
	// path hides it itself. Re-asserted rather than set once: a session state
	// change restores the panel from ApplyRunLayout.
	if (!bShotsEnabled || !HasRoute())
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - LastPanelHideTime < 0.25)
	{
		return;
	}
	LastPanelHideTime = Now;
	if (FTestPlatformModule* Module = FModuleManager::GetModulePtr<FTestPlatformModule>(TEXT("TestPlatform")))
	{
		if (Module->IsPanelShown())
		{
			Module->HidePanel();
		}
	}
}

// ---------------------------------------------------------------------------
// data in
// ---------------------------------------------------------------------------

void ARacingLineActor::SetRoute(const TArray<FVector>& InRouteCm)
{
	if (RouteCm == InRouteCm)
	{
		return;
	}
	RouteCm = InRouteCm;

	// A pushed route is the platform's authority: the spline is what a human
	// drags in the editor, and the two must never both claim to be the route.
	bUsePreviewSpline = false;
	RecomputeArcLengths();
}

void ARacingLineActor::RecomputeArcLengths()
{
	ArcLengthCm.SetNum(RouteCm.Num());
	TotalLengthCm = 0.f;
	for (int32 Index = 0; Index < RouteCm.Num(); ++Index)
	{
		if (Index > 0)
		{
			TotalLengthCm += (RouteCm[Index] - RouteCm[Index - 1]).Size();
		}
		ArcLengthCm[Index] = TotalLengthCm;
	}

	// A new plan is a new run: the progress starts over instead of staying where
	// the last route left it. (No "went backwards 15 m, restart a lap" rule --
	// the user explicitly does not want one.)
	ProgressCm = 0.f;
	EgoOffRouteCm = -1.f;
	bMeshDirty = true;
	AppliedPathDistanceM = -1.f;
	AppliedChevronSpacingM = -1.f;
}

void ARacingLineActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	// OnConstruction is the only place that runs both when the actor is placed
	// and when it is loaded from a level, so the drawable geometry and the
	// material's values are established here rather than in BeginPlay: a tuning
	// actor has to be visible in the viewport with the game stopped.
	if (bUsePreviewSpline)
	{
		// A freshly *placed* actor has no points yet. Two of them 20 m apart give
		// something to grab; an authored spline is never touched. Only in an
		// editor world: at run time the platform may spawn this class before it
		// has a route, and a self-seeded 20 m stub would draw a band nobody asked
		// for.
		const UWorld* World = GetWorld();
		const bool bEditorWorld = World == nullptr || !World->IsGameWorld();
		if (bEditorWorld && PreviewSpline != nullptr && PreviewSpline->GetNumberOfSplinePoints() < 2)
		{
			PreviewSpline->ClearSplinePoints(false);
			PreviewSpline->AddSplinePoint(FVector::ZeroVector, ESplineCoordinateSpace::Local, false);
			PreviewSpline->AddSplinePoint(FVector(2000.f, 0.f, 0.f), ESplineCoordinateSpace::Local, false);
			PreviewSpline->UpdateSpline();
		}
		BuildRouteFromPreviewSpline();
	}

	RebuildMesh();
	EnsureMaterial();

	// A hand-placed actor has no panel and no run to say whether it worked, and
	// the Log verbosity is not reliably visible in this project, so the one line
	// that answers "is there a band in my level?" is a warning.
	UE_LOG(LogTestPlatform, Warning,
		TEXT("racing line preview: preview spline %d | points %d | route points %d | stations %d | tris %d | band visible %d | width %.0f cm"),
		bUsePreviewSpline ? 1 : 0,
		PreviewSpline != nullptr ? PreviewSpline->GetNumberOfSplinePoints() : -1,
		RouteCm.Num(), StationArcCm.Num(), BandTriangleCount,
		(Band != nullptr && Band->IsVisible()) ? 1 : 0, WidthCm);
}

void ARacingLineActor::BuildRouteFromPreviewSpline()
{
	if (PreviewSpline == nullptr || PreviewSpline->GetNumberOfSplinePoints() < 2)
	{
		RouteCm.Reset();
		RecomputeArcLengths();
		return;
	}

	const float SplineLengthCm = PreviewSpline->GetSplineLength();
	if (SplineLengthCm <= 1.f)
	{
		RouteCm.Reset();
		RecomputeArcLengths();
		return;
	}

	// Sample on the same grid the ribbon uses: the polyline the band is built
	// from is the only thing the rest of the class ever sees, so the spline path
	// and the module path share every line of the geometry code.
	const float StepCm = FMath::Max(10.f, StationStepCm);
	const int32 StepCount = FMath::Max(1, FMath::CeilToInt(SplineLengthCm / StepCm));
	RouteCm.Reset(StepCount + 1);
	for (int32 Index = 0; Index <= StepCount; ++Index)
	{
		const float DistanceCm = FMath::Min(SplineLengthCm * Index / StepCount, SplineLengthCm);
		RouteCm.Add(PreviewSpline->GetLocationAtDistanceAlongSpline(
			DistanceCm, ESplineCoordinateSpace::World));
	}
	RecomputeArcLengths();
}

#if WITH_EDITOR
void ARacingLineActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	// Re-run the construction step by hand: the editor does not rebuild a placed
	// actor when a plain UPROPERTY changes, and "edit a number, see the number"
	// is the whole point of exposing them.
	if (bUsePreviewSpline)
	{
		BuildRouteFromPreviewSpline();
	}
	RebuildMesh();
	if (BandMid != nullptr)
	{
		PushMaterialParameters();
	}
	else
	{
		EnsureMaterial();
	}
}
#endif

void ARacingLineActor::ClearRoute()
{
	RouteCm.Reset();
	ArcLengthCm.Reset();
	StationArcCm.Reset();
	TotalLengthCm = 0.f;
	ProgressCm = 0.f;
	EgoOffRouteCm = -1.f;
	bMeshDirty = true;
	BuiltWidthCm = -1.f;
	BandTriangleCount = 0;
	AppliedPathDistanceM = -1.f;

	if (Band != nullptr)
	{
		Band->ClearAllMeshSections();
		Band->SetVisibility(false);
	}
}

void ARacingLineActor::SetHintVisible(bool bVisible)
{
	bHintVisible = bVisible;
	if (Band != nullptr)
	{
		Band->SetVisibility(bVisible, true);
	}
	SetActorHiddenInGame(!bVisible);
}

void ARacingLineActor::SetEgoPose(const FVector& InEgoCm, bool bValid)
{
	EgoCm = InEgoCm;
	bEgoValid = bValid;
}

void ARacingLineActor::ResetProgress()
{
	const float WasCm = ProgressCm;
	ProgressCm = 0.f;
	EgoOffRouteCm = -1.f;
	AppliedPathDistanceM = -1.f;
	// Push it now, not on the next UpdateMaterialProgress: that function only
	// writes when the value moved by 2 mm, and zero is a real value that must
	// reach the mask before the first frame of the new run is drawn.
	if (BandMid != nullptr)
	{
		BandMid->SetScalarParameterValue(TEXT("PathDistance"), 0.f);
		AppliedPathDistanceM = 0.f;
	}
	UE_LOG(LogTestPlatform, Log,
		TEXT("racing line: new run, progress reset %.1f m -> 0.0 m (path distance 0.00 m)"),
		WasCm * 0.01f);
}

void ARacingLineActor::SetWidthCm(float InWidthCm)
{
	WidthCm = InWidthCm;
}

void ARacingLineActor::SetChevronSpacingCm(float InCm)
{
	// The module derives this from the camera (a screen-pixel floor) and floors
	// it at 4 m -- the reference project's number, chosen for its 150 cm band.
	// A lane-wide band needs the spacing scaled with it or every chevron turns
	// into a fat "V" that fills the lane; see the property comment.
	if (InCm > 1.f)
	{
		// The property is metres (the material's unit); the module speaks
		// centimetres because everything on its side of the wire is world cm.
		ChevronSpacingM = FMath::Max(InCm, MinChevronSpacingCm) * 0.01f;
		AppliedChevronSpacingM = -1.f;
	}
}

void ARacingLineActor::SetMaterialPath(const FString& InPath)
{
	if (InPath.IsEmpty() || InPath == MaterialPath)
	{
		return;
	}
	MaterialPath = InPath;
	// The instance is rebuilt from the path on the next tick, and every
	// material-side value has to be pushed again into the new instance.
	LoadedMaterialPath.Reset();
	AppliedPathDistanceM = -1.f;
	AppliedChevronSpacingM = -1.f;
}

float ARacingLineActor::GetProgressRatio() const
{
	if (!HasRoute())
	{
		return 0.f;
	}
	return FMath::Clamp(ProgressCm / TotalLengthCm, 0.f, 1.f);
}

// ---------------------------------------------------------------------------
// per frame
// ---------------------------------------------------------------------------

void ARacingLineActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// A placed actor can reach its first tick with no route: OnConstruction runs
	// before the spline component's points have been deserialised, so the spline
	// is still empty there and the construction step had nothing to build. Pick
	// the route up here instead of leaving an invisible actor on the map -- this
	// is also what makes the band appear the moment a point is dragged.
	if (bUsePreviewSpline && !HasRoute() && PreviewSpline != nullptr &&
		PreviewSpline->GetNumberOfSplinePoints() >= 2)
	{
		BuildRouteFromPreviewSpline();
	}

	if (!HasRoute())
	{
		return;
	}

	// The bisect switch (see CVarRacingBisect) and a moved actor both invalidate
	// the baked section: the first changes the data handed to the component, the
	// second changes what "component-local" means for vertices already baked.
	const int32 BisectNow = CVarRacingBisect.GetValueOnGameThread();
	if (BisectNow != AppliedBisectMode)
	{
		AppliedBisectMode = BisectNow;
		bMeshDirty = true;
	}
	if (Band != nullptr && !Band->GetComponentTransform().Equals(BuiltComponentTransform))
	{
		bMeshDirty = true;
	}

	// Width is a world measurement here (not a screen width), so a change means
	// new geometry, not just a new material value. 12 cm hysteresis prevents
	// overview zooming/panning from rebuilding the 6-pass smoothed mesh every frame.
	if (bMeshDirty || BuiltWidthCm < 0.f ||
		FMath::Abs(GetEffectiveWidthCm() - BuiltWidthCm) > 12.f)
	{
		RebuildMesh();
	}

	// Cheap when nothing changed (two string compares); it is what makes
	// SetMaterialPath() take effect on the very next frame instead of on the
	// next width change.
	EnsureMaterial();
	UpdateMaterialProgress();

	const double Now = FPlatformTime::Seconds();
	if (bLogOffsetProbe && Now - LastDiagnosticLogTime > 5.0)
	{
		LastDiagnosticLogTime = Now;
		const UMaterialInterface* BandMaterial = Band != nullptr ? Band->GetMaterial(0) : nullptr;
		UE_LOG(LogTestPlatform, Log,
			TEXT("racing line: 1 mesh | %d stations | %d tris | slot0 %s | cast shadow %d | visible %d | ")
			TEXT("width %.0f cm | path distance %.2f of %.2f m (%.3f) | chevrons every %.2f m"),
			StationArcCm.Num(),
			BandTriangleCount,
			BandMaterial != nullptr ? *BandMaterial->GetPathName() : TEXT("none"),
			(Band != nullptr && Band->CastShadow) ? 1 : 0,
			(Band != nullptr && Band->IsVisible()) ? 1 : 0,
			WidthCm, AppliedPathDistanceM, TotalLengthCm * 0.01f, GetProgressRatio(),
			ChevronSpacingM);
	}

	ServiceSelfScreenshots(DeltaSeconds);

	if (bShotsEnabled)
	{
		ServicePanelHidden();
	}
}

void ARacingLineActor::UpdateMaterialProgress()
{
	if (TotalLengthCm <= KINDA_SMALL_NUMBER || BandMid == nullptr)
	{
		return;
	}

	if (bEgoValid)
	{
		float OffRouteCm = 0.f;
		const float AlongCm = ProjectOntoRoute(EgoCm, &OffRouteCm);
		EgoOffRouteCm = OffRouteCm;
		// Monotonic: the mask only ever grows. A projection that jumps backwards
		// (a projection ambiguity on a hairpin, a teleport) must not un-eat the
		// line -- and there is deliberately no lap-restart rule.
		ProgressCm = FMath::Clamp(FMath::Max(ProgressCm, AlongCm), 0.f, TotalLengthCm);

		// Round 7 offset probe. "the band sits left of the car" has two possible
		// causes and they need opposite fixes: the geometry is offset, or the ego
		// is not driving the middle of the lane. So measure instead of guess:
		// same frame, the same projection the material uses, ego world position
		// against the nearest point on the polyline, signed sideways in cm.
		// Once a second, module-driven path only (a hand-placed spline has no
		// ego at all), and off entirely from the Details panel if it is noise.
		static double LastProbeTime = 0.0;
		const double Now = FPlatformTime::Seconds();
		if (bLogOffsetProbe && !bUsePreviewSpline && Now - LastProbeTime > 1.0)
		{
			LastProbeTime = Now;
			FVector Nearest = FVector::ZeroVector;
			FVector NearestDirection = FVector::ForwardVector;
			if (SampleAtArcLength(AlongCm, Nearest, NearestDirection))
			{
				const FVector Right = FVector::CrossProduct(FVector::UpVector, NearestDirection)
					.GetSafeNormal(KINDA_SMALL_NUMBER, FVector::RightVector);
				const float LateralCm =
					static_cast<float>(FVector::DotProduct(EgoCm - Nearest, Right));
				UE_LOG(LogTestPlatform, Log,
					TEXT("racing line probe: ego=(%.1f,%.1f) nearest=(%.1f,%.1f) along=%.2f m ")
					TEXT("| lateral %+.1f cm | off-route %.1f cm | width %.0f cm"),
					EgoCm.X, EgoCm.Y, Nearest.X, Nearest.Y, AlongCm * 0.01f,
					LateralCm, OffRouteCm, WidthCm);
			}
		}
	}

	// UV.x is metres of route, so the one value the material needs is "how many
	// metres the ego has covered". No normalisation, no per-segment remapping:
	// the same numbers mean the same thing on a 500 m plan and a 5 km one.
	//
	// With no ego nothing has been covered, so PathDistance is 0 -- and that is
	// the whole line lit, because the material's trail mask hides everything at
	// or *behind* PathDistance. Rounds 8-11 wrote the route LENGTH here ("a
	// hand-placed band is a tuning preview, show the whole line"), which is the
	// opposite end: at PathDistance = length the mask erases the entire ribbon.
	// That single value is why the band drew in -game (where the module always
	// pushes an ego, so PathDistance = progress) and drew nothing in the editor
	// viewport, while every readback -- sections, material slot, visibility,
	// bounds -- stayed normal. Measured in round 12: same actor, same MID,
	// PathDistance 120 -> no band; PathDistance 0 -> the full band.
	// For a module-driven preview (no ego, bUsePreviewSpline false) this is the
	// same 0, which is what the config screen has always shown.
	const float PathDistanceM = (bUsePreviewSpline && !bEgoValid)
		? 0.f : ProgressCm * 0.01f;
	if (!FMath::IsNearlyEqual(PathDistanceM, AppliedPathDistanceM, 0.002f))
	{
		AppliedPathDistanceM = PathDistanceM;
		BandMid->SetScalarParameterValue(TEXT("PathDistance"), PathDistanceM);
	}

	// Also metres (the material's own unit for this parameter). The module's
	// screen-pixel floor therefore survives as an arrow LOD.
	if (!FMath::IsNearlyEqual(ChevronSpacingM, AppliedChevronSpacingM, 0.01f))
	{
		AppliedChevronSpacingM = ChevronSpacingM;
		BandMid->SetScalarParameterValue(TEXT("ChevronSpacing"), FMath::Max(0.1f, ChevronSpacingM));
	}
}

// ---------------------------------------------------------------------------
// geometry
// ---------------------------------------------------------------------------

bool ARacingLineActor::SampleAtArcLength(float ArcCm, FVector& OutPosition, FVector& OutDirection) const
{
	if (RouteCm.Num() < 2)
	{
		return false;
	}
	const float ClampedArc = FMath::Clamp(ArcCm, 0.f, TotalLengthCm);

	// Linear scan: a plan is a few hundred points, and this runs once per
	// station while building geometry, not per frame per triangle.
	int32 Segment = 1;
	for (; Segment < ArcLengthCm.Num() - 1; ++Segment)
	{
		if (ArcLengthCm[Segment] >= ClampedArc)
		{
			break;
		}
	}

	const int32 Prev = Segment - 1;
	const float SegmentLength = ArcLengthCm[Segment] - ArcLengthCm[Prev];
	const float Alpha = SegmentLength > KINDA_SMALL_NUMBER
		? (ClampedArc - ArcLengthCm[Prev]) / SegmentLength
		: 0.f;
	OutPosition = FMath::Lerp(RouteCm[Prev], RouteCm[Segment], Alpha);
	OutDirection = (RouteCm[Segment] - RouteCm[Prev]).GetSafeNormal();
	return true;
}

float ARacingLineActor::ProjectOntoRoute(const FVector& InPoint, float* OutDistanceCm) const
{
	// Project onto DrawRouteCm / DrawArcCm whenever available so ProgressCm uses
	// the exact same arc-length ruler as the ribbon mesh UV.x (otherwise topology
	// bridge cleanup & smoothing shorten DrawArcCm relative to ArcLengthCm and the
	// pac-man cut eats ahead of the ego vehicle).
	const bool bUseDrawRoute = (DrawRouteCm.Num() >= 2 && DrawArcCm.Num() == DrawRouteCm.Num());
	const TArray<FVector>& Pts = bUseDrawRoute ? DrawRouteCm : RouteCm;
	const TArray<float>& Arcs = bUseDrawRoute ? DrawArcCm : ArcLengthCm;
	const float RefTotalCm = bUseDrawRoute ? DrawTotalLengthCm : TotalLengthCm;

	if (Pts.Num() < 2)
	{
		if (OutDistanceCm != nullptr)
		{
			*OutDistanceCm = -1.f;
		}
		return 0.f;
	}

	// Search a local forward window [ProgressCm - 5 m, ProgressCm + 40 m] first
	// so two-way loops (return leg ~3.5 m across the centre line) cannot jump
	// progress onto the opposite leg on a slight lateral drift. Fall back to the
	// full route only if the ego is more than 15 m away from the local window.
	auto SearchRange = [&Pts, &Arcs, &InPoint](float MinArcCm, float MaxArcCm, bool bUseWindow,
		float& OutBestAlongCm, float& OutBestDistSq)
	{
		OutBestAlongCm = 0.f;
		OutBestDistSq = TNumericLimits<float>::Max();
		for (int32 Index = 1; Index < Pts.Num(); ++Index)
		{
			if (bUseWindow)
			{
				const float SegStart = Arcs[Index - 1];
				const float SegEnd = Arcs[Index];
				if (SegEnd < MinArcCm || SegStart > MaxArcCm)
				{
					continue;
				}
			}
			const FVector& A = Pts[Index - 1];
			const FVector& B = Pts[Index];
			const FVector Segment = B - A;
			const float SegmentLengthSq = Segment.SizeSquared();
			if (SegmentLengthSq <= KINDA_SMALL_NUMBER)
			{
				continue;
			}
			const float Alpha = FMath::Clamp(
				static_cast<float>(FVector::DotProduct(InPoint - A, Segment) / SegmentLengthSq),
				0.f, 1.f);
			const FVector Closest = A + Segment * Alpha;
			const float DistanceSq = static_cast<float>((InPoint - Closest).SizeSquared());
			if (DistanceSq < OutBestDistSq)
			{
				OutBestDistSq = DistanceSq;
				OutBestAlongCm = Arcs[Index - 1] + FMath::Sqrt(SegmentLengthSq) * Alpha;
			}
		}
	};

	float BestAlongCm = 0.f;
	float BestDistanceSq = TNumericLimits<float>::Max();
	const float WindowStartCm = FMath::Max(0.f, ProgressCm - 500.f);
	const float WindowEndCm = ProgressCm + 4000.f;
	SearchRange(WindowStartCm, WindowEndCm, /*bUseWindow=*/true, BestAlongCm, BestDistanceSq);

	if (BestDistanceSq > FMath::Square(1500.f))
	{
		SearchRange(0.f, RefTotalCm, /*bUseWindow=*/false, BestAlongCm, BestDistanceSq);
	}

	if (OutDistanceCm != nullptr)
	{
		*OutDistanceCm = FMath::Sqrt(BestDistanceSq);
	}
	return BestAlongCm;
}

bool ARacingLineActor::SampleOnDrawRoute(float ArcCm, FVector& OutPosition, FVector& OutDirection) const
{
	if (DrawRouteCm.Num() < 2)
	{
		return false;
	}
	const float ClampedArc = FMath::Clamp(ArcCm, 0.f, DrawTotalLengthCm);
	int32 Segment = 1;
	for (; Segment < DrawArcCm.Num() - 1; ++Segment)
	{
		if (DrawArcCm[Segment] >= ClampedArc)
		{
			break;
		}
	}
	const int32 Prev = Segment - 1;
	const float SegmentLength = DrawArcCm[Segment] - DrawArcCm[Prev];
	const float Alpha = SegmentLength > KINDA_SMALL_NUMBER
		? (ClampedArc - DrawArcCm[Prev]) / SegmentLength
		: 0.f;
	OutPosition = FMath::Lerp(DrawRouteCm[Prev], DrawRouteCm[Segment], Alpha);
	OutDirection = (DrawRouteCm[Segment] - DrawRouteCm[Prev]).GetSafeNormal();
	return true;
}

namespace
{
	/** One Chaikin corner-cutting pass: every segment becomes two, the endpoints
	 *  stay put. A polyline's right angle comes out as a short quadratic arc. */
	TArray<FVector> ChaikinOnce(const TArray<FVector>& Line)
	{
		TArray<FVector> Next;
		if (Line.Num() < 3)
		{
			return Line;
		}
		Next.Reserve(Line.Num() * 2);
		Next.Add(Line[0]);
		for (int32 Index = 0; Index + 1 < Line.Num(); ++Index)
		{
			const FVector& A = Line[Index];
			const FVector& B = Line[Index + 1];
			const FVector Q = A * 0.75f + B * 0.25f;
			const FVector R = A * 0.25f + B * 0.75f;
			if ((Q - Next.Last()).SizeSquared() > 0.01f)
			{
				Next.Add(Q);
			}
			if ((R - Next.Last()).SizeSquared() > 0.01f)
			{
				Next.Add(R);
			}
		}
		const FVector Last = Line.Last();
		if ((Last - Next.Last()).SizeSquared() > 0.01f)
		{
			Next.Add(Last);
		}
		return Next;
	}

	/** Sharpest turn between two consecutive StepCm-long chords of Line, degrees.
	 *  This is the number that decides whether a parallel offset can cross
	 *  itself: radius = StepCm / radians(turn), and the band folds when the
	 *  radius is smaller than the half width. */
	float MaxStationTurnDeg(const TArray<FVector>& Line, float StepCm)
	{
		if (Line.Num() < 3)
		{
			return 0.f;
		}
		TArray<FVector> Samples;
		Samples.Add(Line[0]);
		float Carry = 0.f;
		for (int32 Index = 1; Index < Line.Num(); ++Index)
		{
			const FVector& A = Line[Index - 1];
			const FVector& B = Line[Index];
			const float SegLength = static_cast<float>((B - A).Size());
			if (SegLength <= KINDA_SMALL_NUMBER)
			{
				continue;
			}
			float Consumed = 0.f;
			while (Carry + (SegLength - Consumed) >= StepCm)
			{
				Consumed += StepCm - Carry;
				Samples.Add(FMath::Lerp(A, B, Consumed / SegLength));
				Carry = 0.f;
			}
			Carry += SegLength - Consumed;
		}

		float MaxTurn = 0.f;
		for (int32 Index = 1; Index + 1 < Samples.Num(); ++Index)
		{
			const FVector Prev = (Samples[Index] - Samples[Index - 1]).GetSafeNormal();
			const FVector Next = (Samples[Index + 1] - Samples[Index]).GetSafeNormal();
			if (Prev.IsNearlyZero() || Next.IsNearlyZero())
			{
				continue;
			}
			const float Deg = FMath::RadiansToDegrees(FMath::Acos(
				FMath::Clamp(static_cast<float>(FVector::DotProduct(Prev, Next)), -1.f, 1.f)));
			MaxTurn = FMath::Max(MaxTurn, Deg);
		}
		return MaxTurn;
	}
}

void ARacingLineActor::BuildDrawRoute()
{
	DrawRouteCm.Reset();
	DrawArcCm.Reset();
	DrawTotalLengthCm = 0.f;
	DrawSmoothingPasses = 0;
	DrawSharpestTurnDeg = 0.f;

	if (RouteCm.Num() < 2 || TotalLengthCm <= 1.f)
	{
		return;
	}

	// (0) Topological lane-change / switchback bridge cleanup on raw RouteCm
	// *before* resampling. CARLA GlobalRoutePlanner lane-change connectors can
	// jump sideways or slightly backwards by 2..4 m, which causes RebuildMesh()
	// to trigger bCutHere (flat cut ends with flipped chevrons in between).
	TArray<FVector> CleanedRaw;
	CleanedRaw.Reserve(RouteCm.Num());
	CleanedRaw.Add(RouteCm[0]);
	for (int32 RawIdx = 1; RawIdx < RouteCm.Num(); ++RawIdx)
	{
		const FVector& P = RouteCm[RawIdx];
		const float DistToLast = static_cast<float>(FVector::Dist2D(P, CleanedRaw.Last()));
		if (DistToLast < 50.f)
		{
			continue;
		}
		if (CleanedRaw.Num() >= 2)
		{
			const FVector PrevDir = (CleanedRaw.Last() - CleanedRaw[CleanedRaw.Num() - 2]).GetSafeNormal2D();
			const FVector CandDir = (P - CleanedRaw.Last()).GetSafeNormal2D();
			if (!PrevDir.IsNearlyZero() && !CandDir.IsNearlyZero()
				&& FVector::DotProduct(PrevDir, CandDir) < 0.25
				&& DistToLast < 1200.f)
			{
				// Pop back ~5.5 m along CleanedRaw (always keep CleanedRaw[0]).
				float PoppedArc = 0.f;
				while (CleanedRaw.Num() > 1 && PoppedArc < 550.f)
				{
					PoppedArc += static_cast<float>(
						FVector::Dist2D(CleanedRaw.Last(), CleanedRaw[CleanedRaw.Num() - 2]));
					CleanedRaw.Pop();
				}
				// Skip ahead ~5.5 m along RouteCm so the sharp lateral step/reversal
				// becomes a single ~11 m diagonal chord that smooths into a clean S-curve.
				int32 SkipIdx = RawIdx;
				float ForwardArc = 0.f;
				while (SkipIdx + 1 < RouteCm.Num() && ForwardArc < 550.f)
				{
					ForwardArc += static_cast<float>(
						FVector::Dist2D(RouteCm[SkipIdx + 1], RouteCm[SkipIdx]));
					++SkipIdx;
				}
				const FVector& TargetPt = RouteCm[SkipIdx];
				const FVector BridgeDir = (TargetPt - CleanedRaw.Last()).GetSafeNormal2D();
				if (FVector::Dist2D(TargetPt, CleanedRaw.Last()) > 10.f
					&& (CleanedRaw.Num() < 2
						|| FVector::DotProduct(
							(CleanedRaw.Last() - CleanedRaw[CleanedRaw.Num() - 2]).GetSafeNormal2D(),
							BridgeDir) >= -0.25))
				{
					CleanedRaw.Add(TargetPt);
				}
				RawIdx = SkipIdx;
				continue;
			}
		}
		CleanedRaw.Add(P);
	}
	if (FVector::Dist2D(RouteCm.Last(), CleanedRaw.Last()) > 10.f)
	{
		CleanedRaw.Add(RouteCm.Last());
	}

	// (1) resample CleanedRaw uniformly to the station grid.
	const float StepCm = FMath::Max(10.f, StationStepCm);
	TArray<FVector> Current;
	if (CleanedRaw.Num() >= 2)
	{
		TArray<float> RawArc;
		RawArc.SetNum(CleanedRaw.Num());
		float RawTotal = 0.f;
		for (int32 Index = 0; Index < CleanedRaw.Num(); ++Index)
		{
			if (Index > 0)
			{
				RawTotal += static_cast<float>((CleanedRaw[Index] - CleanedRaw[Index - 1]).Size());
			}
			RawArc[Index] = RawTotal;
		}
		if (RawTotal > 1.f)
		{
			const int32 Count = FMath::Max(2, FMath::CeilToInt(RawTotal / StepCm));
			Current.Reserve(Count + 1);
			int32 Seg = 1;
			for (int32 Index = 0; Index <= Count; ++Index)
			{
				const float TargetArc = FMath::Min(Index * StepCm, RawTotal);
				while (Seg < RawArc.Num() - 1 && RawArc[Seg] < TargetArc)
				{
					++Seg;
				}
				const float SegLen = RawArc[Seg] - RawArc[Seg - 1];
				const float Alpha = SegLen > KINDA_SMALL_NUMBER
					? (TargetArc - RawArc[Seg - 1]) / SegLen : 0.f;
				Current.Add(FMath::Lerp(CleanedRaw[Seg - 1], CleanedRaw[Seg], Alpha));
			}
		}
	}
	if (Current.Num() < 3)
	{
		DrawRouteCm = Current;
	}
	else
	{
		// (1.5) 6-pass binomial Gaussian smoothing (0.25 / 0.5 / 0.25) with fixed
		// endpoints, followed by uniform resampling onto StepCm.
		for (int32 SmoothPass = 0; SmoothPass < 6; ++SmoothPass)
		{
			TArray<FVector> NextPts;
			NextPts.SetNum(Current.Num());
			NextPts[0] = Current[0];
			NextPts.Last() = Current.Last();
			for (int32 Index = 1; Index + 1 < Current.Num(); ++Index)
			{
				NextPts[Index] = Current[Index - 1] * 0.25f
					+ Current[Index] * 0.5f
					+ Current[Index + 1] * 0.25f;
			}
			Current = MoveTemp(NextPts);
		}
		{
			TArray<float> SmoothArc;
			SmoothArc.SetNum(Current.Num());
			float SmoothTotal = 0.f;
			for (int32 Index = 0; Index < Current.Num(); ++Index)
			{
				if (Index > 0)
				{
					SmoothTotal += static_cast<float>((Current[Index] - Current[Index - 1]).Size());
				}
				SmoothArc[Index] = SmoothTotal;
			}
			if (SmoothTotal > 1.f)
			{
				const int32 ResampCount = FMath::Max(2, FMath::CeilToInt(SmoothTotal / StepCm));
				TArray<FVector> Resampled;
				Resampled.Reserve(ResampCount + 1);
				int32 Seg = 1;
				for (int32 Index = 0; Index <= ResampCount; ++Index)
				{
					const float TargetArc = FMath::Min(Index * StepCm, SmoothTotal);
					while (Seg < SmoothArc.Num() - 1 && SmoothArc[Seg] < TargetArc)
					{
						++Seg;
					}
					const float SegLen = SmoothArc[Seg] - SmoothArc[Seg - 1];
					const float Alpha = SegLen > KINDA_SMALL_NUMBER
						? (TargetArc - SmoothArc[Seg - 1]) / SegLen : 0.f;
					Resampled.Add(FMath::Lerp(Current[Seg - 1], Current[Seg], Alpha));
				}
				Current = MoveTemp(Resampled);
			}
		}

		// (2) corner cutting, then keep cutting while any station still turns
		// harder than a radius of 1.15 x width allows so wide bands never fold.
		const int32 Requested = FMath::Clamp(CornerSmoothingIterations, 0, 6);
		const float TargetRadiusCm = FMath::Max(250.f, WidthCm * 1.15f);
		const float TargetTurnDeg = FMath::Clamp(
			FMath::RadiansToDegrees(StepCm / TargetRadiusCm), 4.f, 45.f);

		int32 Passes = 0;
		while (Passes < Requested)
		{
			Current = ChaikinOnce(Current);
			++Passes;
		}
		for (int32 Guard = 0; Guard < 4; ++Guard)
		{
			if (MaxStationTurnDeg(Current, StepCm) <= TargetTurnDeg)
			{
				break;
			}
			Current = ChaikinOnce(Current);
			++Passes;
		}
		DrawSmoothingPasses = Passes;
		DrawSharpestTurnDeg = MaxStationTurnDeg(Current, StepCm);
		DrawRouteCm = Current;
	}

	DrawArcCm.SetNum(DrawRouteCm.Num());
	float Sum = 0.f;
	for (int32 Index = 0; Index < DrawRouteCm.Num(); ++Index)
	{
		if (Index > 0)
		{
			Sum += static_cast<float>((DrawRouteCm[Index] - DrawRouteCm[Index - 1]).Size());
		}
		DrawArcCm[Index] = Sum;
	}
	DrawTotalLengthCm = Sum;
}

namespace
{
	/** One continuous run of the ribbon: a strip no joint has cut. */
	struct FRacingBandSection
	{
		TArray<FVector> Vertices;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FLinearColor> Colours;
		TArray<FProcMeshTangent> Tangents;
		TArray<int32> Triangles;
	};

	/** One station: a centre on the route and the two side offsets built from it. */
	struct FRacingBandStation
	{
		float ArcCm = 0.f;
		FVector Centre = FVector::ZeroVector;
		FVector Direction = FVector::ForwardVector;
		FVector Right = FVector::RightVector;
		/** Right * halfwidth, mitred; replaced per station below. */
		FVector Offset = FVector::ZeroVector;
	};
}

void ARacingLineActor::RebuildMesh()
{
	bMeshDirty = false;
	BuiltWidthCm = GetEffectiveWidthCm();

	if (Band == nullptr)
	{
		return;
	}

	if (!HasRoute() || GetEffectiveWidthCm() <= 1.f)
	{
		ClearRoute();
		return;
	}

	// Round 7. Still one procedural mesh with absolute UVs (UV.x = metres of
	// arc), but the sideways offset is no longer "half width, perpendicular to
	// whichever segment this station happens to land on". That is what folded
	// the band at junctions: the station before a 90 degree corner took the
	// incoming normal, the station after took the outgoing one, and the quad
	// bridging them was a twisted plank -- the triangle crossing that reads as a
	// fold / a band doubling back.
	//
	// Each station now offsets along the *bisector* of its two legs:
	//
	//     offset = normalise(right_in + right_out) * halfwidth * cos(turn / 2)
	//
	// Two properties matter more than the corner looking "exact":
	//
	//  * no offset vertex ever lies further from the centre line than half the
	//    band, and none of them steps backwards along the route. A true mitre
	//    (halfwidth / cos) does both -- on a 3.5 m band at a right angle the
	//    outside vertex lands 1.75 m past the apex, which is further than the
	//    1 m station spacing, so the quad *still* folds. That is the trap this
	//    round falls into if it just adds 1/cos.
	//  * the price is that the band narrows by cos(turn / 2) at the joint
	//    (247 cm instead of 350 at a right angle) and gets it back one station
	//    later. That is the "shrink by cos" option, and it is the only offset
	//    that cannot cross itself whatever the corner.
	//
	// A joint with its legs further apart than MaxJointTurnDeg has no usable
	// bisector at all -- the two runs of band lie on top of each other there --
	// so the ribbon is cut and a new section starts: two butt ends instead of
	// one strip folded back through itself.
	const float ShrinkFloor = FMath::Clamp(MiterShrinkFloor, 0.2f, 1.f);
	const float CutTurnDeg = FMath::Clamp(MaxJointTurnDeg, 90.f, 179.f);
	const float CutTurnCos = FMath::Cos(FMath::DegreesToRadians(CutTurnDeg));

	// Two stations closer than this are one station: a 100 cm grid can land 3 cm
	// from a route corner, and keeping both would leave a sliver quad.
	constexpr float MinStationGapCm = 10.f;

	const FVector Up = FVector::UpVector;
	const float HalfWidthCm = GetEffectiveWidthCm() * 0.5f;

	// CreateMeshSection_* takes COMPONENT-LOCAL vertices and multiplies them by
	// ComponentToWorld. RouteCm is world (the preview spline is sampled in world
	// space, the module's plan is world), so it has to be converted once here:
	// handing world vertices to the section applies the actor's transform twice,
	// which is why an actor placed at z≈90 cm had its bounds pushed to z 180..390.
	// Converted at emit time and rebuilt when the transform moves (see Tick), so
	// dragging the actor in the level keeps the band under the spline.
	const FTransform WorldToLocal = Band->GetComponentTransform().Inverse();
	const int32 Bisect = CVarRacingBisect.GetValueOnGameThread();

	auto MakeStation = [this, &Up, HalfWidthCm](float ArcCm, FRacingBandStation& OutStation) -> bool
	{
		FVector Centre = FVector::ZeroVector;
		FVector Direction = FVector::ForwardVector;
		if (!SampleOnDrawRoute(ArcCm, Centre, Direction))
		{
			return false;
		}
		OutStation.ArcCm = ArcCm;
		OutStation.Centre = Centre + Up * LiftCm;
		OutStation.Direction = Direction.GetSafeNormal(KINDA_SMALL_NUMBER, FVector::ForwardVector);
		// Cross(up, forward) is +Y when forward is +X: the band's right-hand edge.
		OutStation.Right = FVector::CrossProduct(Up, OutStation.Direction)
			.GetSafeNormal(KINDA_SMALL_NUMBER, FVector::RightVector);
		OutStation.Offset = OutStation.Right * HalfWidthCm;
		return true;
	};

	// ---- the centre line that is actually drawn ------------------------------
	// Round 7b, and this is the point the miter variants all missed: a city
	// junction in the plan is a right-angle POLYLINE, i.e. a corner of radius
	// ~0, while the band's half-width is 1.75 m. The inner offset edge then has
	// to travel 1.75 m around a corner that has no radius, so it must cross
	// itself; no miter, shrink or clamp can fix that -- they only make the
	// crossing smaller. The line is smoothed BEFORE any offsetting, so every
	// corner has a radius bigger than the half width and the offset is a plain
	// parallel curve. Projection (`CarProgress`) stays on the original polyline;
	// only the drawing uses the smoothed one, and the two lengths agree to well
	// under a percent on a 540 m plan.
	BuildDrawRoute();

	// ---- stations: a uniform grid on the smoothed line ----------------------
	const int32 StepCount = FMath::Max(
		1, FMath::CeilToInt(DrawTotalLengthCm / FMath::Max(10.f, StationStepCm)));
	const float StepCm = DrawTotalLengthCm / StepCount;

	TArray<FRacingBandStation> Stations;
	Stations.Reserve(StepCount + 1);
	for (int32 Index = 0; Index <= StepCount; ++Index)
	{
		const float ArcCm = FMath::Min(Index * StepCm, DrawTotalLengthCm);
		if (!Stations.IsEmpty() && ArcCm - Stations.Last().ArcCm < MinStationGapCm)
		{
			continue;
		}
		FRacingBandStation Station;
		if (!MakeStation(ArcCm, Station))
		{
			return;
		}
		Stations.Add(Station);
	}
	if (Stations.Num() < 2)
	{
		return;
	}

	// ---- mitred offsets ------------------------------------------------------
	// Station.Right is the normal of the segment *ending* at the station, so a
	// station sitting exactly on a corner carries the incoming leg's normal and
	// the next station carries the outgoing leg's. The joint therefore belongs to
	// the earlier station of the pair -- which is where the corner station is.
	TArray<bool> bCutHere;
	bCutHere.Init(false, Stations.Num());
	int32 ShrunkJoints = 0;
	int32 CutJoints = 0;
	for (int32 Index = 0; Index < Stations.Num(); ++Index)
	{
		FRacingBandStation& Station = Stations[Index];
		const FVector RightIn = Station.Right;
		const FVector RightOut =
			Index + 1 < Stations.Num() ? Stations[Index + 1].Right : Station.Right;

		const float TurnCos = static_cast<float>(FVector::DotProduct(RightIn, RightOut));
		if (Index > 0 && Index + 1 < Stations.Num() && TurnCos < CutTurnCos)
		{
			bCutHere[Index] = true;
			++CutJoints;
			// Both ends are square: the incoming run keeps RightIn, the new one
			// starts on RightOut. Cutting is the only honest option once the two
			// legs face away from each other -- a mitred strip would run back
			// through itself.
			continue;
		}

		const FVector MiterDir = (RightIn + RightOut)
			.GetSafeNormal(KINDA_SMALL_NUMBER, RightOut);
		const float CosHalf = static_cast<float>(FVector::DotProduct(MiterDir, RightIn));
		const float Shrink = FMath::Max(CosHalf, ShrinkFloor);
		Station.Offset = MiterDir * (HalfWidthCm * Shrink);
		if (CosHalf < 1.f)
		{
			++ShrunkJoints;
		}
	}

	// ---- vertices and triangles ----------------------------------------------
	TArray<FRacingBandSection> Sections;
	Sections.AddDefaulted();
	StationArcCm.Reset();

	int32 PrevBase = INDEX_NONE;
	auto EmitStation = [&Sections, &Up, &WorldToLocal, Bisect, this](
		const FVector& Centre, const FVector& Offset,
		float ArcCm, const FVector& Direction, int32& InOutPrevBase) -> void
	{
		FRacingBandSection& Section = Sections.Last();
		const int32 Base = Section.Vertices.Num();
		// UV.x is metres of arc length -- the one ruler the material reads.
		const float U = (Bisect == 2)
			? (TotalLengthCm > KINDA_SMALL_NUMBER ? ArcCm / TotalLengthCm : 0.f)
			: ArcCm * 0.01f;
		// Component-local, once (see WorldToLocal above). Direction is a
		// direction, so it goes through the rotation only.
		const FVector LeftLocal = WorldToLocal.TransformPosition(Centre - Offset);
		const FVector RightLocal = WorldToLocal.TransformPosition(Centre + Offset);
		const FVector UpLocal = WorldToLocal.TransformVectorNoScale(Up);
		const FVector DirLocal = WorldToLocal.TransformVectorNoScale(Direction);
		const FProcMeshTangent Tangent = (Bisect == 3)
			? FProcMeshTangent(1.f, 0.f, false)
			: FProcMeshTangent(DirLocal.X, DirLocal.Y, false);
		Section.Vertices.Add(LeftLocal);
		Section.Normals.Add(UpLocal);
		Section.UVs.Add(FVector2D(U, 0.f));
		Section.Colours.Add(FLinearColor::White);
		Section.Tangents.Add(Tangent);
		Section.Vertices.Add(RightLocal);
		Section.Normals.Add(UpLocal);
		Section.UVs.Add(FVector2D(U, 1.f));
		Section.Colours.Add(FLinearColor::White);
		Section.Tangents.Add(Tangent);

		if (InOutPrevBase != INDEX_NONE)
		{
			if (Bisect == 4)
			{
				// Reversed winding: the same two triangles wound the other way.
				Section.Triangles.Add(InOutPrevBase + 0);
				Section.Triangles.Add(InOutPrevBase + 1);
				Section.Triangles.Add(Base + 0);
				Section.Triangles.Add(InOutPrevBase + 1);
				Section.Triangles.Add(Base + 1);
				Section.Triangles.Add(Base + 0);
			}
			else
			{
				// Wound (0,2,1) / (1,2,3) against the reference implementation: the
				// face points down, the material is two-sided.
				Section.Triangles.Add(InOutPrevBase + 0);
				Section.Triangles.Add(Base + 0);
				Section.Triangles.Add(InOutPrevBase + 1);
				Section.Triangles.Add(InOutPrevBase + 1);
				Section.Triangles.Add(Base + 0);
				Section.Triangles.Add(Base + 1);
			}
		}
		InOutPrevBase = Base;
	};

	for (int32 Index = 0; Index < Stations.Num(); ++Index)
	{
		const FRacingBandStation& Station = Stations[Index];
		StationArcCm.Add(Station.ArcCm);

		if (bCutHere[Index])
		{
			const FVector PreviousDirection =
				Index > 0 ? Stations[Index - 1].Direction : Station.Direction;
			EmitStation(Station.Centre, Station.Right * HalfWidthCm, Station.ArcCm,
				PreviousDirection, PrevBase);
			Sections.AddDefaulted();
			PrevBase = INDEX_NONE;
			EmitStation(Station.Centre, Stations[Index + 1].Right * HalfWidthCm,
				Station.ArcCm, Stations[Index + 1].Direction, PrevBase);
			continue;
		}

		EmitStation(Station.Centre, Station.Offset, Station.ArcCm, Station.Direction, PrevBase);
	}

	// ---- one mesh section per run -------------------------------------------
	Sections.RemoveAll([](const FRacingBandSection& Section)
	{
		return Section.Triangles.Num() == 0;
	});

	Band->ClearAllMeshSections();
	int32 VertexTotal = 0;
	int32 TriangleTotal = 0;
	int32 FirstUvIndex = INDEX_NONE;
	int32 LastUvIndex = INDEX_NONE;
	for (int32 Index = 0; Index < Sections.Num(); ++Index)
	{
		FRacingBandSection& Section = Sections[Index];
		if (Bisect == 5)
		{
			// No vertex-colour stream at all: the section is built exactly as it
			// was, minus the per-vertex colours.
			Section.Colours.Reset();
		}
		Band->CreateMeshSection_LinearColor(Index, Section.Vertices, Section.Triangles,
			Section.Normals, Section.UVs, Section.Colours, Section.Tangents,
			/*bCreateCollision=*/false);
		VertexTotal += Section.Vertices.Num();
		TriangleTotal += Section.Triangles.Num() / 3;
		if (FirstUvIndex == INDEX_NONE && Section.UVs.Num() > 0)
		{
			FirstUvIndex = Index;
		}
		LastUvIndex = Section.UVs.Num() > 0 ? Index : LastUvIndex;
	}
	BandTriangleCount = TriangleTotal;
	Band->SetVisibility(bHintVisible, true);
	// Which transform the vertices were baked against; Tick rebuilds when the
	// actor moves, so the band stays under the spline it was sampled from.
	BuiltComponentTransform = Band->GetComponentTransform();

	// A rebuilt section is a new section: the instance has to go back on (every
	// section, see EnsureMaterial), and every parameter has to be pushed again.
	LoadedMaterialPath.Reset();
	AppliedPathDistanceM = -1.f;
	AppliedChevronSpacingM = -1.f;

	const FVector2D FirstUv = FirstUvIndex != INDEX_NONE
		? Sections[FirstUvIndex].UVs[0] : FVector2D::ZeroVector;
	const FVector2D LastUv = LastUvIndex != INDEX_NONE
		? Sections[LastUvIndex].UVs.Last() : FVector2D::ZeroVector;

	UE_LOG(LogTestPlatform, Warning,
		TEXT("racing line geometry: %d stations | %d verts | %d tris | step %.1f cm | width %.0f cm | ")
		TEXT("uv[0]=(%.3f,%.2f) uv[last]=(%.3f,%.2f) | arc %.1f m | %d sections | ")
		TEXT("%d joints shrunk | %d cut joints | min shrink %.2f | cut over %.0f deg | ")
		TEXT("smoothing %d passes | drawn %.1f m | sharpest station turn %.1f deg (radius %.1f m) | ")
		TEXT("local space %s | bisect %d | overview floor %.0f cm"),
		StationArcCm.Num(), VertexTotal, BandTriangleCount, StepCm, WidthCm,
		FirstUv.X, FirstUv.Y, LastUv.X, LastUv.Y, TotalLengthCm * 0.01f,
		Sections.Num(), ShrunkJoints, CutJoints, ShrinkFloor, CutTurnDeg,
		DrawSmoothingPasses, DrawTotalLengthCm * 0.01f, DrawSharpestTurnDeg,
		DrawSharpestTurnDeg > KINDA_SMALL_NUMBER
			? StepCm / FMath::DegreesToRadians(DrawSharpestTurnDeg) * 0.01f
			: 0.f,
		Band->GetComponentTransform().GetLocation().IsNearlyZero() ? TEXT("identity-actor")
			: TEXT("component-inverse"),
		Bisect, OverviewFloorCm);
}

// ---------------------------------------------------------------------------
// material
// ---------------------------------------------------------------------------

void ARacingLineActor::EnsureMaterial()
{
	if (Band == nullptr)
	{
		return;
	}
	if (!LoadedMaterialPath.IsEmpty() && LoadedMaterialPath == MaterialPath && BandMid != nullptr)
	{
		return;
	}
	if (!HasRoute())
	{
		return;
	}

	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *MaterialPath);
	if (Base == nullptr)
	{
		// Falling back is better than drawing nothing, but it has to be loud: a
		// silently missing instance reads on screen as "the racing line renderer
		// does not work".
		UE_LOG(LogTestPlatform, Warning,
			TEXT("racing line: material %s not found; falling back to /Game/PathLine/Materials/M_RacingPathTex"),
			*MaterialPath);
		Base = LoadObject<UMaterialInterface>(
			nullptr, TEXT("/Game/PathLine/Materials/M_RacingPathTex.M_RacingPathTex"));
	}
	if (Base == nullptr)
	{
		UE_LOG(LogTestPlatform, Error,
			TEXT("racing line: no usable material (tried %s and /Game/PathLine/Materials/M_RacingPathTex); the line will not draw"),
			*MaterialPath);
		return;
	}

	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
	if (Mid == nullptr)
	{
		UE_LOG(LogTestPlatform, Error, TEXT("racing line: could not create a dynamic instance of %s"),
			*Base->GetPathName());
		return;
	}
	BandMid = Mid;
	// Every section, not just slot 0: a ribbon cut at a hairpin is several
	// sections, and an unassigned one draws with the component's default
	// material (an opaque black band).
	for (int32 Section = 0; Section < Band->GetNumSections(); ++Section)
	{
		Band->SetMaterial(Section, BandMid);
	}

	LoadedMaterialPath = MaterialPath;
	// Every route-dependent value is pushed by UpdateMaterialProgress(); every
	// appearance value comes from the properties above. Both are written now so
	// the very first frame after a build already looks right.
	AppliedPathDistanceM = -1.f;
	AppliedChevronSpacingM = -1.f;
	PushMaterialParameters();

	// Read back what the instance really holds. A MID that silently lost the
	// instance's colour override draws a black band that looks exactly like a
	// broken graph, and the only place that can be seen from is here.
	FLinearColor StoredCore = FLinearColor::Black;
	float StoredIntensity = 0.f;
	float StoredFade = 0.f;
	BandMid->GetVectorParameterValue(FMaterialParameterInfo(TEXT("CoreColor")), StoredCore, false);
	BandMid->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Intensity")), StoredIntensity, false);
	BandMid->GetScalarParameterValue(FMaterialParameterInfo(TEXT("FadeLength")), StoredFade, false);
	const UMaterialInterface* ParentMaterial = BandMid->GetMaterial();
	UE_LOG(LogTestPlatform, Log,
		TEXT("racing line: material %s -> MID base %s | CoreColor (%s) | Intensity %.0f | FadeLength %.2f m"),
		*MaterialPath,
		ParentMaterial != nullptr ? *ParentMaterial->GetPathName() : TEXT("none"),
		*StoredCore.ToString(), StoredIntensity, StoredFade);
}

void ARacingLineActor::PushMaterialParameters()
{
	if (BandMid == nullptr)
	{
		return;
	}

	// PathDistance is the ego's progress and ChevronSpacing the arrow density;
	// both are runtime measurements, so they are kept on the members the ticks
	// write to. Everything else is a value a human can edit.
	// Same rule as UpdateMaterialProgress: a hand-placed band with no ego has
	// covered nothing, so PathDistance is 0 and the trail mask leaves the whole
	// line lit. (The route length was written here until round 12; the mask hides
	// everything at or behind PathDistance, so that erased the band entirely.)
	const float PathDistanceM = (bUsePreviewSpline && !bEgoValid)
		? 0.f
		: (AppliedPathDistanceM >= 0.f ? AppliedPathDistanceM : ProgressCm * 0.01f);
	BandMid->SetScalarParameterValue(TEXT("PathDistance"), PathDistanceM);
	BandMid->SetScalarParameterValue(TEXT("ChevronSpacing"), FMath::Max(0.1f, ChevronSpacingM));
	BandMid->SetScalarParameterValue(TEXT("CoreLine"), CoreLine);
	BandMid->SetScalarParameterValue(TEXT("ChevronWidthScale"), ChevronWidthScale);
	BandMid->SetScalarParameterValue(TEXT("ChevronFeather"), ChevronFeather);
	BandMid->SetScalarParameterValue(TEXT("ChevronLengthScale"), ChevronLengthScale);
	BandMid->SetScalarParameterValue(TEXT("BandGlow"), BandGlow);
	BandMid->SetScalarParameterValue(TEXT("Intensity"), Intensity);
	BandMid->SetScalarParameterValue(TEXT("EdgeSoftness"), EdgeSoftness);
	BandMid->SetScalarParameterValue(TEXT("FadeLength"), FadeLengthM);
	BandMid->SetScalarParameterValue(TEXT("LeadGlowWidth"), LeadGlowWidthM);
	BandMid->SetScalarParameterValue(TEXT("LeadGlowBoost"), LeadGlowBoost);
	BandMid->SetScalarParameterValue(TEXT("ScrollSpeed"), ScrollSpeed);
	BandMid->SetScalarParameterValue(TEXT("Opacity"), Opacity);
	BandMid->SetVectorParameterValue(TEXT("CoreColor"), CoreColor);
	BandMid->SetVectorParameterValue(TEXT("GlowColor"), GlowColor);

	AppliedPathDistanceM = PathDistanceM;
	AppliedChevronSpacingM = FMath::Max(0.1f, ChevronSpacingM);
}




