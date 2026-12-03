#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "RouteHintActor.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;

/**
 * The route hint: the planned route drawn as real scene geometry instead of
 * `world.debug.draw_line`.
 *
 * One procedural ribbon lies on the road along the route - a thin spine with
 * forward-pointing chevrons on it, which is what makes the direction readable in
 * a still frame. The material is translucent and unlit (no additive blending,
 * which is what made the old debug line glare), and it carries the "pacman" cut
 * as a scalar parameter: everything behind the ego's position along the route
 * fades out, so the geometry is built once per route/width instead of per frame.
 *
 * The actor is a plain scene actor owned by FTestPlatformModule: the module
 * pushes route points (world centimetres), the ego pose, the wanted width and the
 * visible flag every frame, and this class only turns them into geometry and
 * material parameters. Both the overview preview and the chase view use the same
 * actor, so the two views cannot drift apart.
 */
UCLASS()
class TESTPLATFORM_API ARouteHintActor : public AActor
{
	GENERATED_BODY()

public:
	ARouteHintActor();

	/** Replace the route the hint follows. World centimetres, on the road surface. */
	void SetRoute(const TArray<FVector>& InRouteCm);
	/** Drop the route (nothing to draw). */
	void ClearRoute();

	bool HasRoute() const { return RouteCm.Num() >= 2; }
	int32 GetRoutePointCount() const { return RouteCm.Num(); }

	/**
	 * Show/hide the hint. Kept as a component visibility flag rather than
	 * destroying the actor, so a toggle during a run costs nothing and the
	 * route points survive it.
	 */
	void SetHintVisible(bool bVisible);
	bool IsHintVisible() const { return bHintVisible; }
	/** Full band width currently targeted (world cm), for logs and the panel. */
	float GetTargetWidthCm() const { return TargetWidthCm; }
	float GetEgoOffRouteCm() const { return EgoOffRouteCm; }

	/**
	 * Where the ego is now, for the pacman cut: the part of the route behind the
	 * nearest point on it is hidden. bValid false shows the whole route (config
	 * state, or no ego yet).
	 */
	void SetEgoPose(const FVector& InEgoCm, bool bValid);

	/**
	 * Width of the hint at its widest, in world centimetres. The panel works in
	 * screen pixels (so the line stays legible from any camera), and its pixels
	 * are turned into centimetres by the caller because it knows the camera
	 * distance; this only clamps.
	 */
	void SetTargetWidthCm(float InWidthCm);
	void SetLiftCm(float InLiftCm) { LiftCm = InLiftCm; }

	/**
	 * Colour of the band, pushed in by the caller: the panel/API owns it (the
	 * backend carries it beside the width, so the old debug line and this mesh
	 * can share one colour field). Cheap: it only writes a material parameter.
	 */
	void SetHintColor(const FLinearColor& InColor);

	virtual void Tick(float DeltaSeconds) override;

	// ---- appearance ----

	/** Height above the road surface; enough to beat z-fighting, not enough to float. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float LiftCm = 30.f;

	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float MinWidthCm = 60.f;

	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float MaxWidthCm = 1200.f;

	/** Chevron width = hint width; the spine under them is this fraction of it. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float SpineWidthRatio = 0.26f;

	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float MinSpineHalfWidthCm = 10.f;

	/** One chevron every N centimetres along the route. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float ChevronSpacingCm = 900.f;

	/** Tip-to-tail length of one chevron. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float ChevronLengthCm = 320.f;

	/** Thickness of a chevron arm, as a fraction of the hint width. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float ChevronArmRatio = 0.22f;

	/** Material used by the ribbon. Created by Content/TestPlatform/Materials/M_RouteHint. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	// The engine's lit vertex-colour material is the only asset in the tree that
	// both reads the band's vertex colours and renders as a normal mesh. The
	// project materials under Content/TestPlatform/Materials load but come out
	// black because their graphs do not wire vertex colour into emissive yet, and
	// the engine's unlit candidates (M_SimpleUnlitTranslucent,
	// VertexColorViewMode_ColorOnly) ignore vertex colour entirely. Wire
	// M_RouteHint properly and point this at it; until then this stays visible.
	FString MaterialPath = TEXT("/Engine/EngineDebugMaterials/VertexColorMaterial.VertexColorMaterial");
	/** Swap the band material at run time (empty = keep the current one). */
	void SetMaterialPath(const FString& InPath);

	/** Unlit colour of the hint (material parameter "Color"). */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	FLinearColor HintColor = FLinearColor(0.05f, 0.85f, 1.f, 1.f);

	/** Material parameter "Opacity": keeps the band translucent, never additive. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float HintOpacity = 0.55f;

	/** Material parameter "Brightness": unlit emissive multiplier, 1 = just the colour. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float HintBrightness = 1.f;

	/** Unlit colour of the chevrons (material parameter "ChevronColor"). */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	FLinearColor ChevronColor = FLinearColor(0.55f, 1.f, 1.f, 1.f);

	/** Material parameter "CutSoftness": how many tenths of a percent the cut edge fades over. */
	UPROPERTY(EditAnywhere, Category = "Route Hint")
	float CutSoftness = 400.f;

private:
	void EnsureMaterial();
	void RebuildGeometry();
	void UpdateCut();

	float EffectiveWidthCm() const;
	/** World position and unit tangent at an arc length along the polyline. */
	bool SampleAtArcLength(float ArcCm, FVector& OutPosition, FVector& OutDirection) const;
	/** Arc length of the point on the route nearest to InPoint. */
	float ProjectOntoRoute(const FVector& InPoint, float* OutDistanceCm = nullptr) const;

	/** Adds a quad whose winding is fixed up so its normal points along +Z. */
	static void AddQuad(
		const TArray<FVector>& Verts, TArray<int32>& Triangles, int32 A, int32 B, int32 C, int32 D);

	UPROPERTY()
	TObjectPtr<UProceduralMeshComponent> Ribbon;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> RibbonMaterial;

	UPROPERTY()
	FString LoadedMaterialPath;

	TArray<FVector> RouteCm;
	/** Arc length at each route point, in centimetres. */
	TArray<float> ArcLengthCm;
	float TotalLengthCm = 0.f;

	bool bHintVisible = true;
	bool bEgoValid = false;
	FVector EgoCm = FVector::ZeroVector;

	float TargetWidthCm = 180.f;
	float BuiltWidthCm = -1.f;
	bool bGeometryDirty = true;
	/** Cut position along the route, 0..1, as last pushed to the material. */
	float AppliedCut = -1.f;
	float EgoOffRouteCm = -1.f;
	/** Arc length in centimetres the current mesh was built to start at. */
	float BuiltCutCm = -1.f;
	/** Throttles the one-line-per-second diagnostic in Tick(). */
	double LastDiagnosticLogTime = 0.0;
	/** Throttle for the "cut" log line that makes the eaten part checkable. */
	double LastCutLogTime = 0.0;
};
