#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "RacingLineActor.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class USplineComponent;

/**
 * The racing line: one continuous ribbon, drawn with the material family built
 * from the reference project's recipe (/Game/PathLine/M_RacingPathTex and its
 * blue/amber instances).
 *
 * Two ways to give it a route, and they do not overlap:
 *
 *  * the platform drives it -- FTestPlatformModule pushes route points, the ego
 *    pose, the width and the arrow spacing every frame (`SetRoute`), and
 *    `bUsePreviewSpline` is switched off so the pushed route is the authority;
 *  * a human places it in a level and drags `PreviewSpline` (round 8). Then
 *    `bUsePreviewSpline` stays on, the route is sampled off the spline, and
 *    every appearance value below is editable in the Details panel: change a
 *    number, the band rebuilds in the viewport without entering PIE.
 *
 * The geometry is one UProceduralMeshComponent section whose UV.x is arc length
 * in METRES -- the material's own unit for `PathDistance`, `ChevronSpacing` and
 * `FadeLength`. There is no normalisation anywhere in C++, so a 200 m preview
 * spline and a 5 km plan look the same without touching a parameter.
 *
 * The appearance knobs are the round-6 recipe values: writing them from C++ at
 * instance-build time (rather than relying on the material asset's defaults)
 * is what makes them tunable per placed actor.
 *
 * A hand-placed actor has no ego, and the material's trail mask hides everything
 * past `PathDistance` -- so with nothing driven, nothing was drawn. Preview mode
 * with no ego therefore reports the whole route as travelled (see
 * UpdateMaterialProgress): the band is complete and unfaded in the viewport. The
 * runtime path is unaffected: the module sets bUsePreviewSpline false and pushes
 * an ego, so both the mask and the fade behave exactly as before.
 */
UCLASS(BlueprintType, Blueprintable)
class TESTPLATFORM_API ARacingLineActor : public AActor
{
	GENERATED_BODY()

public:
	ARacingLineActor();

	/** Replace the route the line follows. World centimetres, on the road surface.
	 *  Also switches `bUsePreviewSpline` off: a pushed route wins over the spline. */
	void SetRoute(const TArray<FVector>& InRouteCm);
	/** Drop the route (nothing to draw). Also resets the progress to 0. */
	void ClearRoute();

	bool HasRoute() const { return RouteCm.Num() >= 2 && TotalLengthCm > 1.f; }
	int32 GetRoutePointCount() const { return RouteCm.Num(); }
	float GetTotalLengthCm() const { return TotalLengthCm; }
	/** How many stations the ribbon is currently built from (diagnostics). */
	int32 GetStationCount() const { return StationArcCm.Num(); }
	/** How many triangles the ribbon currently holds (diagnostics). */
	int32 GetTriangleCount() const { return BandTriangleCount; }

	/**
	 * Where the ego is now, for `PathDistance`. bValid false leaves the progress
	 * where it is (config screen: the whole line reads as "not started yet").
	 */
	void SetEgoPose(const FVector& InEgoCm, bool bValid);

	/**
	 * A new run starts: the pac-man cut starts again at the beginning of the
	 * route instead of staying where the previous run left it.
	 *
	 * Progress is monotonic *within* a run on purpose (a projection that jumps
	 * backwards on a hairpin must not un-eat the line), so nothing inside the
	 * projection can tell "went backwards" from "this is a fresh run". The
	 * module is the one that sees the session turn into `running`, and calls
	 * this exactly once at that edge.
	 */
	void ResetProgress();
	/** How far along the route the trail cut currently is, in centimetres. */
	float GetProgressCm() const { return ProgressCm; }

	/** Full band width, world centimetres. Geometry is rebuilt when this moves. */
	void SetWidthCm(float InWidthCm);
	float GetWidthCm() const { return WidthCm; }
	/**
	 * Screen-space fallback for the overview, in centimetres (0 = off).
	 *
	 * Geometry is built at max(WidthCm, OverviewFloorCm). WidthCm stays the world
	 * width the operator set -- that is what `racing_width_m` means and what the
	 * geometry log prints as `width N cm` -- while this floor is the module's
	 * "at 676 m the band must stay readable" rule, and the log prints it beside
	 * the width so the two can never be confused. The chase view passes 0.
	 */
	void SetOverviewFloorCm(float InCm) { OverviewFloorCm = FMath::Max(0.f, InCm); }
	float GetOverviewFloorCm() const { return OverviewFloorCm; }
	/** What the ribbon is actually drawn at: the world width or the overview floor. */
	float GetEffectiveWidthCm() const { return FMath::Max(WidthCm, OverviewFloorCm); }

	/**
	 * Show/hide. Component visibility rather than destroying the actor, so a
	 * renderer switch costs nothing and the route survives it.
	 */
	void SetHintVisible(bool bVisible);
	bool IsHintVisible() const { return bHintVisible; }

	/**
	 * One chevron per this many centimetres of route, pushed into the material's
	 * `ChevronSpacing` (metres). The module derives it from the camera (a screen-
	 * pixel floor), because at the map-wide overview a fixed 4 m spacing turns
	 * the chevrons into noise.
	 */
	void SetChevronSpacingCm(float InCm);

	/** Swap the material instance at run time (empty = keep the current one). */
	void SetMaterialPath(const FString& InPath);

	/** 0..1 along the route, as last pushed to the material. */
	float GetProgressRatio() const;
	/** How far the ego currently sits from the route line, in centimetres. */
	float GetEgoOffRouteCm() const { return EgoOffRouteCm; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void BeginPlay() override;
	virtual void OnConstruction(const FTransform& Transform) override;
	/** Editor viewport ticks too: without it the band only appears once you
	 *  press Play, which is exactly what a tuning actor must not require. */
	virtual bool ShouldTickIfViewportsOnly() const override { return true; }

#if WITH_EDITOR
	/** Rebuild on every edit: a width or colour change has to show up while the
	 *  value is being dragged, not on the next Play. */
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

	/** Re-sample `PreviewSpline` into a route and rebuild now. CallInEditor so it
	 *  is a button in the Details panel when the spline was edited elsewhere. */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Racing Line")
	void BuildRouteFromPreviewSpline();

	// ---- route source ----

	/**
	 * The hand-drawn route. Drag its points in the level viewport; the ribbon
	 * follows them. Only read while `bUsePreviewSpline` is true.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Racing Line")
	TObjectPtr<USplineComponent> PreviewSpline;

	/**
	 * Draw from `PreviewSpline` (hand-placed, tunable in the level) instead of
	 * from a route pushed by the platform. SetRoute() turns it off, so the
	 * runtime path is unchanged: the module's route always wins there.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	bool bUsePreviewSpline = true;

	// ---- appearance: everything the material recipe exposes ----

	/** Height above the road surface: enough to beat z-fighting, not to float. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	float LiftCm = 30.f;

	/** Band width, world centimetres. The module overwrites it at run time. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "20.0"))
	float WidthCm = 350.f;
	/** Overview-only screen floor in cm (0 = off); see SetOverviewFloorCm. */
	float OverviewFloorCm = 0.f;

	/** One chevron every this many metres of route (`ChevronSpacing`). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.5"))
	float ChevronSpacingM = 7.0f;

	/** Flat part of the band: opacity floor under the chevrons (`CoreLine`). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CoreLine = 0.35f;

	/** How much of the band width the chevrons occupy, around the centre line. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float ChevronWidthScale = 0.45f;

	/** Soft edge of that chevron window (the texture's border rows are not black). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float ChevronFeather = 0.15f;

	/** Chevron length along the flow, as a fraction of the spacing. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.05", ClampMax = "2.0"))
	float ChevronLengthScale = 0.5f;

	/** Glow gain of the flat part of the band (`BandGlow`). 0.6 is invisible on
	 *  asphalt, 6 washes out; 3.5 is the round-6 value: brighter than the road,
	 *  clearly dimmer than the chevrons. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0"))
	float BandGlow = 3.5f;

	/** Overall emissive multiplier (`Intensity`). This render path tonemaps
	 *  emissive; the visible range starts in the hundreds. 2500 = saturated
	 *  without blowing out to white. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0"))
	float Intensity = 2500.f;

	/** Width of the soft edge where the band meets the road, in UV units. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.001", ClampMax = "0.49"))
	float EdgeSoftness = 0.18f;

	/** How many metres behind the ego the band fades out (the pac-man trail). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.1"))
	float FadeLengthM = 3.5f;

	/** Width of the bright "lead" glow at the head of the trail, in UV units. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LeadGlowWidthM = 0.9f;

	/** Extra brightness at the head of the trail. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0"))
	float LeadGlowBoost = 2.5f;

	/** Texture scroll speed, UV units per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	float ScrollSpeed = 0.55f;

	/** Colour of the band itself. Blue instance values, so the actor's defaults
	 *  draw exactly what the round-6 blue instance drew. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	FLinearColor CoreColor = FLinearColor(0.05f, 0.75f, 1.f, 1.f);

	/** Colour of the outer glow / chevron falloff. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	FLinearColor GlowColor = FLinearColor(0.02f, 0.35f, 1.f, 1.f);

	/** Overall material opacity (`Opacity`). Left at the recipe's 1.0. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Opacity = 1.0f;

	/**
	 * Station spacing, in centimetres. The reference implementation uses 100 cm:
	 * a hairpin sampled coarser than that shows as a polygon, and the whole band
	 * is one draw call, so density is nearly free.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	float StationStepCm = 100.f;

	/**
	 * Smallest spacing the module's screen-pixel arrow LOD is allowed to ask for,
	 * centimetres. The module's floor is 4 m (the reference's number, for the
	 * reference's width); at 350 cm that draws a fat "V" that fills the lane.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	float MinChevronSpacingCm = 700.f;

	/**
	 * Corner handling. Each station offsets sideways along the bisector of its two
	 * legs, shortened by cos(turn/2): the band narrows through a corner instead of
	 * shooting its outer edge past the apex (a true mitre offsets by 1/cos, which
	 * on a 3.5 m band at a right angle lands 1.75 m out -- further than the 1 m
	 * station spacing, so the quad folds). Floor on that shortening; a joint whose
	 * legs are further apart than MaxJointTurnDeg has no usable bisector, so the
	 * ribbon is cut there (two butt ends instead of a strip folded through itself).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0.2", ClampMax = "1.0"))
	float MiterShrinkFloor = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "90.0", ClampMax = "179.0"))
	float MaxJointTurnDeg = 150.f;

	/**
	 * Chaikin corner-cutting passes applied to the centre line before it is
	 * offset sideways. This is what actually removes the fold at junctions: the
	 * plan turns a city corner as a right-angle POLYLINE (radius ~0) while the
	 * band is 1.75 m half-wide, so the inner edge would have to travel 1.75 m
	 * around a corner with no radius and must cross itself -- no miter, clamp or
	 * shrink can remove that, they only shrink the crossing. Smoothing first
	 * gives the corner a radius bigger than the half width, and then the offset
	 * is an ordinary parallel curve. Extra passes are added automatically while
	 * any station still turns harder than a 1.5 x half-width radius allows
	 * (hard stop at 6), so this value is a starting point, not a promise.
	 * Projection (PathDistance) stays on the original polyline.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line", meta = (ClampMin = "0", ClampMax = "6"))
	int32 CornerSmoothingIterations = 3;

	/** Material instance. An instance, not the parent: the instances already
	 *  carry the blue/amber overrides this renderer is specified with; the
	 *  colours above are pushed on top of it.
	 *
	 *  Round 9 measured the blend-mode question and the answer is "not the
	 *  material": the translucent instance and MI_RacingPathTexMasked_Blue were
	 *  swapped on the placed actor in one editor session and both drew nothing,
	 *  with the same actor, geometry and camera. So this stays on the translucent
	 *  instance the runtime uses -- one material for the editor and the game. Keep
	 *  MI_RacingPathTexMasked_* for a future case that actually traces back to
	 *  translucency; do not switch the level over on the strength of a viewport
	 *  screenshot alone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Racing Line")
	FString MaterialPath = TEXT("/Game/PathLine/MI_RacingPathTex_Blue.MI_RacingPathTex_Blue");

	/**
	 * In-game self-screenshot schedule, seconds after the band first draws.
	 * Only used with -PathLineShots on the command line (the reference project's
	 * own switch, see its NOTES.md 6): a capture taken by the engine cannot be
	 * covered by another window or lost to a focus change, which is exactly how
	 * a window grab of a -game process lies. Files land in
	 * Saved/Screenshots/<platform>/.
	 */
	UPROPERTY(EditAnywhere, Category = "Racing Line")
	TArray<float> ShotSeconds = { 3.f, 9.f };

	/** After the scheduled shots, keep capturing this often (seconds). */
	UPROPERTY(EditAnywhere, Category = "Racing Line")
	float ShotIntervalSeconds = 5.f;

	/** Hard cap on self-screenshots, so a long run cannot fill the disk. */
	UPROPERTY(EditAnywhere, Category = "Racing Line")
	int32 MaxShots = 60;

	/**
	 * Log the ego's sideways offset from the band once a second, in the
	 * module-driven path only. "The band sits left of the car" needs a number,
	 * not an opinion: it is either the geometry or the ego not being in the
	 * middle of the lane, and the two need opposite fixes.
	 */
	UPROPERTY(EditAnywhere, Category = "Racing Line")
	bool bLogOffsetProbe = false;

private:
	void RebuildMesh();
	void EnsureMaterial();
	void UpdateMaterialProgress();
	/** Push every edited appearance value into the instance. Called once per
	 *  instance build and again after an edit, so the material never disagrees
	 *  with the Details panel. */
	void PushMaterialParameters();
	/** Arc length table from the current RouteCm; shared by SetRoute and the
	 *  spline path. Resets the progress. */
	void RecomputeArcLengths();
	/** -PathLineShots: the timed self-screenshots, fired from Tick(). */
	void ServiceSelfScreenshots(float DeltaSeconds);
	/** When self-shot #Index is due, seconds after the band first drew. */
	float ShotDueSeconds(int32 Index) const;
	/** Keeps the platform panel out of the self-screenshots (code equivalent of
	 * `TestPlatform.Panel 0`, which cannot be typed into an unattended run). */
	void ServicePanelHidden();
	/** Registers `TestPlatform.Shot` once per process. */
	void RegisterShotCommand();
	/** Arc length of the point on the route nearest to InPoint. */
	float ProjectOntoRoute(const FVector& InPoint, float* OutDistanceCm = nullptr) const;
	/** World position and unit tangent at an arc length along the polyline. */
	bool SampleAtArcLength(float ArcCm, FVector& OutPosition, FVector& OutDirection) const;
	/** The same on the smoothed line the ribbon is actually built from. */
	bool SampleOnDrawRoute(float ArcCm, FVector& OutPosition, FVector& OutDirection) const;
	/** Resample the route on the station grid and corner-cut it (Chaikin). */
	void BuildDrawRoute();

	/** The one continuous ribbon: the whole band, one section, one material slot. */
	UPROPERTY()
	TObjectPtr<UProceduralMeshComponent> Band;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> BandMid;

	UPROPERTY()
	FString LoadedMaterialPath;

	TArray<FVector> RouteCm;
	/** Arc length at each route point, in centimetres. */
	TArray<float> ArcLengthCm;
	/** The smoothed centre line the ribbon is drawn on (round 7b). */
	TArray<FVector> DrawRouteCm;
	TArray<float> DrawArcCm;
	float DrawTotalLengthCm = 0.f;
	int32 DrawSmoothingPasses = 0;
	float DrawSharpestTurnDeg = 0.f;
	/** Arc length of every ribbon station, in centimetres (UV.x / 100). */
	TArray<float> StationArcCm;
	float TotalLengthCm = 0.f;
	int32 BandTriangleCount = 0;

	bool bHintVisible = true;
	bool bEgoValid = false;
	FVector EgoCm = FVector::ZeroVector;

	/** Monotonic progress along the route, centimetres. Reset by SetRoute. */
	float ProgressCm = 0.f;
	float EgoOffRouteCm = -1.f;

	float BuiltWidthCm = -1.f;
	bool bMeshDirty = true;
	/**
	 * Transform the section vertices were baked against. Vertices are component
	 * local (CreateMeshSection multiplies by ComponentToWorld), so moving the
	 * actor invalidates them; Tick rebuilds when this no longer matches.
	 */
	FTransform BuiltComponentTransform = FTransform::Identity;
	/** Last TestPlatform.RacingBisect value the section was built with. */
	int32 AppliedBisectMode = 0;

	/** Last values pushed, so an unchanged frame writes nothing. */
	float AppliedPathDistanceM = -1.f;
	float AppliedChevronSpacingM = -1.f;

	/** Throttles the one-line-per-second diagnostic in Tick(). */
	double LastDiagnosticLogTime = 0.0;

	/** -PathLineShots bookkeeping: armed, started, and how many are still due. */
	bool bShotsEnabled = false;
	bool bShotsStarted = false;
	float ShotsClock = 0.f;
	int32 ShotsTaken = 0;
	double LastPanelHideTime = 0.0;
};
