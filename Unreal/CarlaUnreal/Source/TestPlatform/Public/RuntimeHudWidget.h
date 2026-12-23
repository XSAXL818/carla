#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "TestPlatformApi.h"
#include "RuntimeHudWidget.generated.h"

class UBorder;
class UEditableTextBox;
class UHorizontalBox;
class UImage;
class UOverlay;
class UProgressBar;
class UScrollBox;
class UTextBlock;
class UTexture;
class UVerticalBox;
class UWidget;
class UWidgetTree;
class UWrapBox;

/**
 * A weather quick-switch chip in the runtime HUD right drawer (Card 04).
 * Carries the catalog WeatherId and forwards clicks via a native delegate.
 */
UCLASS()
class TESTPLATFORM_API URuntimeWeatherChipButton : public UButton
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD")
	FString WeatherId;

	DECLARE_DELEGATE_OneParam(FOnRuntimeWeatherClicked, const FString& /*WeatherId*/);
	FOnRuntimeWeatherClicked OnRuntimeWeatherClicked;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	UFUNCTION()
	void HandleClicked();
};

/**
 * A 1-click camera view thumbnail micro-card button in the bottom-center 7-view dock.
 */
UCLASS()
class TESTPLATFORM_API URuntimeViewCardButton : public UButton
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD")
	int32 ViewIndex = 0;

	DECLARE_DELEGATE_OneParam(FOnRuntimeViewClicked, int32 /*ViewIndex*/);
	FOnRuntimeViewClicked OnRuntimeViewClicked;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	UFUNCTION()
	void HandleClicked();
};

/**
 * A quick-prompt chip button inside the AI Copilot tab of the left drawer (Card 01).
 */
UCLASS()
class TESTPLATFORM_API URuntimeQuickChipButton : public UButton
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD")
	FString PromptText;

	DECLARE_DELEGATE_OneParam(FOnRuntimeQuickPromptClicked, const FString& /*PromptText*/);
	FOnRuntimeQuickPromptClicked OnRuntimeQuickPromptClicked;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	UFUNCTION()
	void HandleClicked();
};

/**
 * Snapshot of live runtime state pushed by FTestPlatformHoloHost into URuntimeHudWidget.
 */
struct FRuntimeHudSnapshot
{
	FSessionStatus Status;
	FString AlgoName;
	FString ActiveWeatherId;
	bool bShowRoute = true;
	FString RendererId = TEXT("racing");
	int32 CameraMode = 0; // 0=3RD, 1=1ST, 2=BEV, 3=AD-120, 4=3CH PIP, 5=LiDAR, 6=SEG
	bool bStopping = false;
};

/**
 * C++ base class for the CARLA TestPlatform Runtime HUD (WBP_CarlaRuntimeHud).
 *
 * Layout aligned with Docs/CARLA-HOLO-STYLE-GUIDE.md (Variant A):
 * - Top Floating Bar: 40px centered chamfered single-line bar (T_HoloInspectBar
 *   aesthetic), zero sidebar toggle buttons inside the bar.
 * - Left Collapsible Drawer (01/ 智驾监控舱): Inner-edge collapse handle + light-glass
 *   2-tab panel (AI 智驾助手 + 实时事件).
 * - Right Collapsible Drawer (Modular 3-Card Stack): Inner-edge collapse handle +
 *   02/ 核心驾驶仪表, 03/ OnSite 遥测, 04/ 环境与气象.
 * - Bottom-Center 7-View Thumbnail Micro-Card Bar: Flat 1-click camera switcher
 *   (3RD, 1ST, BEV, AD-120°, 3CH PIP, LiDAR, SEG), zero popup.
 * - Central 3D Viewport: Completely clear (SelfHitTestInvisible), zero dynamic frame.
 * - End-of-Run Modal: Minimal chamfered obsidian-glass "测试已结束" handoff modal.
 */
UCLASS(Blueprintable)
class TESTPLATFORM_API URuntimeHudWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	// ---- Top Floating Bar (Variant A, 40px centered) --------------------- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UBorder> TopBarBorder;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UBorder> RunStatePill;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> RunStateText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> SessionMetaText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TopClockText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnToggleLeftDrawer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> ToggleLeftDrawerLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnToggleRightDrawer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> ToggleRightDrawerLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnToggleRoute;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> ToggleRouteLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnCycleRenderer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> CycleRendererLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnCycleCamera;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> CycleCameraLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnTogglePause;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TogglePauseLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnReturnConfig;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnStopRun;

	// ---- Left Collapsible Drawer (01/ 智驾监控舱: AI Copilot + Events) ---- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> LeftDrawerContainer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> LeftDrawerPanel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnTabCopilot;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TabCopilotLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UBorder> TabCopilotUnderline;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnTabEvents;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TabEventsLabel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UBorder> TabEventsUnderline;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> CopilotTabContent;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> CopilotAdviceText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UScrollBox> CopilotChatScrollBox;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UVerticalBox> CopilotChatListBox;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UEditableTextBox> CopilotInputBox;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnCopilotSend;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> EventsTabContent;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnEventFilterAll;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnEventFilterWarn;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnEventFilterSys;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> EventCountText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UScrollBox> EventScrollBox;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UVerticalBox> EventListBox;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> EventEmptyText;

	// ---- Right Collapsible Drawer (02/ 仪表 + 03/ 遥测 + 04/ 气象) -------- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> RightDrawerContainer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> RightDrawerPanel;

	// Card 02: Core Driving Gauge
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> SpeedValueText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> GearValueText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UProgressBar> SpeedProgressBar;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> SimTimeText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UProgressBar> TimeProgressBar;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> ThrottleValueText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UProgressBar> ThrottleProgressBar;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> BrakeValueText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UProgressBar> BrakeProgressBar;

	// Card 03: OnSite Telemetry
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetryTickText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetrySyncText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetryTrafficText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetryRouteText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetrySteerText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> TelemetryEventsMetricText;

	// Card 04: Environment & Weather
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWrapBox> WeatherChipsBox;

	// ---- Bottom-Center 7-View Thumbnail Micro-Card Bar ------------------- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> BottomGaugePanel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UHorizontalBox> ViewCardsRow;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> BottomStatusText;

	// ---- Multi-View Sensor Feeds (4CH Surround / LiDAR / SEG) ------------ //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UImage> SegFullViewImage;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> PipStripContainer;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UImage> PipImageFront;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UImage> PipImageRear;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UImage> PipImageLeft;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UImage> PipImageRight;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> BevOrientBar;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnBevUp;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnBevRight;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnBevDown;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnBevLeft;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> SensorModeBanner;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> SensorModeBannerText;

	// ---- Stop Confirmation Modal ----------------------------------------- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> StopConfirmOverlay;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnStopConfirmCancel;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnStopConfirmReturnConfig;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnStopConfirmYes;

	// ---- Simple Test-Finished Modal (Pre-Evaluation Handoff) ------------- //
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UWidget> FinishedModalOverlay;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> FinishedTitleText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> FinishedSummaryText;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnFinishedReturnConfig;

	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|RuntimeHUD", meta = (BindWidgetOptional))
	TObjectPtr<UButton> BtnFinishedDismiss;

	// ---- Data In --------------------------------------------------------- //
	void UpdateLiveState(const FRuntimeHudSnapshot& Snapshot);
	void SetWeatherCatalog(const TArray<FWeatherInfo>& InPresets, const FString& ActiveWeatherId);
	void UpdateEvents(const TArray<FSessionEventItem>& InEvents);
	void AppendCopilotMessage(const FString& RoleLabel, const FString& Message, bool bIsUser);
	void SetRuntimeSensorFeeds(UTexture* CamFront, UTexture* CamRear, UTexture* CamLeft,
		UTexture* CamRight, UTexture* SegTex, int32 LidarPoints, int32 LidarTotalPoints);

	/** Show the simple test-finished modal when a run concludes. */
	void ShowFinishedModal(const FSessionStatus& FinalStatus);
	void HideFinishedModal();
	bool IsFinishedModalVisible() const { return bFinishedModalVisible; }
	void ShowStopConfirmModal();
	void HideStopConfirmModal();
	bool IsStopConfirmVisible() const { return bStopConfirmVisible; }

	/**
	 * Builds the complete default holographic Runtime HUD widget tree inside Tree.
	 * Shared by both UTestPlatformWidgetBuilder (WBP_CarlaRuntimeHud asset
	 * scaffolder) and the runtime fallback when no WBP asset exists yet.
	 */
	static void PopulateDefaultWidgetTree(UWidgetTree* Tree);

	// ---- Events Out (consumed by FTestPlatformHoloHost) ------------------ //
	DECLARE_DELEGATE(FOnHudAction);
	DECLARE_DELEGATE_OneParam(FOnHudWeatherSelected, const FString& /*WeatherId*/);
	DECLARE_DELEGATE_OneParam(FOnHudCameraModeSelected, int32 /*CameraMode*/);
	DECLARE_DELEGATE_OneParam(FOnHudBevOrientSelected, int32 /*OrientIndex*/);
	DECLARE_DELEGATE_OneParam(FOnHudCopilotQuery, const FString& /*Query*/);

	FOnHudAction OnTogglePause;
	FOnHudAction OnReturnToConfig;
	FOnHudAction OnStopRun;
	FOnHudAction OnStopAndReturnConfig;
	FOnHudAction OnToggleRouteHint;
	FOnHudAction OnCycleRenderer;
	FOnHudAction OnCycleCamera;
	FOnHudCameraModeSelected OnSelectCameraMode;
	FOnHudBevOrientSelected OnSelectBevOrient;
	FOnHudWeatherSelected OnSelectWeather;
	FOnHudCopilotQuery OnCopilotQuery;
	FOnHudAction OnFinishedReturnConfig;
	FOnHudAction OnFinishedDismiss;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeConstruct() override;

private:
	void BindNamedWidgetsFromTree();
	void BindButtonDelegates();
	void RefreshDrawerVisibility();
	void RefreshLeftTabState();
	void RefreshEventFilterButtons();
	void RebuildWeatherChips();
	void RebuildEventRows();
	void RebuildViewCards();
	void SubmitCopilotPrompt(const FString& Prompt);

	UFUNCTION()
	void HandleToggleLeftDrawer();

	UFUNCTION()
	void HandleToggleRightDrawer();

	UFUNCTION()
	void HandleSelectTabCopilot();

	UFUNCTION()
	void HandleSelectTabEvents();

	UFUNCTION()
	void HandleEventFilterAll();

	UFUNCTION()
	void HandleEventFilterWarn();

	UFUNCTION()
	void HandleEventFilterSys();

	UFUNCTION()
	void HandleCopilotSend();

	UFUNCTION()
	void HandleCopilotTextCommitted(const FText& Text, ETextCommit::Type CommitMethod);

	UFUNCTION()
	void HandleToggleRoute();

	UFUNCTION()
	void HandleCycleRenderer();

	UFUNCTION()
	void HandleCycleCamera();

	UFUNCTION()
	void HandleBevUp();

	UFUNCTION()
	void HandleBevRight();

	UFUNCTION()
	void HandleBevDown();

	UFUNCTION()
	void HandleBevLeft();

	void RefreshBevOrientButtons();
	void RefreshCameraOverlayVisibility();

	UFUNCTION()
	void HandleTogglePause();

	UFUNCTION()
	void HandleReturnConfig();

	UFUNCTION()
	void HandleStopRun();

	UFUNCTION()
	void HandleStopConfirmCancel();

	UFUNCTION()
	void HandleStopConfirmReturnConfig();

	UFUNCTION()
	void HandleStopConfirmYes();

	UFUNCTION()
	void HandleFinishedReturnConfig();

	UFUNCTION()
	void HandleFinishedDismiss();

	void HandleWeatherChipClicked(const FString& WeatherId);
	void HandleViewCardClicked(int32 ViewIndex);
	void HandleQuickPromptClicked(const FString& PromptText);

	bool bDelegatesBound = false;
	bool bLeftDrawerOpen = true;
	bool bRightDrawerOpen = true;
	int32 ActiveLeftTab = 0;     // 0=AI 智驾助手, 1=实时事件
	int32 ActiveEventFilter = 0; // 0=全部, 1=告警, 2=系统
	int32 ActiveCameraMode = 0;  // 0=3RD, 1=1ST, 2=BEV, 3=4CH, 4=LiDAR, 5=SEG
	int32 ActiveBevOrient = 0;   // 0=Up, 1=Right, 2=Down, 3=Left
	bool bFinishedModalVisible = false;
	bool bStopConfirmVisible = false;
	int8 LastPauseBtnVisualState = -1; // -1=unset, 0=running, 1=paused

	FRuntimeHudSnapshot LastSnapshot;
	TArray<FWeatherInfo> CachedWeatherPresets;
	FString CachedActiveWeatherId;
	TArray<FSessionEventItem> CachedEvents;
};
