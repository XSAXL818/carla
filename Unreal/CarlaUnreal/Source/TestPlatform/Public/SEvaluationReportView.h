#pragma once

#include "CoreMinimal.h"
#include "TestPlatformApi.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

class SBox;
class SBorder;
class SButton;
class STextBlock;
class SVerticalBox;
class SHoloTrajectoryPlot;
class SHoloTelemetryPlot;

/** One time-series row parsed from metrics.csv (world coords in CARLA metres). */
struct FEvalSample
{
	float T = 0.f;
	float Xm = 0.f;
	float Ym = 0.f;
	float SpeedKmh = 0.f;
	float AccelMps2 = 0.f;
	float Throttle = 0.f;
	float Brake = 0.f;
	float Steer = 0.f;
};

/** Categorised event row for the Scheme B evaluation report table & plots. */
struct FEvalEvent
{
	float SimTime = 0.f;
	/** 0 = System, 1 = Warning, 2 = Violation. */
	int32 Category = 0;
	FString Kind;
	FString Detail;
	bool bHasPos = false;
	float Xm = 0.f;
	float Ym = 0.f;
	float SpeedKmh = 0.f;
};

/** Full snapshot powering SEvaluationReportView (Scheme B: Engineer Dual-Column Deep Review). */
struct FEvalReportData
{
	FString SessionId;
	FString MapId;
	FString AlgoName;
	FString State = TEXT("stopped");
	FString StopReason;
	FString OutputDir;

	float DurationS = 0.f;
	float WallClockS = 0.f;
	float MeasuredHz = 0.f;
	float TargetHz = 0.f;
	bool bDegraded = false;
	bool bSyncLost = false;

	float TotalDistanceM = 0.f;
	float PlanLengthM = 0.f;
	float RouteCompletionPct = 0.f;
	float AvgSpeedKmh = 0.f;
	float MaxSpeedKmh = 0.f;
	float MaxDecelMps2 = 0.f;   // <= 0
	float MaxJerkMps3 = 0.f;    // >= 0
	float MaxCteM = 0.f;
	bool bHasCte = false;
	bool bHasTtc = false;
	float MinTtcS = 0.f;
	bool bHasThw = false;
	float MinThwS = 0.f;

	float ScoreComposite = 0.f;
	int32 ScoreSafety = 0;
	int32 ScoreCompliance = 0;
	int32 ScoreComfort = 0;
	int32 ScoreEfficiency = 0;
	float InfractionPenalty = 1.f;
	bool bPassed = false;
	FString Verdict = TEXT("待评估");

	TArray<FVector2D> PlanPointsM;
	TArray<FEvalSample> Samples;
	TArray<FEvalEvent> Events;

	// Raw preview strings for the bottom export bar modal.
	FString SummaryPreview;
	FString MetricsPreview;
	FString EventsPreview;
	FString RecorderInfo;
};

namespace EvalReportCompute
{
	/** Parses real backend artifacts (summary.json / metrics.csv / events.json / plan.json)
	 *  and computes deterministic Scheme B KPIs, scores, and trajectory error metrics. */
	void PopulateFromArtifacts(
		FEvalReportData& Data,
		const FString& SummaryJson,
		const FString& MetricsCsv,
		const FString& EventsJson,
		const FString& PlanJson);
}

/** Live 3D top-down camera parameters used to pin markers onto the real map inside Panel 01. */
struct FEvalMapCameraProjection
{
	bool bValid = false;
	FVector CamLocCm = FVector::ZeroVector;
	float PitchDeg = -89.5f;
	float FovDeg = 90.f;
	float AvgRouteZCm = 0.f;
	FVector2D ViewportPx = FVector2D(1920.f, 1080.f);
	/** Normalized (x, y, w, h) rect of the trajectory plot inside the viewport. */
	FVector4 PlotNormRect = FVector4(0.021f, 0.211f, 0.628f, 0.439f);
};

/**
 * Full-viewport responsive post-simulation Evaluation Report view implementing
 * the approved Stitch Scheme B ("工程师双栏深度复盘型") design in pure Slate.
 * Transparent background lets the live 3D CARLA world shine through while
 * Panel 01 frames the actual 3D map & route straight overhead.
 */
class SEvaluationReportView : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SEvaluationReportView) {}
		SLATE_EVENT(FSimpleDelegate, OnReturnConfig)
		SLATE_EVENT(FSimpleDelegate, OnRerun)
		SLATE_EVENT(FSimpleDelegate, OnExportReport)
		SLATE_EVENT(FSimpleDelegate, OnToggleFullscreen)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Immediately shows the report frame with a clean loading placeholder while artifacts fetch. */
	void SetLoading(const FSessionStatus& Status, const FString& AlgoName);

	/** Populates every KPI, vector chart, score bar, limit tile, and event table row from real data. */
	void SetData(const FEvalReportData& InData);

	/** Updates the fullscreen toggle button label ("铺满全屏" / "退出全屏"). */
	void SetFullscreenActive(bool bActive);

	/** Shows a transient toast notification near the bottom center. */
	void ShowToast(const FString& Message);

	/** Closes the file preview modal if open; returns true when consumed. */
	bool HandleEscape();

	/** Returns the normalized (x, y, w, h) screen rect of Panel 01's trajectory window within ShellGeometry. */
	bool GetTrajectoryPlotNormRect(const FGeometry& ShellGeometry, FVector4& OutNormRect) const;

	/** Feeds the live 3D camera projection so Start/End and event pins track the real road 1:1. */
	void SetMapCameraProjection(const FEvalMapCameraProjection& Proj);

	/** True while Panel 01 shows the live transparent 3D world window instead of the 2D vector canvas. */
	bool IsTrajectory3DMode() const { return bTraj3DMode; }

private:
	void RebuildEventRows();
	void SelectEvent(int32 EventIndex);
	void SetFilterCategory(int32 Category); // -1 = all, 0 = sys, 1 = warn, 2 = violation
	void SetTrajectory3DMode(bool bUse3D);
	void OpenPreview(const FString& Title, const FString& Body);
	void ClosePreview();
	void RefreshFilterButtons();
	void UpdateScoreBar(int32 SlotIdx, TSharedPtr<SBorder> FillBorder, int32 Score, const FLinearColor& Color);

	FSimpleDelegate OnReturnConfig;
	FSimpleDelegate OnRerun;
	FSimpleDelegate OnExportReport;
	FSimpleDelegate OnToggleFullscreen;

	FEvalReportData Data;
	int32 FilterCategory = -1;
	int32 SelectedEventIndex = INDEX_NONE;
	bool bFullscreenActive = false;
	bool bTraj3DMode = true;
	float ScoreBarPct[4] = { 0.f, 0.f, 0.f, 0.f };
	TArray<TSharedPtr<FSlateBrush>> DynamicBrushes;
	TArray<TSharedPtr<FSlateBrush>> StaticBrushes;

	// Header widgets
	TSharedPtr<STextBlock> RunBadgeText;
	TSharedPtr<STextBlock> StatusPillText;
	TSharedPtr<SBorder> StatusPillBorder;
	TSharedPtr<STextBlock> MetaLineText;
	TSharedPtr<STextBlock> FullscreenBtnText;

	// Top 6-cell KPI strip
	TSharedPtr<STextBlock> KpiCompositeText;
	TSharedPtr<SBorder> KpiVerdictBorder;
	TSharedPtr<STextBlock> KpiVerdictText;
	TSharedPtr<STextBlock> KpiCompletionText;
	TSharedPtr<STextBlock> KpiPenaltyText;
	TSharedPtr<STextBlock> KpiSafetyText;
	TSharedPtr<STextBlock> KpiTtcSubText;
	TSharedPtr<STextBlock> KpiComplianceText;
	TSharedPtr<STextBlock> KpiCteSubText;
	TSharedPtr<STextBlock> KpiComfortText;
	TSharedPtr<STextBlock> KpiDecelSubText;
	TSharedPtr<STextBlock> KpiEfficiencyText;
	TSharedPtr<STextBlock> KpiDistSpeedText;
	TSharedPtr<STextBlock> KpiDurationSubText;

	// Module 01: Trajectory chart / transparent live 3D window
	TSharedPtr<STextBlock> TrajTitleText;
	TSharedPtr<STextBlock> TrajLegendWarnText;
	TSharedPtr<STextBlock> TrajLegendViolText;
	TSharedPtr<SButton> TrajModeBtn;
	TSharedPtr<STextBlock> TrajModeBtnText;
	TSharedPtr<SHoloTrajectoryPlot> TrajectoryPlot;

	// Module 02: 4-dim score bars & kinematic limits
	TSharedPtr<STextBlock> BarSafetyVal;
	TSharedPtr<SBorder> BarSafetyColor;
	TSharedPtr<STextBlock> BarComplianceVal;
	TSharedPtr<SBorder> BarComplianceColor;
	TSharedPtr<STextBlock> BarComfortVal;
	TSharedPtr<SBorder> BarComfortColor;
	TSharedPtr<STextBlock> BarEfficiencyVal;
	TSharedPtr<SBorder> BarEfficiencyColor;

	TSharedPtr<STextBlock> LimTtcText;
	TSharedPtr<STextBlock> LimThwText;
	TSharedPtr<STextBlock> LimCteText;
	TSharedPtr<STextBlock> LimDecelText;
	TSharedPtr<STextBlock> LimJerkText;

	// Module 03: Telemetry dual-curve chart
	TSharedPtr<STextBlock> TelemetryTitleText;
	TSharedPtr<SHoloTelemetryPlot> TelemetryPlot;

	// Module 04: Event table & filters
	TSharedPtr<SButton> FilterAllBtn;
	TSharedPtr<SButton> FilterWarnBtn;
	TSharedPtr<SButton> FilterViolBtn;
	TSharedPtr<SButton> FilterSysBtn;
	TSharedPtr<STextBlock> FilterAllText;
	TSharedPtr<STextBlock> FilterWarnText;
	TSharedPtr<STextBlock> FilterViolText;
	TSharedPtr<STextBlock> FilterSysText;
	TSharedPtr<SVerticalBox> EventListBox;

	// Preview modal & toast
	TSharedPtr<SWidget> PreviewModal;
	TSharedPtr<STextBlock> PreviewTitleText;
	TSharedPtr<STextBlock> PreviewBodyText;
	TSharedPtr<SBorder> ToastBorder;
	TSharedPtr<STextBlock> ToastText;
};
