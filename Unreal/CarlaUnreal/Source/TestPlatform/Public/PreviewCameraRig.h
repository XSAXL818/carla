#pragma once

#include "CoreMinimal.h"

/**
 * Drives the level-editor camera so entering the world feels continuous:
 *
 *   preview  -> camera high above the map, whole scene visible
 *   start    -> 900 ms eased push from that overview down to the ego's
 *               overhead chase position, while the panel collapses
 *   running  -> smoothed follow of the pose the backend reports
 *   stop     -> 1000 ms eased pull back out to the map overview
 *
 * Positions come from the backend in CARLA/UE world units (centimetres), so the
 * rig writes them straight into the active editor viewport.
 */
class FPreviewCameraRig
{
public:
	enum class EMode : uint8
	{
		None,
		Preview,
		ToFollow,
		Follow,
		ToPreview,
		ToVehicleInspect,
		VehicleInspect
	};

	/** Overview pose for the loaded map (from /sessions/current cameras.preview). */
	void SetPreviewPose(const FVector& Location, const FRotator& Rotation);

	/** Live ego pose (from /sessions/current cameras.follow). */
	void SetFollowPose(const FVector& Location, const FRotator& Rotation);

	/** When true, Follow mode locks directly to FollowPose with zero lag (cockpit/hood cameras). */
	void SetFollowTight(bool bTight) { bTightFollow = bTight; }

	/** Live ego world location (cm) and yaw (deg) for the 360° vehicle inspection orbit. */
	void SetVehicleInspectTarget(const FVector& EgoLocationCm, float EgoYawDeg);

	/** Live ego bounding box half-extents & vertical center offset (cm) for dynamic framing. */
	void SetVehicleInspectBounds(const FVector& ExtentCm, float CenterZCm);

	/** Ease from wherever the camera is now to the stored overview pose. */
	void EnterPreview(float Duration = 1.0f);

	/** Ease from wherever the camera is now to the current follow pose. */
	void EnterFollow(float Duration = 0.9f);

	/** Ease from wherever the camera is now to the 3/4 orbit view around the ego vehicle. */
	void EnterVehicleInspect(float Duration = 0.8f);

	/** True when orbiting or flying to the vehicle inspection pose. */
	bool IsVehicleInspectMode() const
	{
		return Mode == EMode::VehicleInspect || Mode == EMode::ToVehicleInspect;
	}

	/** Jump straight to the overview pose (first frame, or after a map change). */
	void SnapToPreview();

	void Tick(float DeltaSeconds);

	bool HasPreviewPose() const { return bHasPreview; }
	bool HasFollowPose() const { return bHasFollow; }
	EMode GetMode() const { return Mode; }
	FString DescribeMode() const;

	/** Current interpolated pose; the module feeds it to the runtime camera actor. */
	/** Mouse control of the overview: drag pans, wheel zooms. */
	void AddUserPan(const FVector2D& ScreenDelta);
	void AddUserZoom(float WheelDelta);
	void ResetUserView();
	bool HasUserViewOffset() const { return !UserPan.IsNearlyZero() || !FMath::IsNearlyEqual(UserZoom, 1.f); }

	const FVector& GetCurrentLocation() const { return CurrentLocation; }
	const FRotator& GetCurrentRotation() const { return CurrentRotation; }
	bool HasCurrentPose() const { return bHasCurrent; }

private:
	static float EaseInOutCubic(float Alpha);
	void ComputeInspectPose(FVector& OutLocation, FRotator& OutRotation) const;

	FVector PreviewLocation = FVector::ZeroVector;
	FRotator PreviewRotation = FRotator::ZeroRotator;
	bool bHasPreview = false;

	FVector FollowLocation = FVector::ZeroVector;
	FRotator FollowRotation = FRotator::ZeroRotator;
	bool bHasFollow = false;
	bool bTightFollow = false;

	FVector InspectTargetCm = FVector::ZeroVector;
	float InspectBaseYawDeg = 0.f;
	bool bHasInspectTarget = false;
	/** Vehicle half-extents (cm) and bbox center Z offset (cm); defaults match a mid-size sedan. */
	FVector InspectExtentCm = FVector(240.f, 105.f, 75.f);
	float InspectCenterZCm = 75.f;
	float InspectOrbitYawDeg = 38.f;
	float InspectOrbitPitchDeg = -16.f;
	/** Multiplier on the dynamically computed bounding-sphere framing distance (1.0 = ideal fit). */
	float InspectZoomFactor = 1.f;

	FVector CurrentLocation = FVector::ZeroVector;
	FRotator CurrentRotation = FRotator::ZeroRotator;
	bool bHasCurrent = false;

	FVector TransitionFromLocation = FVector::ZeroVector;
	FRotator TransitionFromRotation = FRotator::ZeroRotator;

	FVector2D UserPan = FVector2D::ZeroVector;
	float UserZoom = 1.f;
	EMode Mode = EMode::None;
	float TransitionElapsed = 0.f;
	float TransitionDuration = 0.9f;
};

