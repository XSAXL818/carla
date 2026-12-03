#include "RouteHintActor.h"

#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "TestPlatformLog.h"

ARouteHintActor::ARouteHintActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	SetRootComponent(Root);

	Ribbon = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RouteRibbon"));
	Ribbon->SetupAttachment(Root);
	Ribbon->SetMobility(EComponentMobility::Movable);
	Ribbon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Ribbon->SetGenerateOverlapEvents(false);
	Ribbon->SetCastShadow(false);
	Ribbon->bUseAsyncCooking = false;

	// A route hint is decoration: nothing collides with it and nothing walks on
	// it. Keeping it out of the collision/navigation systems is also what makes
	// a per-route mesh rebuild cheap.
	SetActorEnableCollision(false);
}

// ---------------------------------------------------------------------------
// data in
// ---------------------------------------------------------------------------

void ARouteHintActor::SetRoute(const TArray<FVector>& InRouteCm)
{
	if (RouteCm == InRouteCm)
	{
		return;
	}
	RouteCm = InRouteCm;
	bGeometryDirty = true;

	// Arc lengths are needed before the next tick's projection (the cut), so they
	// are computed here rather than only inside RebuildGeometry.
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
	AppliedCut = -1.f; // re-push the cut for the new geometry
}

void ARouteHintActor::ClearRoute()
{
	RouteCm.Reset();
	ArcLengthCm.Reset();
	TotalLengthCm = 0.f;
	bGeometryDirty = true;
	if (Ribbon != nullptr)
	{
		Ribbon->ClearAllMeshSections();
	}
	BuiltWidthCm = -1.f;
}

void ARouteHintActor::SetHintVisible(bool bVisible)
{
	bHintVisible = bVisible;
	if (Ribbon != nullptr)
	{
		Ribbon->SetVisibility(bVisible, true);
	}
	SetActorHiddenInGame(!bVisible);
}

void ARouteHintActor::SetEgoPose(const FVector& InEgoCm, bool bValid)
{
	EgoCm = InEgoCm;
	bEgoValid = bValid;
}

void ARouteHintActor::SetTargetWidthCm(float InWidthCm)
{
	TargetWidthCm = InWidthCm;
}

void ARouteHintActor::SetHintColor(const FLinearColor& InColor)
{
	if (HintColor.Equals(InColor, 0.01f))
	{
		return;
	}
	HintColor = InColor;
	if (RibbonMaterial != nullptr)
	{
		RibbonMaterial->SetVectorParameterValue(TEXT("Color"), HintColor);
	}
}

void ARouteHintActor::SetMaterialPath(const FString& InPath)
{
	if (InPath.IsEmpty() || InPath == MaterialPath)
	{
		return;
	}
	MaterialPath = InPath;
	// Dropping the instance makes the next RebuildGeometry load the new asset
	// and rebuild the dynamic instance from it.
	RibbonMaterial = nullptr;
	LoadedMaterialPath.Reset();
	bGeometryDirty = true;
}

// ---------------------------------------------------------------------------
// per frame
// ---------------------------------------------------------------------------

void ARouteHintActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bHintVisible || !HasRoute())
	{
		return;
	}

	// Width is the only thing that changes the geometry at run time (the panel's
	// pixel width is turned into centimetres from the live camera distance), so a
	// rebuilt mesh is kept until the width really moves: 1 % of hysteresis, and
	// never less than half a centimetre.
	const float WidthCm = EffectiveWidthCm();
	const float Tolerance = FMath::Max(0.5f, BuiltWidthCm * 0.01f);
	const float HeadCm = bEgoValid ? FMath::Clamp(ProjectOntoRoute(EgoCm), 0.f, TotalLengthCm) : 0.f;
	const bool bHeadMoved = FMath::Abs(HeadCm - BuiltCutCm) > 100.f;
	if (bGeometryDirty || BuiltWidthCm < 0.f
		|| !FMath::IsNearlyEqual(WidthCm, BuiltWidthCm, Tolerance)
		|| bHeadMoved)
	{
		RebuildGeometry();
	}

	UpdateCut();

	// One line per second: the band is a translation of backend data into a mesh
	// and a material, and when it reads wrong on screen this is the only place
	// that says which of the two is at fault.
	const double Now = FPlatformTime::Seconds();
	if (Now - LastDiagnosticLogTime > 1.0)
	{
		LastDiagnosticLogTime = Now;
		const UMaterialInterface* SectionMaterial = Ribbon != nullptr ? Ribbon->GetMaterial(0) : nullptr;
		UE_LOG(LogTestPlatform, Log,
			TEXT("route hint actor: %d sections | slot0 %s | cast shadow %d | visible %d | width %.0f cm | cut %.0f cm | opacity %.2f"),
			Ribbon != nullptr ? Ribbon->GetNumSections() : -1,
			SectionMaterial != nullptr ? *SectionMaterial->GetPathName() : TEXT("none"),
			Ribbon != nullptr ? (Ribbon->CastShadow ? 1 : 0) : -1,
			Ribbon != nullptr ? (Ribbon->IsVisible() ? 1 : 0) : -1,
			BuiltWidthCm, BuiltCutCm, HintOpacity);
	}
}

void ARouteHintActor::UpdateCut()
{
	if (RibbonMaterial == nullptr || TotalLengthCm <= KINDA_SMALL_NUMBER)
	{
		return;
	}
	// 0 = nothing eaten, 1 = the whole route is behind the ego. With no ego the
	// whole route stays visible, which is the config screen.
	float OffLineCm = 0.f;
	const float EgoAlongCm = bEgoValid ? ProjectOntoRoute(EgoCm, &OffLineCm) : 0.f;
	const float Cut = bEgoValid
		? FMath::Clamp(EgoAlongCm / TotalLengthCm, 0.f, 1.f)
		: 0.f;
	if (!FMath::IsNearlyEqual(Cut, AppliedCut, 0.0005f))
	{
		AppliedCut = Cut;
		RibbonMaterial->SetScalarParameterValue(TEXT("Cut"), Cut);
		// The material compares Cut against the vertex colour's normalised arc
		// length, so the fade width has to arrive normalised as well (CutSoftness
		// is authored in centimetres, where a human can reason about it).
		RibbonMaterial->SetScalarParameterValue(TEXT("CutSoftness"),
			FMath::Clamp(CutSoftness / TotalLengthCm, 0.0005f, 0.5f));
	}

	// The cut is the one thing that only shows up in a picture, so say it out loud
	// too: a log line every few seconds is what makes "the eaten part is gone"
	// checkable without arguing about pixels.
	if (bEgoValid)
	{
		const double NowLog = FPlatformTime::Seconds();
		if (NowLog - LastCutLogTime > 2.0)
		{
			LastCutLogTime = NowLog;
			UE_LOG(LogTestPlatform, Log,
				TEXT("route hint: cut %.3f (ego at %.0f m of %.0f m, %.1f m off the line)"),
				Cut, EgoAlongCm / 100.f, TotalLengthCm / 100.f, OffLineCm / 100.f);
		}
	}
}

float ARouteHintActor::EffectiveWidthCm() const
{
	return FMath::Clamp(TargetWidthCm, MinWidthCm, FMath::Max(MinWidthCm, MaxWidthCm));
}

// ---------------------------------------------------------------------------
// material
// ---------------------------------------------------------------------------

void ARouteHintActor::EnsureMaterial()
{
	if (Ribbon == nullptr)
	{
		return;
	}
	if (RibbonMaterial != nullptr && LoadedMaterialPath == MaterialPath)
	{
		return;
	}

	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *MaterialPath);
	if (Base == nullptr)
	{
		// The hint is content: without its material the line would be invisible
		// in a packaged run, so fall back to the engine's vertex-colour material
		// (opaque, but visible) and say so loudly instead of drawing nothing.
		UE_LOG(LogTestPlatform, Error,
			TEXT("route hint: material %s not found; falling back to the engine vertex-colour material (the hint will be opaque)"),
			*MaterialPath);
		Base = LoadObject<UMaterialInterface>(
			nullptr, TEXT("/Engine/EngineDebugMaterials/VertexColorMaterial.VertexColorMaterial"));
	}
	if (Base == nullptr)
	{
		RibbonMaterial = nullptr;
		LoadedMaterialPath.Reset();
		return;
	}

	RibbonMaterial = UMaterialInstanceDynamic::Create(Base, this);
	Ribbon->SetMaterial(0, RibbonMaterial);
	LoadedMaterialPath = MaterialPath;

	if (RibbonMaterial != nullptr)
	{
		RibbonMaterial->SetVectorParameterValue(TEXT("Color"), HintColor);
		RibbonMaterial->SetScalarParameterValue(TEXT("Opacity"), HintOpacity);
		RibbonMaterial->SetScalarParameterValue(TEXT("Brightness"), HintBrightness);
		RibbonMaterial->SetScalarParameterValue(TEXT("CutSoftness"), CutSoftness);
		AppliedCut = -1.f;
	}

	// The band reads as a dark smear instead of a lit ribbon when the material
	// underneath is not the unlit translucent one we expect, so log what the
	// component actually ended up with: a shader that failed to compile quietly
	// falls back to the default grey material and looks exactly like that.
	if (RibbonMaterial != nullptr)
	{
		FLinearColor StoredColour = FLinearColor::Black;
		FLinearColor DefaultColour = FLinearColor::Black;
		RibbonMaterial->GetVectorParameterValue(FMaterialParameterInfo(TEXT("Color")), StoredColour, false);
		const UMaterial* Parent = RibbonMaterial->GetMaterial();
		UE_LOG(LogTestPlatform, Log,
			TEXT("route hint: material %s | mid %s | parent %s blend %d shading %d | colour param (%.2f, %.2f, %.2f) | opacity %.2f | component slot0 %s"),
			*LoadedMaterialPath,
			*GetNameSafe(RibbonMaterial),
			Parent ? *Parent->GetName() : TEXT("?"),
			Parent ? static_cast<int32>(Parent->GetBlendMode()) : -1,
			Parent ? static_cast<int32>(Parent->GetShadingModels().GetFirstShadingModel()) : -1,
			StoredColour.R, StoredColour.G, StoredColour.B,
			HintOpacity,
			*GetNameSafe(Ribbon ? Ribbon->GetMaterial(0) : nullptr));
	}
}

// ---------------------------------------------------------------------------
// geometry
// ---------------------------------------------------------------------------

void ARouteHintActor::AddQuad(
	const TArray<FVector>& Verts, TArray<int32>& Triangles, int32 A, int32 B, int32 C, int32 D)
{
	// A, B, C, D walk around the quad. The winding is decided from the geometry
	// itself instead of from a handedness rule, so the normal always points up
	// and a one-sided material cannot make the band disappear.
	const FVector Normal =
		FVector::CrossProduct(Verts[B] - Verts[A], Verts[C] - Verts[A]);
	if (Normal.Z >= 0.f)
	{
		Triangles.Append({ A, B, C, A, C, D });
	}
	else
	{
		Triangles.Append({ A, C, B, A, D, C });
	}
}

bool ARouteHintActor::SampleAtArcLength(
	float ArcCm, FVector& OutPosition, FVector& OutDirection) const
{
	const int32 Count = ArcLengthCm.Num();
	if (Count < 2 || RouteCm.Num() != Count)
	{
		return false;
	}
	if (ArcCm <= 0.f)
	{
		OutPosition = RouteCm[0];
		OutDirection = (RouteCm[1] - RouteCm[0]).GetSafeNormal();
		OutDirection.Z = 0.f;
		OutDirection.Normalize();
		return true;
	}
	if (ArcCm >= TotalLengthCm)
	{
		OutPosition = RouteCm[Count - 1];
		OutDirection = (RouteCm[Count - 1] - RouteCm[Count - 2]).GetSafeNormal();
		OutDirection.Z = 0.f;
		OutDirection.Normalize();
		return true;
	}
	for (int32 Index = 1; Index < Count; ++Index)
	{
		if (ArcLengthCm[Index] < ArcCm)
		{
			continue;
		}
		const float Span = ArcLengthCm[Index] - ArcLengthCm[Index - 1];
		const float Alpha = Span > KINDA_SMALL_NUMBER
			? (ArcCm - ArcLengthCm[Index - 1]) / Span
			: 0.f;
		OutPosition = FMath::Lerp(RouteCm[Index - 1], RouteCm[Index], Alpha);
		OutDirection = (RouteCm[Index] - RouteCm[Index - 1]).GetSafeNormal();
		OutDirection.Z = 0.f;
		OutDirection.Normalize();
		return true;
	}
	return false;
}

float ARouteHintActor::ProjectOntoRoute(const FVector& InPoint, float* OutDistanceCm) const
{
	const int32 Count = RouteCm.Num();
	if (Count < 2)
	{
		if (OutDistanceCm != nullptr)
		{
			*OutDistanceCm = 0.f;
		}
		return 0.f;
	}
	float BestDistanceSquared = TNumericLimits<float>::Max();
	float BestArc = 0.f;
	for (int32 Index = 1; Index < Count; ++Index)
	{
		const FVector& Start = RouteCm[Index - 1];
		const FVector& End = RouteCm[Index];
		const FVector Segment = End - Start;
		const float LengthSquared = Segment.SizeSquared();
		const float Alpha = LengthSquared > KINDA_SMALL_NUMBER
			? FMath::Clamp(static_cast<float>((InPoint - Start) | Segment) / LengthSquared, 0.f, 1.f)
			: 0.f;
		const FVector Closest = Start + Segment * Alpha;
		const float DistanceSquared = FVector::DistSquared(InPoint, Closest);
		if (DistanceSquared < BestDistanceSquared)
		{
			BestDistanceSquared = DistanceSquared;
			BestArc = FMath::Lerp(ArcLengthCm[Index - 1], ArcLengthCm[Index], Alpha);
		}
	}
	if (OutDistanceCm != nullptr)
	{
		*OutDistanceCm = BestDistanceSquared > 0.f ? FMath::Sqrt(BestDistanceSquared) : 0.f;
	}
	return BestArc;
}

void ARouteHintActor::RebuildGeometry()
{
	if (Ribbon == nullptr)
	{
		return;
	}
	EnsureMaterial();

	Ribbon->ClearAllMeshSections();
	BuiltWidthCm = EffectiveWidthCm();
	bGeometryDirty = false;
	AppliedCut = -1.f;

	const int32 Count = RouteCm.Num();
	if (Count < 2 || TotalLengthCm <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	const FVector Up = FVector::UpVector;
	const float WidthCm = EffectiveWidthCm();
	const float HalfWidth = 0.5f * WidthCm;

	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UV0;
	TArray<FLinearColor> Colors;
	TArray<FProcMeshTangent> TangentList;
	const int32 Estimate = Count * 5 + 32;
	Verts.Reserve(Estimate);
	Tris.Reserve(Estimate * 6);
	Normals.Reserve(Estimate);
	UV0.Reserve(Estimate);
	Colors.Reserve(Estimate);
	TangentList.Reserve(Estimate);

	// ---- one continuous band along the whole route ----
	// The eaten part is cut here, in geometry, not in the material: the band is
	// rebuilt only when the head moves a whole metre, which is a few hundred
	// triangles and keeps the picture honest even if a material parameter ever
	// misbehaves. Rings behind the ego are dropped with the head exactly on the
	// vehicle, so nothing is left trailing under it.
	const float CutCm = bEgoValid
		? FMath::Clamp(ProjectOntoRoute(EgoCm), 0.f, TotalLengthCm)
		: 0.f;
	BuiltCutCm = CutCm;

	// How far the vehicle is from the line it is supposed to follow. If the band
	// shows up a lane to one side, this number says whether the plan is offset or
	// the ribbon geometry is; the module logs it at 1 Hz.
	if (bEgoValid)
	{
		float BestCm = TNumericLimits<float>::Max();
		for (const FVector& Point : RouteCm)
		{
			BestCm = FMath::Min(BestCm, static_cast<float>((Point - EgoCm).Size2D()));
		}
		EgoOffRouteCm = BestCm;
	}
	TArray<int32> Rings;
	Rings.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		if (ArcLengthCm[Index] >= CutCm - 0.5f)
		{
			Rings.Add(Index);
		}
	}
	if (Rings.Num() < 2)
	{
		return;
	}

	const float ColumnOffset[5] = { -1.f, -0.62f, 0.f, 0.62f, 1.f };
	const float ColumnAlpha[5] = { 0.35f, 0.9f, 1.f, 0.9f, 0.35f };
	const int32 Columns = UE_ARRAY_COUNT(ColumnOffset);
	for (int32 Ring = 0; Ring < Rings.Num(); ++Ring)
	{
		const int32 Index = Rings[Ring];
		// Tangent from the neighbours, flattened: the hint lies on the road, so a
		// slope in the route must not tilt the band's cross section.
		FVector Direction;
		if (Index == 0)
		{
			Direction = RouteCm[1] - RouteCm[0];
		}
		else if (Index == Count - 1)
		{
			Direction = RouteCm[Count - 1] - RouteCm[Count - 2];
		}
		else
		{
			Direction = RouteCm[Index + 1] - RouteCm[Index - 1];
		}
		Direction.Z = 0.f;
		Direction = Direction.GetSafeNormal();
		if (Direction.IsNearlyZero())
		{
			Direction = FVector::ForwardVector;
		}
		const FVector Across = FVector::CrossProduct(Up, Direction).GetSafeNormal();
		const FVector& Center = RouteCm[Index];
		const float Along = TotalLengthCm > KINDA_SMALL_NUMBER
			? ArcLengthCm[Index] / TotalLengthCm
			: 0.f;

		for (int32 Column = 0; Column < Columns; ++Column)
		{
			Verts.Add(Center + Across * (ColumnOffset[Column] * HalfWidth));
			Normals.Add(Up);
			// UV0.x is the column, UV0.y the raw arc length in centimetres: the
			// material cuts the eaten part by comparing UV0.y against a parameter
			// in the same units, so no normalisation has to be kept in sync.
			UV0.Add(FVector2D(static_cast<float>(Column), ArcLengthCm[Index]));
			// R carries the normalised arc length and A the edge falloff; both are
			// read by the band material.
		// R carries the along-route parameter (unused by the opaque material, kept
		// for the debug path), G is the band's edge factor: the material projects
		// it out of the vertex colour instead of using a component mask, so the
		// outer columns are dimmer and the band reads as a lit core.
		// The band is drawn by an opaque lit material that takes its colour from the
		// vertex colour: a freshly authored material asset never gets a usable shader
		// in this -game client (translucent renders black, unlit renders black), so
		// the hint colour is baked into the mesh and one verified path is reused.
		const float EdgeFade = 1.f;
		Colors.Add(FLinearColor(HintColor.R * EdgeFade, HintColor.G * EdgeFade, HintColor.B * EdgeFade, 1.f));
			TangentList.Add(FProcMeshTangent(Direction.X, Direction.Y, false));
		}
	}
	for (int32 Ring = 0; Ring + 1 < Rings.Num(); ++Ring)
	{
		for (int32 Column = 0; Column + 1 < Columns; ++Column)
		{
			const int32 Current = Ring * Columns + Column;
			AddQuad(Verts, Tris, Current, Current + 1, Current + Columns + 1, Current + Columns);
		}
	}

	// No arrows, chevrons or markers are generated: the band itself carries the
	// route. Direction is read from its shape — where it goes, and where it
	// stops — which is the whole point of replacing the debug line with a band.

	if (Verts.Num() == 0 || Tris.Num() == 0)
	{
		return;
	}

	const TArray<FVector2D> EmptyUV;
	Ribbon->CreateMeshSection_LinearColor(
		0, Verts, Tris, Normals, UV0, EmptyUV, EmptyUV, EmptyUV, Colors, TangentList, false);

	// Creating the section after the dynamic instance was assigned can leave the
	// section on the component's default surface material: an opaque grey that
	// casts a shadow and reads as a smear over the road instead of a lit ribbon.
	// Re-assert both the instance and the "this is an overlay, not scenery" flags.
	EnsureMaterial();
	if (RibbonMaterial != nullptr)
	{
		Ribbon->SetMaterial(0, RibbonMaterial);
	}
	Ribbon->SetCastShadow(false);
	Ribbon->bUseAsOccluder = false;
	UE_LOG(LogTestPlatform, Verbose,
		TEXT("route hint: section 0 material is now %s"),
		*GetNameSafe(Ribbon->GetMaterial(0)));

	UE_LOG(LogTestPlatform, Verbose,
		TEXT("route hint: rebuilt %d verts / %d tris for %d route points, width %.0f cm"),
		Verts.Num(), Tris.Num() / 3, Count, WidthCm);
}
