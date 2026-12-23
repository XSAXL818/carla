#include "PreviewCameraRig.h"

namespace
{
	/** Follow smoothing: fraction of the remaining gap closed per 1/60 s. */
	constexpr float FollowSmoothing = 0.18f;
}

void FPreviewCameraRig::SetPreviewPose(const FVector& Location, const FRotator& Rotation)
{
	const bool bMoved = !bHasPreview ||
		!PreviewLocation.Equals(Location, 1.0f) ||
		!PreviewRotation.Equals(Rotation, 1.0f);
	PreviewLocation = Location;
	PreviewRotation = Rotation;
	bHasPreview = true;

	// A new map moved the overview: re-snap instead of drifting there.
	if (bMoved && (Mode == EMode::Preview || Mode == EMode::None))
	{
		SnapToPreview();
	}
}

void FPreviewCameraRig::SetFollowPose(const FVector& Location, const FRotator& Rotation)
{
	FollowLocation = Location;
	FollowRotation = Rotation;
	bHasFollow = true;
}

void FPreviewCameraRig::SetVehicleInspectTarget(const FVector& EgoLocationCm, float EgoYawDeg)
{
	InspectTargetCm = EgoLocationCm;
	InspectBaseYawDeg = EgoYawDeg;
	bHasInspectTarget = true;
}

void FPreviewCameraRig::SetVehicleInspectBounds(const FVector& ExtentCm, float CenterZCm)
{
	if (ExtentCm.X > 20.f && ExtentCm.Y > 10.f && ExtentCm.Z > 10.f)
	{
		InspectExtentCm = ExtentCm;
		InspectCenterZCm = FMath::Clamp(CenterZCm, 10.f, 400.f);
	}
}

void FPreviewCameraRig::ComputeInspectPose(FVector& OutLocation, FRotator& OutRotation) const
{
	// Dynamic bounding-sphere framing so every vehicle (MINI Cooper -> Tesla -> Firetruck)
	// fills ~60% of the visible 3D window cleanly with zero bumper/roof clipping.
	const float RadiusCm = FMath::Clamp(InspectExtentCm.Size(), 140.f, 900.f);
	const float BaseDistanceCm = RadiusCm * 2.95f;
	const float EffectiveDistCm = FMath::Clamp(BaseDistanceCm * InspectZoomFactor,
		RadiusCm * 1.50f, RadiusCm * 6.0f);

	const FVector Focus = InspectTargetCm + FVector(0.f, 0.f, InspectCenterZCm);
	const float WorldYawRad = FMath::DegreesToRadians(InspectBaseYawDeg + InspectOrbitYawDeg);
	const float ElevRad = FMath::DegreesToRadians(-InspectOrbitPitchDeg);
	const float Horiz = EffectiveDistCm * FMath::Cos(ElevRad);
	const float Vert = EffectiveDistCm * FMath::Sin(ElevRad);
	const FVector Offset(
		Horiz * FMath::Cos(WorldYawRad),
		Horiz * FMath::Sin(WorldYawRad),
		Vert);
	OutLocation = Focus + Offset;
	OutRotation = (Focus - OutLocation).Rotation();

	// The visible 3D opening in customizer mode (y = 170..674, center y = 422) sits
	// ~118 px ABOVE the full 1080p optical center (y = 540). Pitching the look ray down
	// by 7.0 deg lifts the vehicle dead-center into the upper visible 3D window so the
	// bottom 02/03 workbench never clips the front bumper or tires.
	OutRotation.Pitch = FMath::Clamp(OutRotation.Pitch - 7.0f, -85.f, 20.f);
}

void FPreviewCameraRig::EnterVehicleInspect(float Duration)
{
	InspectOrbitYawDeg = 38.f;
	InspectOrbitPitchDeg = -16.f;
	InspectZoomFactor = 1.f;
	TransitionFromLocation = bHasCurrent ? CurrentLocation : PreviewLocation;
	TransitionFromRotation = bHasCurrent ? CurrentRotation : PreviewRotation;
	TransitionElapsed = 0.f;
	TransitionDuration = FMath::Max(0.05f, Duration);
	Mode = EMode::ToVehicleInspect;
}

void FPreviewCameraRig::EnterPreview(float Duration)
{
	if (!bHasPreview)
	{
		return;
	}
	TransitionFromLocation = bHasCurrent ? CurrentLocation : PreviewLocation;
	TransitionFromRotation = bHasCurrent ? CurrentRotation : PreviewRotation;
	TransitionElapsed = 0.f;
	TransitionDuration = FMath::Max(0.05f, Duration);
	Mode = EMode::ToPreview;
}

void FPreviewCameraRig::EnterFollow(float Duration)
{
	if (!bHasFollow)
	{
		// no pose yet: keep the overview until the backend reports the ego
		Mode = EMode::ToFollow;
		TransitionElapsed = 0.f;
		TransitionDuration = FMath::Max(0.05f, Duration);
		TransitionFromLocation = bHasCurrent ? CurrentLocation : PreviewLocation;
		TransitionFromRotation = bHasCurrent ? CurrentRotation : PreviewRotation;
		return;
	}
	TransitionFromLocation = bHasCurrent ? CurrentLocation : PreviewLocation;
	TransitionFromRotation = bHasCurrent ? CurrentRotation : PreviewRotation;
	TransitionElapsed = 0.f;
	TransitionDuration = FMath::Max(0.05f, Duration);
	Mode = EMode::ToFollow;
}

void FPreviewCameraRig::SnapToPreview()
{
	if (!bHasPreview)
	{
		return;
	}
	CurrentLocation = PreviewLocation;
	CurrentRotation = PreviewRotation;
	bHasCurrent = true;
	Mode = EMode::Preview;
	TransitionElapsed = 0.f;
}

void FPreviewCameraRig::AddUserPan(const FVector2D& ScreenDelta)
{
	if (IsVehicleInspectMode())
	{
		InspectOrbitYawDeg = FMath::Fmod(InspectOrbitYawDeg + ScreenDelta.X * 0.42f, 360.f);
		InspectOrbitPitchDeg = FMath::Clamp(InspectOrbitPitchDeg - ScreenDelta.Y * 0.28f, -58.f, -4.f);
		if (Mode == EMode::VehicleInspect && bHasInspectTarget)
		{
			ComputeInspectPose(CurrentLocation, CurrentRotation);
		}
		return;
	}
	// "grab the map" semantics on both axes: the content follows the cursor, so
	// dragging right moves the camera left and dragging down moves the camera
	// up (ScreenDelta is in screen space, Y growing downwards, so the vertical
	// term is ScreenUp * +Y; it used to be * -Y, which moved the camera down on
	// a downward drag and made the map slide against the cursor).
	// Scale with altitude so a drag feels the same whether we are high or low.
	const float Scale = FMath::Max(100.0f, PreviewLocation.Z) * 0.0016f;
	const FRotationMatrix Basis(PreviewRotation);
	const FVector ScreenRight = Basis.GetUnitAxis(EAxis::Y);
	const FVector ScreenUp = Basis.GetUnitAxis(EAxis::Z);
	const FVector Delta =
		-ScreenRight * (ScreenDelta.X * Scale) + ScreenUp * (ScreenDelta.Y * Scale);
	UserPan += FVector2D(Delta.X, Delta.Y);
	UserPan.X = FMath::Clamp(UserPan.X, -60000.0f, 60000.0f);
	UserPan.Y = FMath::Clamp(UserPan.Y, -60000.0f, 60000.0f);
	if (Mode == EMode::Preview)
	{
		CurrentLocation = FVector(PreviewLocation.X + UserPan.X,
			PreviewLocation.Y + UserPan.Y, PreviewLocation.Z * UserZoom);
	}
}

void FPreviewCameraRig::AddUserZoom(float WheelDelta)
{
	if (IsVehicleInspectMode())
	{
		InspectZoomFactor = FMath::Clamp(InspectZoomFactor * (1.f - WheelDelta * 0.10f), 0.52f, 2.10f);
		if (Mode == EMode::VehicleInspect && bHasInspectTarget)
		{
			ComputeInspectPose(CurrentLocation, CurrentRotation);
		}
		return;
	}
	UserZoom = FMath::Clamp(UserZoom * (1.f - WheelDelta * 0.12f), 0.12f, 3.0f);
	if (Mode == EMode::Preview)
	{
		CurrentLocation = FVector(PreviewLocation.X + UserPan.X,
			PreviewLocation.Y + UserPan.Y, PreviewLocation.Z * UserZoom);
	}
}

void FPreviewCameraRig::ResetUserView()
{
	if (IsVehicleInspectMode())
	{
		InspectOrbitYawDeg = 38.f;
		InspectOrbitPitchDeg = -16.f;
		InspectZoomFactor = 1.f;
		if (Mode == EMode::VehicleInspect && bHasInspectTarget)
		{
			ComputeInspectPose(CurrentLocation, CurrentRotation);
		}
		return;
	}
	UserPan = FVector2D::ZeroVector;
	UserZoom = 1.f;
	if (Mode == EMode::Preview)
	{
		CurrentLocation = PreviewLocation;
	}
}

void FPreviewCameraRig::Tick(float DeltaSeconds)
{
	if (!bHasCurrent && bHasPreview)
	{
		SnapToPreview();
	}
	if (!bHasCurrent)
	{
		return;
	}

	switch (Mode)
	{
	case EMode::ToPreview:
	{
		if (!bHasPreview)
		{
			Mode = EMode::None;
			break;
		}
		TransitionElapsed += DeltaSeconds;
		const float Alpha = FMath::Clamp(TransitionElapsed / TransitionDuration, 0.f, 1.f);
		const float Eased = EaseInOutCubic(Alpha);
		const FVector TargetLoc(PreviewLocation.X + UserPan.X,
			PreviewLocation.Y + UserPan.Y, PreviewLocation.Z * UserZoom);
		CurrentLocation = FMath::Lerp(TransitionFromLocation, TargetLoc, Eased);
		CurrentRotation = FQuat::Slerp(
			TransitionFromRotation.Quaternion(), PreviewRotation.Quaternion(), Eased).Rotator();
		if (Alpha >= 1.f)
		{
			Mode = EMode::Preview;
		}
		break;
	}
	case EMode::ToVehicleInspect:
	{
		if (!bHasInspectTarget)
		{
			break;
		}
		TransitionElapsed += DeltaSeconds;
		const float Alpha = FMath::Clamp(TransitionElapsed / TransitionDuration, 0.f, 1.f);
		const float Eased = EaseInOutCubic(Alpha);
		FVector TargetLoc;
		FRotator TargetRot;
		ComputeInspectPose(TargetLoc, TargetRot);
		CurrentLocation = FMath::Lerp(TransitionFromLocation, TargetLoc, Eased);
		CurrentRotation = FQuat::Slerp(
			TransitionFromRotation.Quaternion(), TargetRot.Quaternion(), Eased).Rotator();
		if (Alpha >= 1.f)
		{
			Mode = EMode::VehicleInspect;
		}
		break;
	}
	case EMode::VehicleInspect:
	{
		if (bHasInspectTarget)
		{
			FVector TargetLoc;
			FRotator TargetRot;
			ComputeInspectPose(TargetLoc, TargetRot);
			const float Blend = 1.f - FMath::Pow(1.f - 0.25f, DeltaSeconds * 60.f);
			CurrentLocation = FMath::Lerp(CurrentLocation, TargetLoc, Blend);
			CurrentRotation = FQuat::Slerp(
				CurrentRotation.Quaternion(), TargetRot.Quaternion(), Blend).Rotator();
			bHasCurrent = true;
		}
		break;
	}
	case EMode::ToFollow:
	{
		if (!bHasFollow)
		{
			break; // wait for the first ego pose
		}
		TransitionElapsed += DeltaSeconds;
		const float Alpha = FMath::Clamp(TransitionElapsed / TransitionDuration, 0.f, 1.f);
		const float Eased = EaseInOutCubic(Alpha);
		// the ego moves during the transition, so ease toward its *current* pose
		CurrentLocation = FMath::Lerp(TransitionFromLocation, FollowLocation, Eased);
		CurrentRotation = FQuat::Slerp(
			TransitionFromRotation.Quaternion(), FollowRotation.Quaternion(), Eased).Rotator();
		if (Alpha >= 1.f)
		{
			Mode = EMode::Follow;
		}
		break;
	}
	case EMode::Follow:
	{
		if (!bHasFollow)
		{
			break;
		}
		if (bTightFollow)
		{
			CurrentLocation = FollowLocation;
			CurrentRotation = FollowRotation;
		}
		else
		{
			const float SafeDt = FMath::Clamp(DeltaSeconds, 0.f, 0.1f);
			const float PosBlend = 1.f - FMath::Exp(-14.f * SafeDt);
			const float RotBlend = 1.f - FMath::Exp(-8.f * SafeDt);
			CurrentLocation = FMath::Lerp(CurrentLocation, FollowLocation, PosBlend);
			CurrentRotation = FQuat::Slerp(
				CurrentRotation.Quaternion(), FollowRotation.Quaternion(), RotBlend).Rotator();
		}
		break;
	}
	case EMode::Preview:
		if (bHasPreview)
		{
			CurrentLocation = FVector(PreviewLocation.X + UserPan.X,
				PreviewLocation.Y + UserPan.Y, PreviewLocation.Z * UserZoom);
			CurrentRotation = PreviewRotation;
			bHasCurrent = true;
		}
		break;
	case EMode::None:
	default:
		break;
	}
}

float FPreviewCameraRig::EaseInOutCubic(float Alpha)
{
	return Alpha < 0.5f
		? 4.f * Alpha * Alpha * Alpha
		: 1.f - FMath::Pow(-2.f * Alpha + 2.f, 3.f) / 2.f;
}

FString FPreviewCameraRig::DescribeMode() const
{
	switch (Mode)
	{
	case EMode::Preview: return TEXT("preview");
	case EMode::ToFollow: return TEXT("->follow");
	case EMode::Follow: return TEXT("follow");
	case EMode::ToPreview: return TEXT("->preview");
	case EMode::ToVehicleInspect: return TEXT("->inspect");
	case EMode::VehicleInspect: return TEXT("inspect");
	default: return TEXT("none");
	}
}


