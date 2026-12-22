#include "STestPlatformUI.h"

#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "ImageUtils.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"
#include "TestPlatformBackendStartState.h"
#include "ConfigPageWidget.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "TestPlatformUiStyle.h"

#define LOCTEXT_NAMESPACE "TestPlatformUI"

DEFINE_LOG_CATEGORY_STATIC(LogTestPlatformUI, Log, All);

namespace
{
	// ---- palette + metrics: UTestPlatformSettings > Panel UI (phase A of
	// Docs/UI-MIGRATION-BRIEF.md). Ui() is the one snapshot every widget below
	// reads, so a size, spacing or colour change is an ini edit instead of a
	// recompile. The defaults in the settings class are the literals these
	// names used to be, so a panel that overrides nothing is unchanged.
	const TestPlatformUi::FMetrics& Ui() { return TestPlatformUi::Metrics(); }

	// A tick rate as few glyphs as possible: 20.0 -> "20", 5.327 -> "5.3". Used by
	// the sync chip's measured / target pair, where a long string would push the
	// chip out of the top bar.
	FString FormatHz(float Hz)
	{
		const float Rounded = FMath::RoundToFloat(Hz);
		return FMath::IsNearlyEqual(Hz, Rounded, 0.05f)
			? FString::Printf(TEXT("%d"), FMath::RoundToInt(Rounded))
			: FString::Printf(TEXT("%.1f"), Hz);
	}

	// ---- route renderer: three values, one order -----------------------------
	// The backend owns the setting (`renderer` in /route/width, three values);
	// both the config chips and the run-bar button walk this same order, so the
	// button can never send a value the chips do not show.
	const TCHAR* const RouteRendererValues[] = { TEXT("mesh"), TEXT("racing"), TEXT("debug") };

	FString NextRouteRenderer(const FString& Current)
	{
		int32 Index = 0;
		for (int32 Candidate = 0; Candidate < UE_ARRAY_COUNT(RouteRendererValues); ++Candidate)
		{
			if (Current == RouteRendererValues[Candidate])
			{
				Index = Candidate;
				break;
			}
		}
		return RouteRendererValues[(Index + 1) % UE_ARRAY_COUNT(RouteRendererValues)];
	}

	FString RouteRendererLabel(const FString& Renderer)
	{
		if (Renderer == TEXT("racing"))
		{
			return TEXT("渲染：赛车线");
		}
		if (Renderer == TEXT("debug"))
		{
			return TEXT("渲染：线条");
		}
		return TEXT("渲染：几何");
	}

	// Brushes and button skins come from the shared style module, so the UMG
	// cards paint with the very same objects (see TestPlatformUiStyle.h).
	using TestPlatformUi::Brush;

	const FButtonStyle& BtnChipIdle()
	{
		static FButtonStyle Style = TestPlatformUi::ChipButtonStyle(false);
		return Style;
	}

	const FButtonStyle& BtnChipOn()
	{
		static FButtonStyle Style = TestPlatformUi::ChipButtonStyle(true);
		return Style;
	}

	const FButtonStyle& BtnGhost()
	{
		static FButtonStyle Style = TestPlatformUi::GhostButtonStyle();
		return Style;
	}

	const FButtonStyle& BtnPrimary()
	{
		static FButtonStyle Style = TestPlatformUi::PrimaryButtonStyle();
		return Style;
	}

	const FButtonStyle& BtnCard()
	{
		static FButtonStyle Style = TestPlatformUi::ChipButtonStyle(false);
		return Style;
	}

	/** The panel's font at a prototype size. TestPlatformUi applies the type
	 *  scale from the settings, so the sizes stay prototype-relative. */
	FSlateFontInfo F(int32 Size = 11, bool bBold = false)
	{
		return TestPlatformUi::Font(Size, bBold);
	}

	TSharedRef<SWidget> Text(const FString& Value, int32 Size = 11, bool bBold = false,
		const FLinearColor& Color = Ui().Text)
	{
		return SNew(STextBlock)
			.Text(FText::FromString(Value))
			.Font(F(Size, bBold))
			.ColorAndOpacity(FSlateColor(Color));
	}

	/** Hover text for the weather card's title row: the unit / range of every
	 *  custom weather field and how it maps onto carla.WeatherParameters.
	 *
	 *  Ranges are copied verbatim from Platform/backend/app/catalog.py
	 *  WEATHER_CUSTOM_KEYS (:159-178) so the hint cannot drift from the schema
	 *  the backend validates against. The CARLA side is the 0..100 scale this
	 *  fork actually uses, not the 0..1 of upstream CARLA: weather.yml calls
	 *  cloudiness/precipitation/... "0 to 100", LibCarla's presets carry
	 *  ClearNoon cloudiness = 5.0 / HardRainNoon = 100.0
	 *  (LibCarla/source/carla/rpc/WeatherParameters.cpp:16,21) and
	 *  FWeatherParameters clamps those fields to 0..100
	 *  (Plugins/Carla/Source/Carla/Weather/WeatherParameters.h:16-47). Panel
	 *  percent therefore goes to CARLA unchanged -- there is no /100 step.
	 *
	 *  The panel's own slider block (see MakeWeatherCustomCard) renders one row per
	 *  schema entry, so this card-title hint stays a summary of the unit mapping
	 *  rather than the only description of the knobs. */
	FString WeatherUnitTooltip()
	{
		TArray<FString> Lines;
		Lines.Add(TEXT("自定义天气参数：面板单位与 carla.WeatherParameters 同量纲，同值直接使用（无需换算）"));
		Lines.Add(TEXT(""));
		Lines.Add(TEXT("云量 cloudiness：0–100 % → carla.WeatherParameters.cloudiness 0.0–100.0"));
		Lines.Add(TEXT("降水 precipitation：0–100 % → carla.WeatherParameters.precipitation 0.0–100.0"));
		Lines.Add(TEXT("路面积水 precipitation_deposits：0–100 % → carla.WeatherParameters.precipitation_deposits 0.0–100.0"));
		Lines.Add(TEXT("湿滑 wetness：0–100 % → carla.WeatherParameters.wetness 0.0–100.0"));
		Lines.Add(TEXT("风速 wind_intensity：0–100 % → carla.WeatherParameters.wind_intensity 0.0–100.0"));
		Lines.Add(TEXT("雾浓度 fog_density：0–100 % → carla.WeatherParameters.fog_density 0.0–100.0"));
		Lines.Add(TEXT("沙尘 dust_storm：0–100 % → carla.WeatherParameters.dust_storm 0.0–100.0"));
		Lines.Add(TEXT("太阳高度角 sun_altitude_angle：−90–90 ° → carla.WeatherParameters.sun_altitude_angle −90.0–90.0（度）"));
		Lines.Add(TEXT("太阳方位角 sun_azimuth_angle：−180–180 °（面板）→ carla.WeatherParameters.sun_azimuth_angle（度；CARLA 文档为 0–360，UE 上限 360，负值反向计数）"));
		Lines.Add(TEXT(""));
		Lines.Add(TEXT("注：CARLA 1.0 / UE 5.8 起这些字段是 0–100 的百分比（FWeatherParameters 上限 100），"));
		Lines.Add(TEXT("不再是旧版 0..1；面板值 ÷ 100 的换算法不适用。"));
		return FString::Join(Lines, TEXT("\n"));
	}

	/** Text() plus wrapping at a fixed width. Only the long hint paragraphs use
	 *  this: Text() stays single-line, so enabling wrap here cannot reflow the
	 *  rest of the panel. AutoWrapText additionally honours a narrower
	 *  allotment, which keeps the text inside the column if the scroll box ever
	 *  grows a scrollbar. */
	TSharedRef<SWidget> WrappedText(const FString& Value, float WrapWidth, int32 Size = 11,
		bool bBold = false, const FLinearColor& Color = Ui().Text)
	{
		return SNew(STextBlock)
			.Text(FText::FromString(Value))
			.Font(F(Size, bBold))
			.ColorAndOpacity(FSlateColor(Color))
			.WrapTextAt(WrapWidth)
			.AutoWrapText(true);
	}

	// Number formatting lives in the shared style module: the UMG slider rows
	// print the same values as the Slate ones.
	using TestPlatformUi::DecimalsForStep;
	using TestPlatformUi::FormatParamNumber;

	TSharedRef<SWidget> Spacer(float Amount = 1.f)
	{
		return SNew(SSpacer).Size(FVector2D(Amount, 1.f));
	}

	/**
	 * A config region that becomes read-only while a session runs.
	 *
	 * Disabling the container is what actually blocks the input: Slate's hit test
	 * truncates the widget path at the first disabled ancestor
	 * (FHittestGrid::GetBubblePath), so no button inside it can be clicked. That is
	 * the part that matters -- a control that looks live but ignores clicks is
	 * worse than one that is visibly locked, and the 运行中 · 配置已锁定 hint above
	 * the bottom bar says which state the panel is in.
	 */
	TSharedRef<SWidget> Lockable(TSharedRef<SWidget> Child, TAttribute<bool> bLocked)
	{
		return SNew(SBox)
			.IsEnabled_Lambda([bLocked]() { return !bLocked.Get(); })
			[
				Child
			];
	}
}

// ---------------------------------------------------------------------- //
// construct
// ---------------------------------------------------------------------- //
void STestPlatformUI::Construct(const FArguments& InArgs)
{
	Api = MakeShared<FTestPlatformApi>();
	ConstructedAt = FPlatformTime::Seconds();
	LastTickRefreshAt = ConstructedAt;
	LastCatalogAttemptAt = ConstructedAt;
	// First attempt: usually fails when the backend is not up yet. TickRefresh
	// retries it as soon as /health starts answering, so the panel adopts a
	// backend it did not have at construction (see the retry in TickRefresh).
	Api->LoadCatalog();

	ChildSlot
	[
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SOverlay::Slot()
		[
			SNew(SVerticalBox)
			.Visibility_Lambda([this]()
			{
				return bUIVisible ? EVisibility::Visible : EVisibility::Collapsed;
			})
			// The top bar (status chips) never collapses while the panel is up: it
			// is the part of the panel a running session keeps on screen.
			+ SVerticalBox::Slot().AutoHeight()[MakeTopBar()]
			// The run bar: only while a session runs (see MakeRunBar).
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return RunBarVisibility(); })
				[MakeRunBar()]
			]
			// The gate the config page hides behind: it owns the config area's
			// space until the backend answers and its catalog is loaded (see
			// MakeBackendGate and TestPlatformBackendStartState.h). Mutually
			// exclusive with the config area below -- both ask ConfigVisibility.
			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return GateVisibility(); })
				[MakeBackendGate()]
			]
			// The config area: the left/right columns and the mid-lower cards.
			// Collapsed as a unit during a run (F1), which is what used to happen
			// to the *whole* panel -- taking the 停止 button with it.
			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return ConfigVisibility(); })
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SBox).WidthOverride(Ui().LeftColumnWidth)[MakeLeftColumn()]
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					[
						MakeCenterOverlays()
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SBox).WidthOverride(Ui().RightColumnWidth)[MakeRightColumn()]
					]
				]
			]
			// 运行中 · 配置已锁定: the full panel is back during a run and every
			// config control is read-only, so this says why.
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return RunLockHintVisibility(); })
				[MakeRunLockHint()]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return BottomBarVisibility(); })
				[MakeBottomBar()]
			]
		]
		// loading overlay
		+ SOverlay::Slot()
		[
			SAssignNew(LoadingBox, SBox)
			.Visibility(EVisibility::Collapsed)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				MakeLoadingOverlay()
			]
		]
	];

	RegisterActiveTimer(0.25f,
		FWidgetActiveTimerDelegate::CreateSP(this, &STestPlatformUI::TickRefresh));
	SetStatus(LOCTEXT("Ready", "就绪：选地图与参数，然后进入 CARLA 世界").ToString());
	UpdateChrome();
}

TSharedRef<SWidget> STestPlatformUI::Card(TSharedRef<SWidget> Body)
{
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Panel))
		.Padding(Ui().CardPaddingMargin())
		[
			SNew(SBorder)
			.BorderImage(&Brush(Ui().Card))
			.Padding(Ui().CardPaddingMargin())
			[
				Body
			]
		];
}

TSharedRef<SWidget> STestPlatformUI::NumberedTitle(const FString& Number, const FString& Title,
	const FString& Aside)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(&Brush(FLinearColor(0.086f, 0.318f, 0.267f, 1.f)))
			.Padding(FMargin(5.f, 1.f))
			[
				Text(Number, 10, true, Ui().Accent)
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(7.f, 0.f, 0.f, 0.f))
		[
			Text(Title, 13, true)
		]
		+ SHorizontalBox::Slot().FillWidth(1.f)[Spacer()]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			Text(Aside, 10, false, Ui().Dim)
		];
}

// ---------------------------------------------------------------------- //
// top bar
// ---------------------------------------------------------------------- //
TSharedRef<SWidget> STestPlatformUI::MakeTopBar()
{
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Shell))
		.Padding(FMargin(14.f, 8.f))
		[
			SNew(SHorizontalBox)
			// brand
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(&Brush(FLinearColor(0.100f, 0.420f, 0.350f, 1.f)))
				.Padding(FMargin(7.f, 4.f))
				[Text(TEXT("AA"), 11, true, Ui().Ink)]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(9.f, 0.f, 0.f, 0.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("CARLA 自动驾驶测试平台"), 14, true)]
				+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("场景配置器 · 运行时"), 9, false, Ui().Dim)]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)[Spacer()]
			// status chips
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				SNew(SBorder).BorderImage(&Brush(Ui().Card)).Padding(FMargin(8.f, 4.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[SAssignNew(ServerDot, SBorder).BorderImage(&Brush(Ui().Dim)).Padding(FMargin(3.f, 3.f))]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
					[
						// no address is known before the first /health answer, and
						// inventing one would be a lie the state no longer covers
						SAssignNew(ServerChipText, STextBlock).Text(FText::FromString(TEXT("服务器 — · 未知")))
						.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
					]
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				// Tick liveness. Three questions live in this bar and they are not
				// the same one: 服务器 is "does the RPC endpoint answer", 健康 is
				// "is the world that should tick still ticking", fps is "is this
				// process drawing". A suspended editor keeps its RPC connection
				// and stops ticking, which is exactly the state the old bar called
				// healthy. The chip cannot repaint during the freeze -- it is
				// Slate on the game thread -- so its real product is the trace it
				// keeps afterwards; clicking it clears that trace.
				SAssignNew(HealthChipButton, SButton)
				.ButtonStyle(&BtnCard())
				.ContentPadding(FMargin(8.f, 4.f))
				.OnClicked_Lambda([this]()
				{
					// Clearing is an explicit act: the operator saw the number.
					// A timeout would delete the evidence while nobody looks, and
					// clearing on session end would delete it exactly when the run
					// ends and the bar is read again (see RecordTickInterruption).
					if (Api.IsValid() && Api->HasTickInterruption())
					{
						Api->ClearTickInterruption();
						UpdateChrome();
					}
					return FReply::Handled();
				})
				[
					SAssignNew(HealthChipText, STextBlock)
					.Text(FText::FromString(TEXT("健康 · 检测中")))
					.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Dim))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				SAssignNew(SessionChipText, STextBlock).Text(FText::FromString(TEXT("会话 · 未开始")))
				.Font(F(10, true)).ColorAndOpacity(FSlateColor(Ui().Muted))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
			[
				SNew(SBorder).BorderImage(&Brush(Ui().Card)).Padding(FMargin(8.f, 4.f))
				[
					// Painted by UpdateChrome from the backend's own report of the
					// clock (sync_mode / fixed_delta / sync_lost). It used to be a
					// constant "20 Hz", which outlived the session it described.
					SAssignNew(SyncChipText, STextBlock).Text(FText::FromString(TEXT("同步模式 · —")))
					.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Dim))
				]
			]
			// Live frame rate. Sits next to the sync chip because the two answer the
			// same question at different levels: 同步模式 is the clock the backend
			// asked for, this is the rate the process actually renders at. They
			// disagree when the simulator is slower than the renderer (or the other
			// way round), and that gap is the point of showing both.
			//
			// The top bar is the only region visible in all three layouts (config,
			// run, expanded), so the readout is never hidden by the panel's own
			// state. Set by SetFrameRate; never rebuilt, only SetText.
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
			[
				SAssignNew(FpsChipBox, SBox)
				[
					SNew(SBorder).BorderImage(&Brush(Ui().Card)).Padding(FMargin(8.f, 4.f))
					[
						SAssignNew(FpsChipText, STextBlock)
						.Text(FText::FromString(TEXT("— fps")))
						.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
					]
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				SNew(SButton).ButtonStyle(&BtnGhost()).ContentPadding(FMargin(14.f, 6.f))
				// The catalog cannot be reloaded under a live run: the lists it
				// would rebuild are the locked config controls.
				.IsEnabled_Lambda([this]() { return !IsConfigLocked(); })
				.OnClicked_Lambda([this]() { ReloadCatalog(); return FReply::Handled(); })
				[Text(LOCTEXT("Preset", "载入预设").ToString(), 11)]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SButton).ButtonStyle(&BtnPrimary()).ContentPadding(FMargin(16.f, 7.f))
				// One handler, but the label and the action agree: outside a run it
				// enters the world (LoadSelectedMap + StartSessionNow), and that is
				// the only thing this button does. It used to say 「运行中 · 返回配置」
				// while calling StopSessionNow().
				//
				// During a run it is *collapsed*, because the verb it would show is
				// the run bar's: while bRunMode it relabelled itself to
				// ReturnLabel() and called SetRunExpanded -- byte for byte what the
				// run bar's 「返回配置」 / 「收起配置」 already does, one row below it.
				// Two buttons, same label, same action, same screen is not a second
				// entry point, it is the same entry point twice; and it made the
				// panel's most prominent slot mean "start a run" in one state and
				// "toggle a view" in the other. The run bar owns every run-time
				// verb, so the toggle lives there and only there.
				.Visibility_Lambda([this]()
				{
					return bRunMode ? EVisibility::Collapsed : EVisibility::Visible;
				})
				.IsEnabled_Lambda([this]() { return !bStopping; })
				.OnClicked_Lambda([this]() { OnPrimaryClicked(); return FReply::Handled(); })
				[
					SAssignNew(PrimaryTopLabel, STextBlock)
					.Text(LOCTEXT("Enter", "进入 CARLA 世界 →"))
					.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Ink))
				]
			]
		];
}

// ---------------------------------------------------------------------- //
// run mode: the minimal visible state a running session keeps
// ---------------------------------------------------------------------- //
EVisibility STestPlatformUI::ConfigVisibility() const
{
	// The whole config screen (left/right columns + the mid-lower cards) is what
	// a run collapses -- not the panel itself. Collapsing the panel took the 停止
	// button with it, which is why the only way to stop a run used to be the HTTP
	// API (UI-REVIEW F1).
	if (!bUIVisible)
	{
		return EVisibility::Collapsed;
	}
	// The gate owns this space while the backend cannot serve a catalog: every
	// list on this screen is the backend's, so showing it early shows empty
	// lists that read as an empty project.
	if (GateVisibility() == EVisibility::Visible)
	{
		return EVisibility::Collapsed;
	}
	return (bRunMode && !bRunExpanded) ? EVisibility::Collapsed : EVisibility::Visible;
}

EVisibility STestPlatformUI::GateVisibility() const
{
	// The 后端启动门. It is up from the first frame the panel is on screen, and
	// it lifts only on *both* halves of a working backend:
	//
	//   /health answers          the process is up
	//   the catalog is loaded    there is something to configure
	//
	// IsBackendReady() alone is not enough either way: it stays true after the
	// backend dies (nothing unreads the maps), and it is false for the whole
	// first second while /maps is being read -- so the pair is what the gate asks
	// for, and dropping either one gives a page that lies.
	//
	// A run is the one case that does not gate: the config area is locked there
	// and the top bar's 服务器 chip already reports the outage. A gate over a
	// driving session would be noise at the worst moment.
	if (!bUIVisible || bRunMode)
	{
		return EVisibility::Collapsed;
	}
	return (IsBackendReachable() && IsBackendReady()) ? EVisibility::Collapsed : EVisibility::Visible;
}

EVisibility STestPlatformUI::RunBarVisibility() const
{
	return (bUIVisible && bRunMode) ? EVisibility::Visible : EVisibility::Collapsed;
}

EVisibility STestPlatformUI::RunLockHintVisibility() const
{
	// Only worth saying when the full panel is actually on screen during a run;
	// with the config collapsed there is nothing to lock.
	return (bUIVisible && bRunMode && bRunExpanded) ? EVisibility::Visible : EVisibility::Collapsed;
}

EVisibility STestPlatformUI::BottomBarVisibility() const
{
	// The bottom bar is the *config screen's* footer: a status line plus
	// 「进入 CARLA 世界」. While a run is live the run bar carries both -- the
	// status line and every verb -- so this bar collapses as a whole.
	//
	// Collapsing the bar, rather than gating each control inside it, is what makes
	// the separation hold: previously the stop button was kept out of the config
	// screen with `Session.IsRunning() ? Visible : Collapsed` while the run bar was
	// already showing the same verb, so a run displayed the stop verb twice in a
	// row, and printed 「运行中 · …」 twice in two different formats.
	if (!bUIVisible)
	{
		return EVisibility::Collapsed;
	}
	// The gate carries its own verbs and its own status; 「进入 CARLA 世界」 is
	// meaningless before there is a catalog to enter the world with.
	if (GateVisibility() == EVisibility::Visible)
	{
		return EVisibility::Collapsed;
	}
	return bRunMode ? EVisibility::Collapsed : EVisibility::Visible;
}

FString STestPlatformUI::RunStatusLine() const
{
	// Everything here comes from the FSessionStatus the module already polls;
	// no new backend field, no new request.
	const int32 Total = FMath::Max(0, FMath::RoundToInt(Session.SimTime));
	const FString Clock = FString::Printf(TEXT("%02d:%02d"), Total / 60, Total % 60);
	if (bStopping)
	{
		return FString::Printf(TEXT("停止中… · %.1f km/h · %s · %d 事件"),
			Session.SpeedKmh, *Clock, Session.Events);
	}
	return FString::Printf(TEXT("运行中 · %.1f km/h · %s · %d 事件"),
		Session.SpeedKmh, *Clock, Session.Events);
}

FText STestPlatformUI::ReturnLabel() const
{
	// 「返回配置」 only ever re-shows the panel; it never touches the session.
	return bRunExpanded
		? LOCTEXT("CollapseConfig", "收起配置")
		: LOCTEXT("BackToConfig", "返回配置");
}

FText STestPlatformUI::StopLabel() const
{
	// The one place the verb is spelled. The button does exactly this and nothing
	// else -- POST /sessions/<id>/stop -- so the word is 停止, not 停止并导出:
	// there is no export step in the panel to name (the backend writes the run's
	// files when the session ends, whether the panel is involved or not).
	if (bStopping)
	{
		return LOCTEXT("StoppingLabel", "停止中…");
	}
	return bStopArmed
		? LOCTEXT("ConfirmStop", "确认停止？")
		: LOCTEXT("StopVerb", "停止");
}

void STestPlatformUI::SetRunExpanded(bool bExpanded)
{
	const bool bChanged = (bRunExpanded != bExpanded);
	bRunExpanded = bExpanded;
	// Collapsing the panel again is a pure view change: the session keeps running
	// and the camera keeps following it.
	if (bExpanded)
	{
		SetStatus(LOCTEXT("ConfigLocked",
			"运行中 · 配置已锁定（返回配置只切换显示，会话仍在运行；停止请用「停止」）").ToString());
	}
	if (bChanged)
	{
		// Which of the two run layouts is on screen is a fact the log should carry:
		// the bottom bar must be gone in *both* of them, and that is only checkable
		// if the layout transition is recorded rather than inferred from pixels.
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("run layout: %s (session state %s)"),
			bExpanded ? TEXT("config region re-shown, session still running")
				: TEXT("config region collapsed, run bar only"),
			*Session.State);
		GLog->Flush();
	}
	UpdateChrome();
}

void STestPlatformUI::SetSessionRunning(bool bRunning)
{
	const bool bChanged = bRunMode != bRunning;
	bRunMode = bRunning;
	if (!bRunning)
	{
		// Leaving run mode restores the config screen and drops any half-armed
		// stop confirmation, so a later run cannot inherit it.
		bRunExpanded = false;
		bStopArmed = false;
		bStopping = false;
		if (bChanged)
		{
			// The run-time status line is the run bar's and dies with it. Leaving
			// the last 「运行中 · …」 in StatusDetail printed it, stale, on the very
			// config screen the run had just returned to. A caller with a better
			// fact (StopSessionNow knows the session id, the poll knows the state)
			// overwrites this immediately after.
			SetStatus(LOCTEXT("RunEnded", "运行已结束，配置已解锁").ToString());
			// The run reported the whole screen as free; the config layout must take
			// that back, or the overview stays framed for a screen the operator is
			// no longer looking at (observed: after a run ended the backend still
			// held {0,0,1,1} and framed the route into the full screen, i.e. the
			// cards covered it again -- the exact defect this round fixes).
			//
			// Re-publishing the *cached* catcher rect, not waiting for the next
			// measurement: the catcher only reports when its own geometry changes,
			// and after a run it comes back at exactly the size it left at, so no
			// change would ever arrive.
			if (bHasCatcherRect)
			{
				PublishViewRect(CachedCatcherRect, CachedCatcherViewport);
			}
			else
			{
				// Nothing measured yet: allow the next paint to report even if the
				// geometry happens to equal the last value.
				bViewRectReported = false;
			}
		}
	}
	else if (bChanged)
	{
		// Entering a run always starts collapsed: the world gets the screen.
		bRunExpanded = false;
		bStopArmed = false;
		// The panel is collapsed, so the free 3D area is the whole screen. Sent
		// from here rather than measured, because the catcher is collapsed with
		// the rest of the config layout and its geometry stops being painted.
		ReportFullViewRect();
	}
	UpdateChrome();
}

void STestPlatformUI::SetSessionStopping(bool bInStopping)
{
	if (bStopping == bInStopping)
	{
		return;
	}
	bStopping = bInStopping;
	if (bInStopping)
	{
		bStopArmed = false;
	}
	UpdateChrome();
}

void STestPlatformUI::TickStopConfirm()
{
	if (!bStopArmed)
	{
		return;
	}
	if (FPlatformTime::Seconds() - StopArmedAt >= StopConfirmSeconds)
	{
		// The confirmation expired without a second click: back to the plain verb.
		bStopArmed = false;
		UpdateChrome();
	}
}

void STestPlatformUI::OnStopClicked()
{
	if (bStopping)
	{
		return;
	}
	if (!bStopArmed)
	{
		// No modal: the button itself is the dialog. A second click within
		// StopConfirmSeconds is the confirmation, so a stray click cannot end a run.
		bStopArmed = true;
		StopArmedAt = FPlatformTime::Seconds();
		SetStatus(LOCTEXT("StopArmed",
			"再点一次「确认停止？」结束本次运行（3 秒内有效）").ToString(), true);
		return;
	}
	bStopArmed = false;
	StopSessionNow();
}

TSharedRef<SWidget> STestPlatformUI::MakeRunBar()
{
	// 48 px of always-visible run controls: what is happening, and the only two
	// verbs that are legal while it happens.
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Panel))
		.Padding(FMargin(14.f, 7.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 10.f, 0.f))
			[
				SNew(SBorder)
				.BorderImage(&Brush(FLinearColor(0.086f, 0.318f, 0.267f, 1.f)))
				.Padding(FMargin(7.f, 3.f))
				[Text(LOCTEXT("RunTag", "运行").ToString(), 10, true, Ui().Accent)]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SAssignNew(RunBarText, STextBlock)
				.Text(FText::FromString(TEXT("运行中 · —")))
				.Font(F(11, true))
				.ColorAndOpacity(FSlateColor(Ui().Text))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				// 路径提示: the run bar's view verb for the route. Same handler as
				// the config chip and the same backend field, so a run can hide the
				// hint for a clean capture without leaving the world.
				SNew(SButton)
				.ButtonStyle(&BtnGhost())
				.ContentPadding(FMargin(12.f, 7.f))
				.OnClicked_Lambda([this]()
				{
					const bool bNew = !bShowRoute;
					bShowRoute = bNew;
					if (Api.IsValid() && !SessionId.IsEmpty())
					{
						Api->SetRoute(SessionId, bNew, true, FString(), nullptr);
					}
					RebuildRouteChips();
					if (RunRouteHintLabel.IsValid())
					{
						RunRouteHintLabel->SetText(FText::FromString(
							bNew ? TEXT("路径提示：开") : TEXT("路径提示：关")));
					}
					return FReply::Handled();
				})
				[
					SAssignNew(RunRouteHintLabel, STextBlock)
					.Text(FText::FromString(bShowRoute ? TEXT("路径提示：开") : TEXT("路径提示：关")))
					.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Text))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				// 渲染方式: the same three-renderer switch the config screen has,
				// so "this looks wrong, show me the old line" is one click
				// mid-run. mesh -> racing -> debug -> mesh.
				SNew(SButton)
				.ButtonStyle(&BtnGhost())
				.ContentPadding(FMargin(12.f, 7.f))
				.OnClicked_Lambda([this]()
				{
					const FString Next = NextRouteRenderer(RendererValue);
					RendererValue = Next;
					if (Api.IsValid())
					{
						Api->SetRouteRenderer(Next, nullptr);
					}
					RebuildRouteChips();
					if (RunRendererLabel.IsValid())
					{
						RunRendererLabel->SetText(FText::FromString(RouteRendererLabel(Next)));
					}
					return FReply::Handled();
				})
				[
					SAssignNew(RunRendererLabel, STextBlock)
					.Text(FText::FromString(RouteRendererLabel(RendererValue)))
					.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Text))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			.Padding(FMargin(8.f, 0.f, 8.f, 0.f))
			[
				// 返回配置: a view verb. It re-shows the full panel, keeps the
				// session running and locks the config controls.
				SNew(SButton)
				.ButtonStyle(&BtnGhost())
				.ContentPadding(FMargin(16.f, 7.f))
				.IsEnabled_Lambda([this]() { return !bStopping; })
				.OnClicked_Lambda([this]()
				{
					SetRunExpanded(!bRunExpanded);
					return FReply::Handled();
				})
				[
					SAssignNew(ReturnLabelText, STextBlock)
					.Text(LOCTEXT("BackToConfig", "返回配置"))
					.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Text))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				// 停止: the run bar's one destructive verb. It ends the session and
				// nothing else -- the backend writes the run's files on its way out,
				// so there is no panel-side export step for the label to promise.
				SNew(SButton)
				.ButtonStyle(&BtnPrimary())
				.ContentPadding(FMargin(18.f, 7.f))
				.IsEnabled_Lambda([this]() { return !bStopping; })
				.OnClicked_Lambda([this]()
				{
					OnStopClicked();
					return FReply::Handled();
				})
				[
					SAssignNew(StopLabelText, STextBlock)
					.Text(LOCTEXT("StopVerb", "停止"))
					.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Ink))
				]
			]
		];
}

TSharedRef<SWidget> STestPlatformUI::MakeRunLockHint()
{
	// The reason the config controls do not answer while the panel is back.
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Shell))
		.Padding(FMargin(14.f, 5.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				Text(LOCTEXT("RunLockHint", "运行中 · 配置已锁定").ToString(), 10, true, Ui().Warn)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			.Padding(FMargin(10.f, 0.f, 0.f, 0.f))
			[
				Text(LOCTEXT("RunLockWhy",
					"改地图会触发 preview_map 把世界换掉，所以运行期间六项配置只读；"
					"要改配置请先「停止」。").ToString(), 9, false, Ui().Dim)
			]
		];
}

// ---------------------------------------------------------------------- //
// left column: maps
// ---------------------------------------------------------------------- //
TSharedRef<SWidget> STestPlatformUI::MakeLeftColumn()
{
	// config control #1 (地图): locked while a run is live. Clicking a map card
	// calls preview_map, which swaps the world under the running session.
	return Lockable(
		SNew(SBorder)
		.BorderImage(&Brush(Ui().Panel))
		.Padding(FMargin(10.f, 10.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBorder).BorderImage(&Brush(Ui().Card)).Padding(FMargin(8.f, 4.f))
				[
					SAssignNew(SearchBox, SEditableTextBox)
					.HintText(LOCTEXT("Search", "搜索地图 / 标签…"))
					.Font(F(11))
					.OnTextChanged_Lambda([this](const FText& Value)
					{
						SearchFilter = Value.ToString();
						RebuildMapRows();
					})
				]
			]
			+ SVerticalBox::Slot().FillHeight(1.f).Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				[
					SAssignNew(MapRowsBox, SVerticalBox)
				]
			]
		],
		TAttribute<bool>::CreateLambda([this]() { return IsConfigLocked(); }));
}

TSharedRef<SWidget> STestPlatformUI::MapCard(const FMapInfo& Map, bool bSelected,
	TFunction<void()> OnClicked)
{
	const FString Stats = FString::Printf(TEXT("%d 条道路 · %d 个路口"), Map.Roads, Map.Junctions);
	const FString Presets = FString::Printf(TEXT("%d 条预设 · %d"),
		Map.Presets.Num(), Map.Roads);

	const FString ThumbUrl = FString::Printf(TEXT("/maps/%s/thumb.png?w=272&h=84&preset=%s"),
		*Map.Id,
		Map.Presets.Num() > 0 ? *Map.Presets[0].Id : TEXT("loop"));
	TSharedRef<SWidget> Art = SNew(SBox).HeightOverride(84.f);
	if (const FSlateBrush* BrushPtr = Thumb(ThumbUrl, FVector2D(272.f, 84.f)))
	{
		Art = SNew(SBox).HeightOverride(84.f)
			[
				SNew(SImage).Image(BrushPtr)
			];
	}

	return SNew(SButton)
		.ButtonStyle(bSelected ? &BtnChipOn() : &BtnCard())
		.ContentPadding(FMargin(8.f, 7.f))
		.OnClicked_Lambda([OnClicked]()
		{
			if (OnClicked)
			{
				OnClicked();
			}
			return FReply::Handled();
		})
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[Art]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBorder)
					.BorderImage(&Brush(bSelected ? Ui().Accent : Ui().Dim))
					.Padding(FMargin(2.f, 2.f))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
				[Text(Map.Name, 12, true)]
			]
			+ SVerticalBox::Slot().AutoHeight()[Text(Stats, 9, false, Ui().Dim)]
			+ SVerticalBox::Slot().AutoHeight()[Text(Presets, 9, false, Ui().Dim)]
		];
}

void STestPlatformUI::RebuildMapRows()
{
	if (!MapRowsBox.IsValid() || !Api.IsValid())
	{
		return;
	}
	MapRowsBox->ClearChildren();

	// header row: "1 地图" + count
	MapRowsBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
	[
		NumberedTitle(TEXT("1"), LOCTEXT("Maps", "地图").ToString(),
			FString::Printf(TEXT("%d 张可用"), Api->Maps().Num()))
	];

	const FString Filter = SearchFilter.ToLower();
	for (const FMapInfo& Map : Api->Maps())
	{
		if (!Filter.IsEmpty() && !Map.Id.ToLower().Contains(Filter))
		{
			continue;
		}
		const FString MapId = Map.Id;
		const bool bSelected = (MapId == Config.MapId);
		MapRowsBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
		[
			MapCard(Map, bSelected, [this, MapId]() { OnSelectMap(MapId); })
		];
	}
}

// ---------------------------------------------------------------------- //
// centre: chips, world (empty), legend, ego/weather cards
// ---------------------------------------------------------------------- //
TSharedRef<SWidget> STestPlatformUI::MakeCenterOverlays()
{
	TSharedRef<SVerticalBox> Column = SNew(SVerticalBox)
		.Visibility(EVisibility::SelfHitTestInvisible);

	// row 1: current selection chips
	Column->AddSlot().AutoHeight().Padding(FMargin(12.f, 8.f, 12.f, 0.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
		[
			SNew(SBorder).BorderImage(&Brush(Ui().Shell)).Padding(FMargin(8.f, 3.f))
			[
				SAssignNew(MapChipText, STextBlock).Text(FText::FromString(TEXT("未选地图")))
				.Font(F(10, true)).ColorAndOpacity(FSlateColor(Ui().Accent))
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
		[
			SNew(SBorder).BorderImage(&Brush(Ui().Shell)).Padding(FMargin(8.f, 3.f))
			[
				SAssignNew(WeatherChipText, STextBlock).Text(FText::FromString(TEXT("天气")))
				.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
			]
		]
		+ SHorizontalBox::Slot().FillWidth(1.f)[Spacer()]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SAssignNew(CaptionText, STextBlock).Text(FText::GetEmpty())
			.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Dim))
		]
	];

	// row 2: route presets
	Column->AddSlot().AutoHeight().Padding(FMargin(12.f, 8.f, 12.f, 0.f))
	[
		// config control #2 (主车路线): locked while a run is live
		Lockable(
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				NumberedTitle(TEXT("3"), LOCTEXT("RouteTitle", "主车路线").ToString())
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SAssignNew(RouteChipsBox, SVerticalBox)
			],
			TAttribute<bool>::CreateLambda([this]() { return IsConfigLocked(); }))
	];

	// row 3: the world. A transparent catcher handles drag/zoom for the overview camera.
	Column->AddSlot().FillHeight(1.f)[MakeViewportCatcher()];

	// row 4: legend + view mode
	Column->AddSlot().AutoHeight().Padding(FMargin(12.f, 0.f, 12.f, 6.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[SNew(SBorder).BorderImage(&Brush(Ui().Shell)).Padding(FMargin(8.f, 3.f))
			[Text(LOCTEXT("Legend", "可行驾驶道路 · 规划路线 · 主车 · 水域").ToString(), 9, false, Ui().Dim)]]
		+ SHorizontalBox::Slot().FillWidth(1.f)[Spacer()]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[SNew(SBorder).BorderImage(&Brush(Ui().Shell)).Padding(FMargin(8.f, 3.f))
			[Text(LOCTEXT("View", "视角：俯视 / 跟随 / 驾驶员").ToString(), 9, false, Ui().Dim)]]
	];

	// row 5: ego + weather cards side by side
	Column->AddSlot().AutoHeight().Padding(FMargin(12.f, 0.f, 12.f, 10.f))
	[
		// config controls #3 (主车类型) and #4 (天气): locked while a run is live
		Lockable(
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
			[
				Card(SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						NumberedTitle(TEXT("2"), LOCTEXT("EgoTitle", "主车类型").ToString(), TEXT("vehicle.*"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
					[
						SAssignNew(VehicleGrid, SWrapBox).UseAllottedSize(true)
						.InnerSlotPadding(FVector2D(6.f, 6.f))
					])
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				// The weather card. Which implementation fills it is decided by
				// TestPlatform.UiImpl; see MakeWeatherPresetRegion.
				SAssignNew(WeatherPresetsHost, SBox)
			],
			TAttribute<bool>::CreateLambda([this]() { return IsConfigLocked(); }))
	];

	// row 6: the 自定义 chips' slider block. It sits in its own full-width row
	// instead of inside the 天气 card: that card is AutoWidth next to 主车类型, so
	// nine sliders in it would squeeze the vehicle grid, and the six preset chips
	// would move. The row collapses to nothing unless 自定义 is the selected
	// preset, so the six presets keep the layout they always had.
	Column->AddSlot().AutoHeight().Padding(FMargin(12.f, 0.f, 12.f, 10.f))
	[
		Lockable(
			SAssignNew(WeatherCustomBox, SVerticalBox)
			.Visibility_Lambda([this]()
			{
				return IsCustomWeatherSelected() ? EVisibility::Visible : EVisibility::Collapsed;
			}),
			TAttribute<bool>::CreateLambda([this]() { return IsConfigLocked(); }))
	];

	if (WeatherPresetsHost.IsValid())
	{
		WeatherPresetsHost->SetContent(MakeWeatherPresetRegion());
	}

	return Column;
}

namespace
{
	/** A hero-select style card: still frame at rest, spins and grows on hover. */
	class SVehicleCard : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SVehicleCard)
			: _Frames(0), _FrameWidth(208.f), _FrameHeight(117.f), _Selected(false)
		{}
			SLATE_ARGUMENT(FString, Name)
			SLATE_ARGUMENT(FString, ClassName)
			SLATE_ARGUMENT(FString, UrlPrefix)
			SLATE_ARGUMENT(int32, Frames)
			SLATE_ARGUMENT(float, FrameWidth)
			SLATE_ARGUMENT(float, FrameHeight)
			SLATE_ARGUMENT(bool, Selected)
			SLATE_EVENT(FSimpleDelegate, OnClicked)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			Name = InArgs._Name;
			ClassName = InArgs._ClassName;
			UrlPrefix = InArgs._UrlPrefix;
			Frames = InArgs._Frames;
			FrameSize = FVector2D(InArgs._FrameWidth, InArgs._FrameHeight);
			bSelected = InArgs._Selected;
			ClickHandler = InArgs._OnClicked;

			ChildSlot
			[
				SAssignNew(ScaleBox, SScaleBox)
				.Stretch(EStretch::ScaleToFit)
				.StretchDirection(EStretchDirection::Both)
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox)
						.WidthOverride(FrameSize.X)
						.HeightOverride(FrameSize.Y)
						[
							SAssignNew(ImageWidget, SImage)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
					[
						SNew(STextBlock).Font(F(10, true)).Text(FText::FromString(Name))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Font(F(9)).Text(FText::FromString(ClassName))
						.ColorAndOpacity(FSlateColor(Ui().Dim))
					]
				]
			];
			RefreshImage();
		}

		void SetBrushProvider(TFunction<const FSlateBrush*(const FString&, FVector2D)> InProvider)
		{
			BrushProvider = InProvider;
			PrefetchAll();
			RefreshImage();
		}

		virtual void OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
		{
			SCompoundWidget::OnMouseEnter(MyGeometry, MouseEvent);
			bHovered = true;
			if (Frames > 1 && !TimerHandle.IsValid())
			{
				TimerHandle = RegisterActiveTimer(1.0f / 12.0f,
					FWidgetActiveTimerDelegate::CreateSP(this, &SVehicleCard::Animate));
			}
			if (ScaleBox.IsValid())
			{
				ScaleBox->SetUserSpecifiedScale(1.30f);
			}
			PrefetchAll();
		}

		virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
		{
			SCompoundWidget::OnMouseLeave(MouseEvent);
			bHovered = false;
			FrameIndex = 0;
			if (ScaleBox.IsValid())
			{
				ScaleBox->SetUserSpecifiedScale(1.0f);
			}
			RefreshImage();
		}

		virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& Event) override
		{
			if (Event.GetEffectingButton() == EKeys::LeftMouseButton && ClickHandler.IsBound())
			{
				ClickHandler.Execute();
				return FReply::Handled();
			}
			return FReply::Unhandled();
		}

	private:
		EActiveTimerReturnType Animate(double, float)
		{
			if (!bHovered)
			{
				TimerHandle.Reset();
				return EActiveTimerReturnType::Stop;
			}
			if (Frames > 0)
			{
				FrameIndex = (FrameIndex + 1) % Frames;
				RefreshImage();
			}
			return EActiveTimerReturnType::Continue;
		}

		void PrefetchAll()
		{
			if (!BrushProvider || Frames <= 0)
			{
				return;
			}
			for (int32 Index = 0; Index < Frames; ++Index)
			{
				BrushProvider(FrameUrl(Index), FrameSize); // kicks off the download
			}
		}

		FString FrameUrl(int32 Index) const
		{
			return FString::Printf(TEXT("%s%02d.png"), *UrlPrefix, Index);
		}

		void RefreshImage()
		{
			if (!ImageWidget.IsValid() || !BrushProvider)
			{
				return;
			}
			const FSlateBrush* BrushPtr = BrushProvider(FrameUrl(FrameIndex), FrameSize);
			if (BrushPtr)
			{
				ImageWidget->SetImage(BrushPtr);
			}
		}

		FString Name;
		FString ClassName;
		FString UrlPrefix;
		int32 Frames = 0;
		FVector2D FrameSize = FVector2D(208.f, 117.f);
		bool bSelected = false;
		bool bHovered = false;
		int32 FrameIndex = 0;
		FSimpleDelegate ClickHandler;
		TFunction<const FSlateBrush*(const FString&, FVector2D)> BrushProvider;
		TSharedPtr<SImage> ImageWidget;
		TSharedPtr<SScaleBox> ScaleBox;
		TSharedPtr<FActiveTimerHandle> TimerHandle;
	};
}

TSharedRef<SWidget> STestPlatformUI::VehicleCard(const FVehicleInfo& Vehicle, bool bSelected,
	TFunction<void()> OnClicked)
{
	TSharedRef<SVehicleCard> Card = SNew(SVehicleCard)
		.Name(Vehicle.Name)
		.ClassName(Vehicle.Cls)
		.UrlPrefix(FString::Printf(TEXT("/vehicle_spin/%s/"), *Vehicle.Id))
		.Frames(SpinFrames)
		.FrameWidth(208.f)
		.FrameHeight(117.f)
		.Selected(bSelected)
		.OnClicked(FSimpleDelegate::CreateLambda([OnClicked]()
		{
			if (OnClicked)
			{
				OnClicked();
			}
		}));
	Card->SetBrushProvider([this](const FString& Url, FVector2D Size)
	{
		return Thumb(Url, Size);
	});
	// plate stays card-sized; the art inside is larger so it can spill over on hover
	return SNew(SBorder)
		.BorderImage(&Brush(bSelected ? Ui().CardSel : Ui().Card))
		.Padding(FMargin(2.f))
		[
			Card
		];
}
// ---------------------------------------------------------------------- //
// right column
// ---------------------------------------------------------------------- //
TSharedRef<SWidget> STestPlatformUI::MakeRightColumn()
{
	// config controls #5 (智驾算法) and #6 (运行设置): locked while a run is live.
	return Lockable(
		SNew(SBorder)
		.BorderImage(&Brush(Ui().Panel))
		.Padding(FMargin(10.f, 10.f))
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
			[
				SAssignNew(AgentBox, SVerticalBox)
			]
			+ SScrollBox::Slot().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
			[
				SAssignNew(RunBox, SVerticalBox)
			]
			+ SScrollBox::Slot()
			[
				SAssignNew(SummaryBox, SVerticalBox)
			]
		],
		TAttribute<bool>::CreateLambda([this]() { return IsConfigLocked(); }));
}

TSharedRef<SWidget> STestPlatformUI::Chip(const FString& Text, bool bSelected,
	TFunction<void()> OnClicked, const FString& Tooltip)
{
	TSharedRef<SButton> Button = SNew(SButton)
		.ButtonStyle(bSelected ? &BtnChipOn() : &BtnChipIdle())
		.ContentPadding(FMargin(10.f, 5.f))
		.OnClicked_Lambda([OnClicked]()
		{
			if (OnClicked)
			{
				OnClicked();
			}
			return FReply::Handled();
		})
		[
			::Text(Text, 10, bSelected, bSelected ? Ui().Text : Ui().Muted)
		];
	if (!Tooltip.IsEmpty())
	{
		Button->SetToolTipText(FText::FromString(Tooltip));
	}
	return Button;
}

// ---------------------------------------------------------------------- //
// algorithm parameters, rendered from the backend's own schema
//
// Everything below dispatches on FAlgoParam::Type and reads the schema's own
// group / range / unit / default. No parameter key is named anywhere, which is
// the point: a new algorithm or a new parameter is a backend-only change.
// ---------------------------------------------------------------------- //
FAlgoParamValue STestPlatformUI::ResolvedParam(const FAlgoParam& Param) const
{
	return ResolveAlgoParamValue(Param, Config.AlgoParams);
}

void STestPlatformUI::SetParamNumber(const FAlgoParam& Param, float Value)
{
	FAlgoParamValue& Stored = Config.AlgoParams.FindOrAdd(Param.Key);
	Stored.Type = Param.Type;
	Stored.Number = FMath::Clamp(Value, Param.Min, Param.Max);
	Stored.bUserSet = true;
}

void STestPlatformUI::SetParamBool(const FAlgoParam& Param, bool bValue)
{
	FAlgoParamValue& Stored = Config.AlgoParams.FindOrAdd(Param.Key);
	Stored.Type = Param.Type;
	Stored.bBool = bValue;
	Stored.bUserSet = true;
}

void STestPlatformUI::SetParamString(const FAlgoParam& Param, const FString& Value)
{
	FAlgoParamValue& Stored = Config.AlgoParams.FindOrAdd(Param.Key);
	Stored.Type = Param.Type;
	Stored.StringValue = Value;
	Stored.bUserSet = true;
}

void STestPlatformUI::SyncAlgoParamsToSchema()
{
	const FAlgoInfo* Algo = Api.IsValid() ? Api->SelectedAlgorithm(Config.AlgoId) : nullptr;
	if (!Algo)
	{
		return;
	}
	TSet<FString> Declared;
	for (const FAlgoParam& Param : Algo->Params)
	{
		Declared.Add(Param.Key);
	}
	// Keep what the new schema still declares (same key, same type); drop the
	// rest. A key the algorithm does not take would otherwise travel in the
	// config and be silently ignored by the backend -- or worse, be accepted by
	// a different algorithm that happens to use the same name for something
	// else.
	for (auto It = Config.AlgoParams.CreateIterator(); It; ++It)
	{
		const FAlgoParam* Param = Algo->Params.FindByPredicate(
			[&Key = It.Key()](const FAlgoParam& Candidate) { return Candidate.Key == Key; });
		if (Param == nullptr || Param->Type != It.Value().Type)
		{
			UE_LOG(LogTestPlatformUI, Log,
				TEXT("algorithm %s: dropping stored parameter '%s' (%s) — not in its schema"),
				*Algo->Id, *It.Key(), *It.Value().Type);
			GLog->Flush();
			It.RemoveCurrent();
		}
	}
}

TSharedRef<SWidget> STestPlatformUI::AlgoParamRow(const FAlgoParam& Param)
{
	if (Param.Type == TEXT("enum"))
	{
		return EnumParamRow(Param);
	}
	if (Param.Type == TEXT("number"))
	{
		return NumberParamRow(Param);
	}
	if (Param.Type == TEXT("bool"))
	{
		return BoolParamRow(Param);
	}
	return UnknownParamRow(Param);
}

TSharedRef<SWidget> STestPlatformUI::EnumParamRow(const FAlgoParam& Param)
{
	TSharedRef<SWrapBox> Wrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	if (Param.Options.Num() == 0)
	{
		// An enum with no options cannot be chosen; say so instead of drawing an
		// empty row that looks broken.
		Wrap->AddSlot()[Text(TEXT("（schema 未给出 options）"), 9, false, Ui().Dim)];
	}
	const FString Current = ResolvedParam(Param).StringValue;
	for (const FAlgoOption& Option : Param.Options)
	{
		const FString Value = Option.Value;
		Wrap->AddSlot()
		[
			Chip(Option.Label, Value == Current, [this, Param, Value]()
			{
				SetParamString(Param, Value);
				RebuildAgent();
				RebuildSummary();
			})
		];
	}
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 3.f))
		[Text(AlgoParamLabel(Param), 10, false, Ui().Muted)]
		+ SVerticalBox::Slot().AutoHeight()[Wrap];
}

TSharedRef<SWidget> STestPlatformUI::NumberParamRow(const FAlgoParam& Param)
{
	const FAlgoParamValue Current = ResolvedParam(Param);
	const float Step = Param.Step;
	const FString Unit = Param.Unit;

	// The value is drawn from ResolvedParam every frame, so a control the user
	// has not touched still shows the schema's default (and follows it if the
	// schema changes underneath).
	TSharedRef<STextBlock> ValueText = SNew(STextBlock)
		.Text_Lambda([this, Param]()
		{
			return FText::FromString(
				FormatParamNumber(ResolvedParam(Param).Number, Param.Step, Param.Unit));
		})
		.Font(F(10, true));

	TSharedRef<SVerticalBox> Row = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[Text(AlgoParamLabel(Param), 10, false, Ui().Muted)]
			+ SHorizontalBox::Slot().AutoWidth()[ValueText]
		];

	if (!Param.bHasRange)
	{
		// No min/max in the schema: there is no range to put on a slider, so the
		// row is a stepper over the declared step instead of an invented 0..100.
		Row->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 0.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton).ButtonStyle(&BtnGhost()).ContentPadding(FMargin(10.f, 3.f))
				.OnClicked_Lambda([this, Param]()
				{
					SetParamNumber(Param, ResolvedParam(Param).Number - Param.Step);
					return FReply::Handled();
				})
				[Text(TEXT("−"), 11)]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				SNew(SButton).ButtonStyle(&BtnGhost()).ContentPadding(FMargin(10.f, 3.f))
				.OnClicked_Lambda([this, Param]()
				{
					SetParamNumber(Param, ResolvedParam(Param).Number + Param.Step);
					return FReply::Handled();
				})
				[Text(TEXT("+"), 11)]
			]
		];
		return Row;
	}

	Row->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 0.f))
	[
		SNew(SSlider)
		.MinValue(Param.Min)
		.MaxValue(Param.Max)
		.StepSize(Step)
		.Value_Lambda([this, Param]()
		{
			return ResolvedParam(Param).Number;
		})
		.OnValueChanged_Lambda([this, Param](float NewValue)
		{
			// Round to the schema's step so the value the backend receives is one
			// the schema allows.
			const float Snapped = Param.Step > 0.f
				? FMath::RoundToFloat(NewValue / Param.Step) * Param.Step
				: NewValue;
			SetParamNumber(Param, Snapped);
		})
	];
	return Row;
}

TSharedRef<SWidget> STestPlatformUI::BoolParamRow(const FAlgoParam& Param)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this, Param]()
			{
				return ResolvedParam(Param).bBool
					? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
			.OnCheckStateChanged_Lambda([this, Param](ECheckBoxState NewState)
			{
				SetParamBool(Param, NewState == ECheckBoxState::Checked);
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
		[Text(AlgoParamLabel(Param), 10, false, Ui().Muted)];
}

TSharedRef<SWidget> STestPlatformUI::UnknownParamRow(const FAlgoParam& Param)
{
	// A type this build cannot render: show the key, its type and the schema's
	// default, read-only, and say so exactly once. Dropping it silently would
	// make a backend-only schema change look like it worked when it did not.
	if (!UnknownParamTypesLogged.Contains(Param.Type))
	{
		UnknownParamTypesLogged.Add(Param.Type);
		UE_LOG(LogTestPlatformUI, Warning,
			TEXT("algorithm parameter '%s' has unsupported type '%s': rendered read-only "
				"with its default (add a row type to AlgoParamRow to support it)"),
			*Param.Key, *Param.Type);
		GLog->Flush();
	}
	const FAlgoParamValue Value = ResolvedParam(Param);
	const FString Shown = Param.Type == TEXT("number")
		? FormatParamNumber(Value.Number, Param.Step, Param.Unit)
		: Value.StringValue;
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[Text(AlgoParamLabel(Param), 10, false, Ui().Muted)]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[Text(FString::Printf(TEXT("%s · %s"), *Param.Type, *Shown), 9, false, Ui().Dim)];
}

TSharedRef<SWidget> STestPlatformUI::KV(const FString& Key, const FString& Value)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(0.42f)[Text(Key, 10, false, Ui().Dim)]
		+ SHorizontalBox::Slot().FillWidth(0.58f)[Text(Value, 10, true, Ui().Text)];
}

void STestPlatformUI::RebuildRouteChips()
{
	if (!RouteChipsBox.IsValid() || !Api.IsValid())
	{
		return;
	}
	RouteChipsBox->ClearChildren();
	TSharedRef<SWrapBox> Wrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	for (const FMapPreset& Preset : Api->PresetsFor(Config.MapId))
	{
		const FString Id = Preset.Id;
		Wrap->AddSlot()
		[
			Chip(PresetLabel(Preset), Id == Config.RoutePresetId, [this, Id]()
			{
				Config.RoutePresetId = Id;
				if (Api.IsValid() && !SessionId.IsEmpty())
				{
					Api->SetRoute(SessionId, true, false, Id, nullptr);
				}
				RebuildRouteChips();
				RebuildSummary();
			})
		];
	}
	Wrap->AddSlot()
	[
		Chip(bShowRoute ? LOCTEXT("HideRoute", "路径提示 · 显示中").ToString()
			: LOCTEXT("ShowRoute", "路径提示 · 已隐藏").ToString(), bShowRoute,
			[this]()
			{
				bShowRoute = !bShowRoute;
				if (Api.IsValid() && !SessionId.IsEmpty())
				{
					Api->SetRoute(SessionId, bShowRoute, true, FString(), nullptr);
				}
				RebuildRouteChips();
			},
			LOCTEXT("ShowRouteTip", "显示/隐藏规划路线提示（配置视角和追车视角用同一套）").ToString())
	];
	// Three renderers, one setting: the backend paints the debug overlay itself
	// when told "debug", the panel's geometry actor paints when told "mesh", and
	// the racing line (the T-008 material) paints when told "racing". The trio is
	// here, in the run bar, so all three can be compared without a rebuild.
	for (const TCHAR* const RendererOption : RouteRendererValues)
	{
		const FString ChipRenderer(RendererOption);
		const bool bActive = ChipRenderer == RendererValue;
		const bool bIsMesh = ChipRenderer == TEXT("mesh");
		const bool bIsRacing = ChipRenderer == TEXT("racing");
		Wrap->AddSlot()
		[
			Chip(RouteRendererLabel(ChipRenderer),
				bActive,
				[this, ChipRenderer]()
				{
					RendererValue = ChipRenderer;
					if (Api.IsValid())
					{
						Api->SetRouteRenderer(ChipRenderer, nullptr);
					}
					RebuildRouteChips();
				},
				bIsMesh
					? LOCTEXT("RendererMeshTip",
						"贴地几何带：半透明、带方向箭头，运行时会吃掉走过的路段").ToString()
					: (bIsRacing
						? LOCTEXT("RendererRacingTip",
							"赛车线：T-008 材质（沿路 UV、箭头流动、车头前导光），宽度是真实路面宽度").ToString()
						: LOCTEXT("RendererDebugTip",
							"原来的 debug 线：只画线，不支持「走过的路径消失」").ToString()))
		];
	}
	Wrap->AddSlot()
	[
		Chip(LOCTEXT("CustomRoute", "自定义 road / lane / s").ToString(), false, nullptr,
			LOCTEXT("CustomRouteTip", "自定义路线（下一步接入）").ToString())
	];
	// 赛车线宽度: the one number the user gave by name ("一般是3.5米"), so it gets
	// a field of its own instead of living behind an HTTP call. The mode pair
	// beside it says what that number means: 世界尺寸 (racing_width_m is the
	// authority -- the default) or 按车道比例 (lane_ratio * lane width, opt-in).
	// Committing a value posts both fields; the module polls the backend's
	// answer back into this box, so the panel can never show a number the band
	// is not drawn at.
	Wrap->AddSlot()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		.Padding(FMargin(6.f, 0.f, 0.f, 0.f))
		[
			Text(LOCTEXT("RacingWidthLabel", "赛车线宽度").ToString(), 10, false, Ui().Muted)
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		.Padding(FMargin(6.f, 0.f, 0.f, 0.f))
		[
			SNew(SBox).WidthOverride(58.f)
			[
				SAssignNew(RacingWidthBox, SEditableTextBox)
				.Text(FText::FromString(FString::Printf(TEXT("%.1f"), RacingWidthM)))
				.HintText(LOCTEXT("RacingWidthHint", "3.5"))
				.Font(F(10))
				.SelectAllTextWhenFocused(true)
				.OnTextCommitted_Lambda([this](const FText& Value, ETextCommit::Type Commit)
				{
					if (Commit != ETextCommit::OnEnter && Commit != ETextCommit::OnUserMovedFocus)
					{
						return;
					}
					const float Parsed = FCString::Atof(*Value.ToString());
					// The backend's own bounds, so a typo is corrected here
					// instead of turning into a 400 the operator cannot see.
					if (Parsed >= 0.5f && Parsed <= 20.f)
					{
						RacingWidthM = Parsed;
						ApplyRacingWidth();
					}
					else if (RacingWidthBox.IsValid())
					{
						RacingWidthBox->SetText(
							FText::FromString(FString::Printf(TEXT("%.1f"), RacingWidthM)));
					}
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		.Padding(FMargin(4.f, 0.f, 0.f, 0.f))
		[
			Text(LOCTEXT("RacingWidthUnit", "m").ToString(), 10, false, Ui().Muted)
		]
	];
	const bool bWorldWidth = RacingWidthMode != TEXT("lane_ratio");
	Wrap->AddSlot()
	[
		Chip(LOCTEXT("RacingWidthWorld", "宽度：世界尺寸").ToString(), bWorldWidth,
			[this]()
			{
				RacingWidthMode = TEXT("racing_width");
				ApplyRacingWidth();
			},
			LOCTEXT("RacingWidthWorldTip",
				"按米数画：面板里的米数就是路面上的真实宽度（默认 3.5 m，与车道宽无关）")
				.ToString())
	];
	Wrap->AddSlot()
	[
		Chip(LOCTEXT("RacingWidthLane", "宽度：按车道比例").ToString(), !bWorldWidth,
			[this]()
			{
				RacingWidthMode = TEXT("lane_ratio");
				ApplyRacingWidth();
			},
			LOCTEXT("RacingWidthLaneTip",
				"按车道比例画：宽度 = lane_ratio × 车道宽（只有显式选择时才生效）")
				.ToString())
	];
	RouteChipsBox->AddSlot().AutoHeight()[Wrap];
}

void STestPlatformUI::ApplyRacingWidth()
{
	// The chip and the field are the two halves of one setting, so both go out
	// in one patch: the backend keeps racing_width_m and the mode together, and
	// a half-applied pair would draw a width nobody asked for.
	if (Api.IsValid())
	{
		Api->SetRacingLineWidth(RacingWidthM, RacingWidthMode, nullptr);
	}
	RebuildRouteChips();
}

void STestPlatformUI::SetRacingLineWidth(float WidthM, const FString& Mode)
{
	const FString WantedMode =
		(Mode == TEXT("lane_ratio")) ? TEXT("lane_ratio") : TEXT("racing_width");
	const float WantedWidth = FMath::Clamp(WidthM, 0.5f, 20.f);
	if (WantedMode == RacingWidthMode && FMath::IsNearlyEqual(WantedWidth, RacingWidthM, 0.001f))
	{
		return;
	}
	RacingWidthM = WantedWidth;
	if (WantedMode != RacingWidthMode)
	{
		// The chip pair has to move: a full rebuild is the only way the chip
		// styles follow the value here.
		RacingWidthMode = WantedMode;
		RebuildRouteChips();
		return;
	}
	// Same mode, a new number: update the text in place instead of rebuilding
	// the row under the operator's caret.
	if (RacingWidthBox.IsValid())
	{
		RacingWidthBox->SetText(FText::FromString(FString::Printf(TEXT("%.1f"), RacingWidthM)));
	}
}

void STestPlatformUI::MarkRouteHintLocalChange(double GuardSeconds)
{
	RouteHintGuardUntil = FPlatformTime::Seconds() + FMath::Max(0.0, GuardSeconds);
}

void STestPlatformUI::MarkRouteRendererLocalChange(double GuardSeconds)
{
	RouteRendererGuardUntil = FPlatformTime::Seconds() + FMath::Max(0.0, GuardSeconds);
}

void STestPlatformUI::SetRouteHintVisible(bool bVisible)
{
	if (bShowRoute == bVisible)
	{
		RouteHintGuardUntil = 0.0;
		return;
	}
	if (FPlatformTime::Seconds() < RouteHintGuardUntil)
	{
		return; // Ignore stale in-flight poll right after a local toggle
	}
	bShowRoute = bVisible;
	RebuildRouteChips();
	if (RunRouteHintLabel.IsValid())
	{
		RunRouteHintLabel->SetText(
			FText::FromString(bVisible ? TEXT("路径提示：开") : TEXT("路径提示：关")));
	}
}

void STestPlatformUI::SetRouteRenderer(const FString& Renderer)
{
	// Empty / unknown means the backend did not say; keep what is shown rather
	// than blanking the chip (the module always sends a real value).
	const FString Wanted = (Renderer == TEXT("mesh") || Renderer == TEXT("racing")
		|| Renderer == TEXT("debug"))
		? Renderer
		: RendererValue;
	if (RendererValue == Wanted)
	{
		RouteRendererGuardUntil = 0.0;
		return;
	}
	if (FPlatformTime::Seconds() < RouteRendererGuardUntil)
	{
		return; // Ignore stale in-flight poll right after a local switch
	}
	RendererValue = Wanted;
	RebuildRouteChips();
	if (RunRendererLabel.IsValid())
	{
		RunRendererLabel->SetText(FText::FromString(RouteRendererLabel(RendererValue)));
	}
}

void STestPlatformUI::SetRouteRendererIsMesh(bool bMesh)
{
	// The two-renderer form of the switch, kept for callers that predate the
	// third renderer. "racing" is not reachable through it by design.
	SetRouteRenderer(bMesh ? TEXT("mesh") : TEXT("debug"));
}

FString STestPlatformUI::PresetLabel(const FMapPreset& Preset) const{
	if (Preset.LengthKm > 0.f)
	{
		return FString::Printf(TEXT("%s %.2f km"), *Preset.Name, Preset.LengthKm);
	}
	return Preset.Name;
}

void STestPlatformUI::RebuildVehicles()
{
	if (!VehicleGrid.IsValid() || !Api.IsValid())
	{
		return;
	}
	VehicleGrid->ClearChildren();
	int32 Shown = 0;
	for (const FVehicleInfo& Vehicle : Api->Vehicles())
	{
		if (!Vehicle.Id.StartsWith(TEXT("vehicle.")) || Vehicle.Cls.IsEmpty() || Shown >= 9)
		{
			continue;
		}
		++Shown;
		const FString Id = Vehicle.Id;
		VehicleGrid->AddSlot()
		[
			VehicleCard(Vehicle, Id == Config.EgoBlueprint, [this, Id]()
			{
				Config.EgoBlueprint = Id;
				RebuildVehicles();
				RebuildSummary();
			})
		];
	}
}

void STestPlatformUI::RebuildWeather()
{
	if (!Api.IsValid())
	{
		return;
	}

	// The UMG cards are handed the same catalog and selection the Slate chips
	// would have been built from, and report clicks back through SelectWeather,
	// so both implementations always show the same state.
	if (bUseUmgWeather && WeatherPresetsWidget.IsValid() && WeatherCustomWidget.IsValid())
	{
		FWeatherCustomInfo Custom = Api->WeatherCustom();
		Custom.Id = CustomWeatherId();
		Custom.Name = CustomWeatherName();
		const FString ChipTip = TestPlatformUi::Text::CustomWeatherChipTip().ToString();
		WeatherPresetsWidget->SetTitleTooltip(WeatherUnitTooltip());
		WeatherPresetsWidget->SetWeatherCatalog(Api->Weather(), Custom, ChipTip);
		WeatherPresetsWidget->SetSelection(Config.WeatherId, Config.WeatherCustomParams);
		WeatherCustomWidget->SetWeatherCatalog(Api->Weather(), Custom, ChipTip);
		WeatherCustomWidget->SetSelection(Config.WeatherId, Config.WeatherCustomParams);
	}
	else if (WeatherGrid.IsValid())
	{
		WeatherGrid->ClearChildren();
		for (const FWeatherInfo& Weather : Api->Weather())
		{
			const FString Id = Weather.Id;
			WeatherGrid->AddSlot()
			[
				Chip(Weather.Name, Id == Config.WeatherId, [this, Id]()
				{
					SelectWeather(Id);
				}, Weather.Desc)
			];
		}

		// The 7th chip: a synthetic preset the backend already supports
		// (POST /sessions/{id}/weather {"preset":"custom","custom":{...}}). It is
		// appended after the six presets, which stay in place and unchanged.
		WeatherGrid->AddSlot()
		[
			Chip(CustomWeatherName(), IsCustomWeatherSelected(), [this]()
			{
				SelectWeather(CustomWeatherId());
			}, TestPlatformUi::Text::CustomWeatherChipTip().ToString())
		];
	}
	else
	{
		return;
	}

	// The slider block follows the selection: rebuilt here because the schema
	// arrives asynchronously with the catalog, so it cannot be built once in
	// Construct.
	if (WeatherCustomBox.IsValid())
	{
		WeatherCustomBox->ClearChildren();
		if (bUseUmgWeather && WeatherCustomWidget.IsValid())
		{
			// This slot fills the row, so the card's own SizeBox cannot apply
			// the designer's Width override: SBox::ComputeDesiredSize is the
			// only place WidthOverride is read, and SBox::OnArrangeChildren
			// hands the child the full allotted width whenever its slot is
			// HAlign_Fill (Slate/Private/Widgets/Layout/SBox.cpp:124-197,
			// LayoutUtils.h:653-657). The presets card does not hit this only
			// because its slot is AutoWidth, so the slot takes the desired size.
			// An HAlign_Left SBox reproduces that here, which makes one designer
			// property drive both cards; without it this knob is dead.
			const float Width = WeatherCustomWidget->CardWidthOverride();
			if (Width > 0.f)
			{
				UE_LOG(LogTestPlatformUI, Log,
					TEXT("weather custom card: designer Width override %.1f applied by the host"), Width);
				WeatherCustomBox->AddSlot().AutoHeight()
				[
					SNew(SBox)
					.HAlign(HAlign_Left)
					.WidthOverride(Width)
					[
						WeatherCustomWidget->TakeWidget()
					]
				];
			}
			else
			{
				WeatherCustomBox->AddSlot().AutoHeight()
				[
					WeatherCustomWidget->TakeWidget()
				];
			}
		}
		else
		{
			WeatherCustomBox->AddSlot().AutoHeight()
			[
				MakeWeatherCustomCard()
			];
		}
	}
}

void STestPlatformUI::SelectWeather(const FString& WeatherId)
{
	const bool bCustom = WeatherId == CustomWeatherId();
	Config.WeatherId = WeatherId;
	if (bCustom)
	{
		// Re-entering custom starts from the schema's ClearNoon defaults when
		// nothing is stored (the preset switch below cleared them), so the
		// sliders always match what the backend will apply. Keeping the old
		// dial-in across a preset round trip was the alternative; dropping it
		// is the honest one: no preview ever showed those values again.
		EnsureCustomWeatherDefaults();
	}
	else
	{
		// Back to a named preset: the custom block leaves the selection with it.
		// Keeping the dialled-in values would let a later CreateSession -- or the
		// next look at the panel -- show "晴 · 正午" while a custom block is still
		// what the backend stored.
		Config.WeatherCustomParams.Reset();
	}
	if (Api.IsValid() && !SessionId.IsEmpty())
	{
		if (bCustom)
		{
			Api->SetWeather(SessionId, WeatherId, Config.WeatherCustomParams, nullptr);
		}
		else
		{
			Api->SetWeather(SessionId, WeatherId, nullptr); // live: preview repaints
		}
	}
	RebuildWeather();
	RebuildSummary();
}

void STestPlatformUI::SetStartupWeather(const FString& WeatherId)
{
	StartupWeatherId = WeatherId;
	if (!StartupWeatherId.IsEmpty() && Api.IsValid() && Api->IsReady())
	{
		// The catalog was already there when the module handed the id over.
		const FString Wanted = StartupWeatherId;
		StartupWeatherId.Reset();
		SelectWeather(Wanted);
	}
}

void STestPlatformUI::SetCustomWeatherValueByKey(const FString& Key, float Value)
{
	if (!Api.IsValid())
	{
		return;
	}
	for (const FWeatherParam& Param : Api->WeatherCustom().Params)
	{
		if (Param.Key == Key)
		{
			SetCustomWeatherValue(Param, Value);
			return;
		}
	}
}

void STestPlatformUI::ReleaseWorldObjects()
{
	// The UMG weather cards are created with the game world as their outer (see
	// EnsureWeatherWidget) and held by TStrongObjectPtr, which is a GC root.
	// Left alive past the end of a PIE session they keep that world -- and
	// through it the game instance -- from being collected, which the editor
	// reports as a fatal leak. Their host slots are emptied as well, so a card
	// that no longer exists cannot be painted or clicked; the next session
	// rebuilds both from MakeWeatherPresetRegion / RebuildWeather.
	// The UMG implementation goes with the world. Until the next session
	// rebuilds it from the cvar, the Slate cards are the honest answer -- a
	// host left holding a widget whose object is about to be collected would
	// paint a dead slate instead.
	bUseUmgWeather = false;
	WeatherPresetsWidget.Reset();
	WeatherCustomWidget.Reset();
	WeatherGrid.Reset();
	if (WeatherPresetsHost.IsValid())
	{
		WeatherPresetsHost->SetContent(MakeWeatherPresetRegion());
	}
	if (WeatherCustomBox.IsValid())
	{
		WeatherCustomBox->ClearChildren();
	}
}

void STestPlatformUI::SetWeatherUiImpl(bool bUmg)
{
	if (bUseUmgWeather == bUmg)
	{
		return;
	}
	bUseUmgWeather = bUmg;
	// The presets card is built into its host; the custom card is put into
	// WeatherCustomBox by RebuildWeather below.
	if (WeatherPresetsHost.IsValid())
	{
		WeatherPresetsHost->SetContent(MakeWeatherPresetRegion());
	}
	if (!bUseUmgWeather)
	{
		// Drop the instances so a later switch back builds fresh ones and an
		// orphaned widget cannot keep answering clicks.
		WeatherPresetsWidget.Reset();
		WeatherCustomWidget.Reset();
	}
	RebuildWeather();
	UE_LOG(LogTestPlatformUI, Log, TEXT("weather UI implementation: %s"),
		bUseUmgWeather ? TEXT("UMG (Content/TestPlatform/UI)") : TEXT("Slate"));
}

TSharedRef<SWidget> STestPlatformUI::MakeWeatherPresetRegion()
{
	if (bUseUmgWeather)
	{
		// Both cards are created together: this region returns the presets one,
		// RebuildWeather fills the custom one into WeatherCustomBox, and neither
		// is useful without the other.
		TSharedPtr<SWidget> Presets = EnsureWeatherWidget(WeatherPresetsWidget,
			TEXT("/Game/TestPlatform/UI/WBP_WeatherPresets.WBP_WeatherPresets_C"));
		EnsureWeatherWidget(WeatherCustomWidget,
			TEXT("/Game/TestPlatform/UI/WBP_WeatherCustom.WBP_WeatherCustom_C"));
		if (Presets.IsValid() && WeatherCustomWidget.IsValid())
		{
			WeatherGrid.Reset();
			return Presets.ToSharedRef();
		}
		// An asset that is not there must not leave the panel without a weather
		// card at all: fall through to the Slate one and say so.
		UE_LOG(LogTestPlatformUI, Warning,
			TEXT("weather UI: UMG cards unavailable, showing the Slate cards"));
		WeatherPresetsWidget.Reset();
		WeatherCustomWidget.Reset();
	}

	return Card(SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox)
			.ToolTipText(FText::FromString(WeatherUnitTooltip()))
			[
				NumberedTitle(TEXT("4"), TestPlatformUi::Text::WeatherTitle().ToString(),
					TestPlatformUi::Text::WeatherAside().ToString())
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
		[
			SAssignNew(WeatherGrid, SWrapBox).UseAllottedSize(true)
			.InnerSlotPadding(FVector2D(6.f, 6.f))
		]);
}

TSharedPtr<SWidget> STestPlatformUI::EnsureWeatherWidget(TStrongObjectPtr<UConfigPageWidget>& Slot,
	const TCHAR* ClassPath)
{
	if (!Slot.IsValid())
	{
		UClass* WidgetClass = LoadClass<UConfigPageWidget>(nullptr, ClassPath);
		if (WidgetClass == nullptr)
		{
			UE_LOG(LogTestPlatformUI, Warning,
				TEXT("weather UI: %s not found -- build it with UTestPlatformWidgetBuilder::BuildWeatherWidgets"),
				ClassPath);
			return nullptr;
		}
		UGameViewportClient* ViewportClient = GEngine != nullptr ? GEngine->GameViewport : nullptr;
		UWorld* World = ViewportClient != nullptr ? ViewportClient->GetWorld() : nullptr;
		if (World == nullptr)
		{
			UE_LOG(LogTestPlatformUI, Warning,
				TEXT("weather UI: no game world yet, keeping the Slate card"));
			return nullptr;
		}
		UConfigPageWidget* Widget = CreateWidget<UConfigPageWidget>(World, WidgetClass);
		if (Widget == nullptr)
		{
			UE_LOG(LogTestPlatformUI, Warning, TEXT("weather UI: could not create %s"), ClassPath);
			return nullptr;
		}
		Slot.Reset(Widget);
		// The panel stays the authority: the widget only reports what was clicked
		// and what a slider holds.
		// BindSP, not BindUObject: the panel is a Slate widget, so a weak
		// shared reference is what keeps a rebuilt card from calling into a
		// panel that is already gone.
		Widget->OnWeatherChanged.BindSP(this, &STestPlatformUI::SelectWeather);
		Widget->OnCustomValueChanged.BindSP(this, &STestPlatformUI::SetCustomWeatherValueByKey);
		Widget->OnCustomCommitted.BindSP(this, &STestPlatformUI::CommitCustomWeather);
		Widget->OnResetClicked.BindSP(this, &STestPlatformUI::ResetCustomWeatherParams);
	}
	return Slot->TakeWidget();
}

FString STestPlatformUI::CustomWeatherId() const
{
	if (Api.IsValid() && !Api->WeatherCustom().Id.IsEmpty())
	{
		return Api->WeatherCustom().Id;
	}
	// Before /weather answers: the id the backend documents, so a click on the
	// chip still posts something truthful.
	return TEXT("custom");
}

FString STestPlatformUI::CustomWeatherName() const
{
	if (Api.IsValid() && !Api->WeatherCustom().Name.IsEmpty())
	{
		return Api->WeatherCustom().Name;
	}
	return TestPlatformUi::Text::CustomWeatherName().ToString();
}

bool STestPlatformUI::IsCustomWeatherSelected() const
{
	if (!Api.IsValid())
	{
		return false;
	}
	return !Config.WeatherId.IsEmpty() && Config.WeatherId == CustomWeatherId();
}

void STestPlatformUI::EnsureCustomWeatherDefaults()
{
	if (!Api.IsValid())
	{
		return;
	}
	for (const FWeatherParam& Param : Api->WeatherCustom().Params)
	{
		if (!Config.WeatherCustomParams.Contains(Param.Key))
		{
			Config.WeatherCustomParams.Add(Param.Key, Param.Default);
		}
	}
}

float STestPlatformUI::CustomWeatherValue(const FWeatherParam& Param) const
{
	if (const float* Stored = Config.WeatherCustomParams.Find(Param.Key))
	{
		return *Stored;
	}
	return Param.Default;
}

void STestPlatformUI::SetCustomWeatherValue(const FWeatherParam& Param, float Value)
{
	// A drag step: store and let the readout follow. Nothing is posted here --
	// every request costs a CARLA RPC round trip, and a slider can emit dozens
	// per drag (see CommitCustomWeather for the release-time send).
	Config.WeatherCustomParams.Add(Param.Key, FMath::Clamp(Value, Param.Min, Param.Max));
}

void STestPlatformUI::CommitCustomWeather()
{
	// Only a live session has something to apply the values to. Without one the
	// values live in Config and travel with the next CreateSession's weather
	// block, which is exactly what a config screen should do.
	if (!Api.IsValid() || SessionId.IsEmpty() || !IsCustomWeatherSelected())
	{
		return;
	}
	EnsureCustomWeatherDefaults();
	Api->SetWeather(SessionId, Config.WeatherId, Config.WeatherCustomParams, nullptr);
}

void STestPlatformUI::ResetCustomWeatherParams()
{
	if (!Api.IsValid())
	{
		return;
	}
	// 恢复默认: every knob back to the backend's ClearNoon baseline. The whole
	// map is replaced rather than patched so a key the schema no longer declares
	// cannot survive here.
	Config.WeatherCustomParams.Reset();
	EnsureCustomWeatherDefaults();
	RebuildWeather();
	RebuildSummary();
	// A discrete click, not a drag: post once, right away, when a session exists.
	CommitCustomWeather();
}

TSharedRef<SWidget> STestPlatformUI::MakeWeatherCustomCard()
{
	TSharedRef<SVerticalBox> Body = SNew(SVerticalBox);

	const int32 ParamCount = Api.IsValid() ? Api->WeatherCustom().Params.Num() : 0;

	Body->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			NumberedTitle(TEXT("4"), TestPlatformUi::Text::CustomWeatherTitle().ToString(),
				TestPlatformUi::Text::CustomWeatherAside(ParamCount).ToString())
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.ButtonStyle(&BtnGhost())
			.ContentPadding(FMargin(10.f, 3.f))
			.ToolTipText(TestPlatformUi::Text::CustomWeatherResetTip())
			.OnClicked_Lambda([this]()
			{
				ResetCustomWeatherParams();
				return FReply::Handled();
			})
			[
				Text(TestPlatformUi::Text::CustomWeatherReset().ToString(), 10, false, Ui().Muted)
			]
		]
	];

	if (!Api.IsValid() || !Api->HasWeatherCustom())
	{
		Body->AddSlot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
		[
			WrappedText(TestPlatformUi::Text::CustomWeatherUnavailable().ToString(),
				Ui().RightCardContentWidth() * 2.f, 9, false, Ui().Warn)
		];
		return Card(Body);
	}

	// Three columns of three: nine sliders laid out horizontally keeps the block
	// ~110 px tall, so it costs the world view far less than a single column of
	// nine would. FillWidth columns follow the window, unlike fixed widths.
	const TArray<FWeatherParam>& Params = Api->WeatherCustom().Params;
	const int32 Columns = 3;
	TSharedRef<SHorizontalBox> Grid = SNew(SHorizontalBox);
	for (int32 ColumnIndex = 0; ColumnIndex < Columns; ++ColumnIndex)
	{
		TSharedRef<SVerticalBox> ColumnBox = SNew(SVerticalBox);
		for (int32 Index = ColumnIndex; Index < Params.Num(); Index += Columns)
		{
			ColumnBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 5.f))
			[
				CustomWeatherParamRow(Params[Index])
			];
		}
		Grid->AddSlot().FillWidth(1.f)
		.Padding(FMargin(0.f, 0.f, ColumnIndex == Columns - 1 ? 0.f : 12.f, 0.f))
		[
			ColumnBox
		];
	}
	Body->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		Grid
	];

	Body->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 0.f))
	[
		WrappedText(TestPlatformUi::Text::CustomWeatherHint().ToString(),
			Ui().RightCardContentWidth() * 2.f, 9, false, Ui().Dim)
	];

	return Card(Body);
}

TSharedRef<SWidget> STestPlatformUI::CustomWeatherParamRow(const FWeatherParam& Param)
{
	// Value + unit in the schema's own terms: a percentage knob reads "60 %", a
	// sun angle reads "45 °". FormatParamNumber respects the schema's step, so a
	// 0.5-step knob shows one decimal instead of pretending to be integral.
	const FString Label = Param.Label.IsEmpty() ? Param.Key : Param.Label;
	TSharedRef<STextBlock> ValueText = SNew(STextBlock)
		.Text(FText::FromString(FormatParamNumber(CustomWeatherValue(Param), Param.Step, Param.Unit)))
		.Font(F(10, true))
		.ColorAndOpacity(FSlateColor(Ui().Accent));

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				Text(Label, 10, false, Ui().Muted)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				ValueText
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 1.f, 0.f, 0.f))
		[
			SNew(SSlider)
			.MinValue(Param.Min)
			.MaxValue(Param.Max)
			.StepSize(Param.Step)
			.ToolTipText(FText::FromString(FString::Printf(
				TEXT("%s（%s）：%s ～ %s，ClearNoon 默认 %s"),
				*Label, *Param.Key,
				*FormatParamNumber(Param.Min, Param.Step, Param.Unit),
				*FormatParamNumber(Param.Max, Param.Step, Param.Unit),
				*FormatParamNumber(Param.Default, Param.Step, Param.Unit))))
			.Value_Lambda([this, Param]()
			{
				return CustomWeatherValue(Param);
			})
			.OnValueChanged_Lambda([this, Param, ValueText](float NewValue)
			{
				// Local only: the readout follows the thumb, nothing is posted.
				SetCustomWeatherValue(Param, NewValue);
				ValueText->SetText(FText::FromString(
					FormatParamNumber(CustomWeatherValue(Param), Param.Step, Param.Unit)));
			})
			// Release, not every step: one request per drag instead of dozens.
			// Keyboard/controller commits are covered by the capture-end pair.
			.OnMouseCaptureEnd_Lambda([this]()
			{
				CommitCustomWeather();
			})
			.OnControllerCaptureEnd_Lambda([this]()
			{
				CommitCustomWeather();
			})
		];
}

void STestPlatformUI::RebuildAgent()
{
	if (!AgentBox.IsValid() || !Api.IsValid())
	{
		return;
	}
	AgentBox->ClearChildren();

	AgentBox->AddSlot().AutoHeight()
	[
		NumberedTitle(TEXT("5"), LOCTEXT("AgentTitle", "智驾算法").ToString(), TEXT("carla.agents"))
	];

	TSharedRef<SWrapBox> AlgWrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	for (const FAlgoInfo& Algo : Api->Algorithms())
	{
		const FString Id = Algo.Id;
		AlgWrap->AddSlot()
		[
			Chip(Algo.Name, Id == Config.AlgoId, [this, Id]()
			{
				Config.AlgoId = Id;
				// Switching algorithm: values whose key the new schema still
				// declares are kept, everything else is dropped, and every
				// parameter the user has not touched shows that schema's own
				// default again. Keeping a key the new algorithm does not declare
				// would post a parameter it never asked for; keeping a touched
				// value that *is* still declared (target_speed_kmh exists on both
				// built-ins) preserves the user's intent across the switch.
				SyncAlgoParamsToSchema();
				RebuildAgent();
				RebuildSummary();
			}, Algo.Desc)
		];
	}
	AgentBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))[AlgWrap];

	AgentBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		WrappedText(LOCTEXT("AlgoNote",
			"参数由算法自描述：/algorithms 返回每个参数的 schema（类型 / 范围 / 单位 / 默认值 / 分组），"
			"面板按 schema 渲染控件，新增算法或参数无需改面板。").ToString(),
			Ui().RightColumnContentWidth(), 9, false, Ui().Dim)
	];

	SyncAlgoParamsToSchema();

	const FAlgoInfo* Algo = Api->SelectedAlgorithm(Config.AlgoId);
	if (!Algo)
	{
		AgentBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
		[Text(LOCTEXT("NoAlgo", "目录里没有这个算法").ToString(), 10, false, Ui().Warn)];
		return;
	}
	if (Algo->Params.Num() == 0)
	{
		AgentBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
		[Text(LOCTEXT("NoParams", "该算法没有可调参数").ToString(), 10, false, Ui().Dim)];
		return;
	}

	// Grouping and ordering come from the schema: params are emitted in
	// declaration order, and a group heading appears the first time a group is
	// met. A parameter with no group is emitted where it is declared, without a
	// heading, so a schema that declares no groups renders as a flat list.
	FString CurrentGroup;
	bool bFirstGroup = true;
	for (const FAlgoParam& Param : Algo->Params)
	{
		if (Param.Group != CurrentGroup)
		{
			CurrentGroup = Param.Group;
			if (!CurrentGroup.IsEmpty())
			{
				AgentBox->AddSlot().AutoHeight()
					.Padding(FMargin(0.f, bFirstGroup ? 8.f : 12.f, 0.f, 2.f))
				[
					Text(CurrentGroup, 9, true, Ui().Dim)
				];
			}
			else if (bFirstGroup)
			{
				// no heading, but keep the block off the hint paragraph
				AgentBox->AddSlot().AutoHeight()[Spacer(1.f)];
			}
		}
		AgentBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 5.f, 0.f, 0.f))
		[AlgoParamRow(Param)];
		bFirstGroup = false;
	}
}

void STestPlatformUI::RebuildRunSettings()
{
	if (!RunBox.IsValid() || !Api.IsValid())
	{
		return;
	}
	RunBox->ClearChildren();

	RunBox->AddSlot().AutoHeight()
	[
		NumberedTitle(TEXT("6"), LOCTEXT("RunTitle", "运行设置").ToString(),
			LOCTEXT("RunAside", "世界设置").ToString())
	];

	RunBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f)[Text(LOCTEXT("Timestep", "时间步长").ToString(), 10, false, Ui().Muted)]
		// The value is the clock the backend reports, not this build's default:
		// 0.05 s · 20 Hz was a constant that only held while run.fixed_delta_seconds
		// happened to be 0.05. The widget is held in a member because this row is
		// re-created on every RebuildRunSettings (RunBox->ClearChildren above), and
		// the poll has to keep writing into the live one; UpdateTimestepText below
		// fills it now and on every chrome update. Same font/colour as Text().
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SAssignNew(TimestepText, STextBlock)
			.Text(FText::FromString(TEXT("—")))
			.Font(F(10, true))
			.ColorAndOpacity(FSlateColor(Ui().Text))
		]
	];
	// Fill the fresh widget immediately: the next chrome update is up to a tick
	// away, and a dash for that long while a session is already running would be
	// a new lie in place of the old one.
	UpdateTimestepText();

	// background traffic
	TSharedRef<SWrapBox> TrafficWrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	for (const FTrafficInfo& Traffic : Api->Traffic())
	{
		const FString Id = Traffic.Id;
		const FString Label = Traffic.Id == TEXT("none")
			? Traffic.Name
			: FString::Printf(TEXT("%s %d"), *Traffic.Name, Traffic.Vehicles);
		TrafficWrap->AddSlot()
		[
			Chip(Label, Id == Config.TrafficId, [this, Id]()
			{
				Config.TrafficId = Id;
				RebuildRunSettings();
				RebuildSummary();
			})
		];
	}
	RunBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
		[Text(LOCTEXT("Traffic", "背景车").ToString(), 10, false, Ui().Muted)]
		+ SHorizontalBox::Slot().FillWidth(1.f)[TrafficWrap]
	];

	TSharedRef<SWrapBox> RecordWrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	RecordWrap->AddSlot()[Chip(TEXT("recorder"), true, nullptr)];
	RecordWrap->AddSlot()[Chip(TEXT("关闭"), false, nullptr)];
	RunBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
		[Text(LOCTEXT("Record", "录制").ToString(), 10, false, Ui().Muted)]
		+ SHorizontalBox::Slot().FillWidth(1.f)[RecordWrap]
	];

	TSharedRef<SWrapBox> ExportWrap = SNew(SWrapBox).UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(6.f, 6.f));
	ExportWrap->AddSlot()[Chip(TEXT("metrics.csv"), true, nullptr)];
	ExportWrap->AddSlot()[Chip(TEXT("events.json"), true, nullptr)];
	ExportWrap->AddSlot()[Chip(TEXT("config.json"), false, nullptr)];
	RunBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
		[Text(LOCTEXT("Export", "导出").ToString(), 10, false, Ui().Muted)]
		+ SHorizontalBox::Slot().FillWidth(1.f)[ExportWrap]
	];
}

void STestPlatformUI::RebuildSummary()
{
	if (!SummaryBox.IsValid() || !Api.IsValid())
	{
		return;
	}
	SummaryBox->ClearChildren();

	const FMapInfo* Map = Api->FindMap(Config.MapId);
	const FVehicleInfo* Vehicle = Api->Vehicles().FindByPredicate(
		[this](const FVehicleInfo& Info) { return Info.Id == Config.EgoBlueprint; });
	const FWeatherInfo* Weather = Api->Weather().FindByPredicate(
		[this](const FWeatherInfo& Info) { return Info.Id == Config.WeatherId; });
	const FMapPreset* Preset = Api->PresetsFor(Config.MapId).FindByPredicate(
		[this](const FMapPreset& Info) { return Info.Id == Config.RoutePresetId; });

	SummaryBox->AddSlot()
	[
		Card(SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				NumberedTitle(TEXT("="), LOCTEXT("Summary", "本次配置").ToString(),
					LOCTEXT("SummaryAside", "待确认").ToString())
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[KV(LOCTEXT("SumMap", "地图").ToString(), Map ? Map->Id : TEXT("—"))]
			+ SVerticalBox::Slot().AutoHeight()
			[KV(LOCTEXT("SumEgo", "主车").ToString(), Vehicle ? Vehicle->Name : TEXT("—"))]
			+ SVerticalBox::Slot().AutoHeight()
			[KV(LOCTEXT("SumRoute", "路线").ToString(), Preset ? PresetLabel(*Preset) : TEXT("—"))]
			+ SVerticalBox::Slot().AutoHeight()
			[
				// 自定义 is a preset of its own: /weather lists no FWeatherInfo for
				// it, so without this the summary would print "—" (or, worse, a
				// named preset the user already left).
				KV(LOCTEXT("SumWeather", "天气").ToString(),
					IsCustomWeatherSelected() ? CustomWeatherName()
						: (Weather ? Weather->Name : TEXT("—")))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[KV(LOCTEXT("SumAgent", "算法").ToString(), Config.AlgoId)]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				WrappedText(LOCTEXT("SumHint",
					"路线按 xodr 生成（road_id / lane_id / s），坐标用到时才解析：首尾点解析失败会报错，中间点解析不到会跳过。").ToString(),
					Ui().RightCardContentWidth(), 9, false, Ui().Warn)
			])
	];
}

// ---------------------------------------------------------------------- //
// bottom bar
// ---------------------------------------------------------------------- //
TSharedRef<SWidget> STestPlatformUI::MakeBottomBar()
{
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Shell))
		.Padding(FMargin(14.f, 8.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SAssignNew(StatusText, STextBlock).Font(F(10))
				.ColorAndOpacity(FSlateColor(Ui().Muted))
			]
			// The run bar owns every run-time verb and the run-time status line.
			//
			// This slot used to hold a second stop button gated on
			// Session.IsRunning(). That gate fixed F3 (it kept the button out of the
			// config screen, where nothing was running) but it also put a *second*
			// copy of the destructive verb on screen exactly while the run bar was
			// already carrying it -- and the two sat one above the other.
			//
			// The rule is now structural rather than a visibility lambda: while
			// bRunMode, this whole bar collapses (see BottomBarVisibility), so it
			// cannot show a verb or a status line the run bar already shows. The
			// button itself is gone, not merely hidden, so no future gate can bring
			// a second stop path back.
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SButton).ButtonStyle(&BtnPrimary()).ContentPadding(FMargin(26.f, 9.f))
				.IsEnabled_Lambda([this]() { return !bStopping; })
				.OnClicked_Lambda([this]() { OnPrimaryClicked(); return FReply::Handled(); })
				[
					SAssignNew(PrimaryBottomLabel, STextBlock)
					.Text(LOCTEXT("Enter2", "进入 CARLA 世界 →"))
					.Font(F(12, true)).ColorAndOpacity(FSlateColor(Ui().Ink))
				]
			]
		];
}

TSharedRef<SWidget> STestPlatformUI::MakeLoadingOverlay()
{
	return SNew(SBorder)
		.BorderImage(&Brush(FLinearColor(0.030f, 0.040f, 0.052f, 0.97f)))
		.Padding(FMargin(28.f, 22.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SAssignNew(LoadingText, STextBlock).Text(FText::FromString(TEXT("正在加载地图…")))
				.Font(F(14, true)).ColorAndOpacity(FSlateColor(Ui().Text))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				Text(LOCTEXT("LoadingHint",
					"首次加载一张地图约 20–40 s，之后切换同一张地图会复用已加载的世界。").ToString(),
					10, false, Ui().Muted)
			]
		];
}

// ---------------------------------------------------------------------- //
// actions
// ---------------------------------------------------------------------- //
void STestPlatformUI::OnSelectMap(const FString& MapId)
{
	bInitialMapLoaded = true;
	Config.MapId = MapId;
	const TArray<FMapPreset>& Presets = Api.IsValid() ? Api->PresetsFor(MapId) : TArray<FMapPreset>();
	if (Presets.Num() > 0)
	{
		const bool bStillValid = Presets.ContainsByPredicate(
			[this](const FMapPreset& P) { return P.Id == Config.RoutePresetId; });
		if (!bStillValid)
		{
			Config.RoutePresetId = Presets[0].Id;
		}
	}
	RebuildMapRows();
	RebuildRouteChips();
	RebuildSummary();
	if (Api.IsValid())
	{
		Api->SelectMap(MapId);
	}
	// heavy maps block the game thread for a while: warn first, then load
	if (MapId == TEXT("Town10HD") || MapId == TEXT("Town12") || MapId == TEXT("Town13"))
	{
		SetStatus(FString::Printf(
			TEXT("%s 是高清地图，加载期间引擎会阻塞 30–90 s（界面暂不响应属正常），加载完会立刻恢复"),
			*MapId), true);
	}

	// live switch: load the map now, so the viewport follows the selection
	LoadSelectedMap([this](bool bOk)
	{
		if (bOk)
		{
			SetStatus(FString::Printf(TEXT("已加载 %s，点“进入 CARLA 世界”开始运行"), *Config.MapId));
		}
	});
}

void STestPlatformUI::LoadSelectedMap(TFunction<void(bool)> Done)
{
	if (!Api.IsValid() || Config.MapId.IsEmpty())
	{
		if (Done)
		{
			Done(false);
		}
		return;
	}
	if (bLoadingMap)
	{
		// Backend load_world / OpenLevel is already in flight: queue the latest request.
		QueuedMapId = Config.MapId;
		if (Done)
		{
			Done(false);
		}
		return;
	}

	// Stage 1: Non-blocking background preload via LoadPackageAsync.
	// Clicking another map during this stage immediately supersedes the old
	// preload (no OpenLevel has started yet).
	const uint64 Serial = ++LoadMapRequestSerial;
	if (OnPreloadMapAsync)
	{
		bPreloadingMap = true;
		PreloadingMapId = Config.MapId;
		if (LoadingBox.IsValid())
		{
			LoadingBox->SetVisibility(EVisibility::Visible);
		}
		if (LoadingText.IsValid())
		{
			LoadingText->SetText(FText::FromString(
				FString::Printf(TEXT("正在后台异步预加载 %s …"), *PreloadingMapId)));
		}
		SetStatus(FString::Printf(
			TEXT("正在后台异步预加载 %s …（界面可正常操作）"), *PreloadingMapId));

		TWeakPtr<STestPlatformUI> WeakSelf = SharedThis(this);
		OnPreloadMapAsync(PreloadingMapId, [WeakSelf, Serial, Done = MoveTemp(Done)](bool /*bPreloaded*/) mutable
		{
			TSharedPtr<STestPlatformUI> Self = WeakSelf.Pin();
			if (!Self.IsValid() || Serial != Self->LoadMapRequestSerial)
			{
				if (Done)
				{
					Done(false);
				}
				return;
			}
			Self->bPreloadingMap = false;
			Self->PreloadingMapId.Reset();
			Self->BeginBackendPreviewMap(MoveTemp(Done));
		});
		return;
	}

	BeginBackendPreviewMap(MoveTemp(Done));
}

void STestPlatformUI::BeginBackendPreviewMap(TFunction<void(bool)> Done)
{
	if (!Api.IsValid() || Config.MapId.IsEmpty())
	{
		if (Done)
		{
			Done(false);
		}
		return;
	}
	bLoadingMap = true;
	LoadStartedAt = FPlatformTime::Seconds();
	// The freeze this request causes is the load itself, not a tick stall: open
	// the window TickRefresh checks before it keeps an interruption trace.
	LoadBlockFrom = LoadStartedAt;
	LoadBlockTo = 0.0;
	bBusy = true;
	SyncCarlaProbeWindow();
	if (LoadingBox.IsValid())
	{
		LoadingBox->SetVisibility(EVisibility::Visible);
	}
	if (LoadingText.IsValid())
	{
		LoadingText->SetText(FText::FromString(
			FString::Printf(TEXT("资产已预热，正在切换场景 %s …"), *Config.MapId)));
	}
	SetStatus(FString::Printf(TEXT("资产已预热，正在切换场景 %s …"), *Config.MapId));

	// The module's map gate records which load was requested by this panel:
	// that is the only world change an entry run keeps its panel through.
	if (OnPreviewRequest)
	{
		OnPreviewRequest(Config.MapId);
	}
	Api->PreviewMap(Config, [this, Done](bool bOk, const FSessionStatus& Status, const FString& Error)
	{
		// POST /sessions/preview_map answers as soon as the backend has *started*
		// the world load: preview_async sets state=preview_loading and returns
		// immediately, because client.load_world blocks the simulator for tens of
		// seconds. Treating that ack as "loaded" was the whole of the first-click
		// failure after a stop: the click ran straight on to /start, which pushes
		// the algorithm parameters, and the backend refuses that while it is
		// loading ("当前状态 preview_loading 不能改算法参数"). The second click
		// then worked because by then the load had finished. So the click now
		// completes on the poll that reports `preview` (see SetSessionStatus /
		// CompletePendingLoad), never on the ack.
		// The answer names the session this request created. The module needs
		// that id to attribute an error: the session this request replaced dies
		// in `error` when it is destroyed, and that late error must not be
		// taken for a failure of this request (B8).
		if (bOk && Status.bValid && OnPreviewSessionAck)
		{
			OnPreviewSessionAck(Status);
		}
		const bool bStillLoading = bOk && Status.bValid
			&& Status.State == TEXT("preview_loading");
		// A newer map selection supersedes this load entirely; its queued load
		// starts below and this click honestly reports "not entered".
		const bool bSuperseded = !QueuedMapId.IsEmpty();
		if (bStillLoading && !bSuperseded)
		{
			PendingLoadSessionId = Status.Id;
			PendingLoadMapId = Config.MapId;
			PendingLoadDone = Done;
			// The 300 s "never stay in loading forever" guard now measures the
			// load itself, not the round trip of the request that started it.
			LoadStartedAt = FPlatformTime::Seconds();
			LastPendingLoadContactAt = LoadStartedAt;
			SetStatus(FString::Printf(TEXT("正在加载地图 %s …"), *Config.MapId));
			UE_LOG(LogTestPlatformUI, Log,
				TEXT("load ack: session %s is preview_loading, waiting for the world before starting (map %s)"),
				*Status.Id, *Config.MapId);
			GLog->Flush();
			return;
		}
		bLoadingMap = false;
		bBusy = false;
		LoadBlockTo = FPlatformTime::Seconds();
		SyncCarlaProbeWindow();
		if (LoadingBox.IsValid())
		{
			LoadingBox->SetVisibility(EVisibility::Collapsed);
		}
		if (bSuperseded)
		{
			const FString Next = QueuedMapId;
			QueuedMapId.Reset();
			if (Next != this->Config.MapId)
			{
				this->Config.MapId = Next;
				this->RebuildMapRows();
			}
			this->LoadSelectedMap(nullptr);
			if (Done)
			{
				Done(false);
			}
			return;
		}
		if (bOk)
		{
			Session = Status;
			SessionId = Status.Id;
			SessionMapId = Config.MapId;
			SetStatus(FString::Printf(TEXT("已加载 %s，点“进入 CARLA 世界”开始运行"), *Config.MapId));
			RebuildSummary();
		}
		else
		{
			// The load never started (bad map id, backend gone): no world change
			// for this map is coming, so the module drops it as the expected
			// preview and only a live, requested one can keep the panel armed.
			if (OnPreviewFailed)
			{
				OnPreviewFailed();
			}
			SetStatus(FString::Printf(TEXT("加载地图失败：%s"), *Error), true);
		}
		if (Done)
		{
			Done(bOk);
		}
	});
}

void STestPlatformUI::CompletePendingLoad(
	const FSessionStatus& Status, bool bOk, const FString& Error)
{
	// One completion per load: take the callback out first so a re-entrant poll
	// (or the timeout guard) cannot run it twice.
	TFunction<void(bool)> Done = MoveTemp(PendingLoadDone);
	PendingLoadDone = nullptr;
	// The map this load asked for, even if the selection moved on meanwhile.
	const FString LoadedMapId = PendingLoadMapId.IsEmpty() ? Config.MapId : PendingLoadMapId;
	PendingLoadSessionId.Reset();
	PendingLoadMapId.Reset();
	bLoadingMap = false;
	bBusy = false;
	LoadStartedAt = 0.0;
	LoadBlockTo = FPlatformTime::Seconds();
	LastPendingLoadContactAt = 0.0;
	SyncCarlaProbeWindow();
	if (LoadingBox.IsValid())
	{
		LoadingBox->SetVisibility(EVisibility::Collapsed);
	}
	// A map selected while this load was running supersedes it: the load did
	// happen, but the click that waited must not start a run in a world that is
	// about to be replaced.
	const bool bSuperseded = !QueuedMapId.IsEmpty();
	UE_LOG(LogTestPlatformUI, Log,
		TEXT("load done: session %s state %s -> %s; completing the waiting click (map %s)"),
		*Status.Id, *Status.State, bOk ? TEXT("loaded") : TEXT("failed"), *LoadedMapId);
	GLog->Flush();
	if (!bOk)
	{
		// The world never arrived: drop the expected preview so the module does
		// not keep the panel armed for a map load it will never see.
		if (OnPreviewFailed)
		{
			OnPreviewFailed();
		}
		SetStatus(FString::Printf(TEXT("加载地图失败（%s）：%s"), *LoadedMapId, *Error), true);
	}
	else
	{
		Session = Status;
		SessionId = Status.Id;
		SessionMapId = LoadedMapId;
		SetStatus(FString::Printf(TEXT("已加载 %s，点“进入 CARLA 世界”开始运行"), *LoadedMapId));
		RebuildSummary();
	}
	if (Done)
	{
		Done(bOk && !bSuperseded);
	}
	if (bSuperseded)
	{
		const FString Next = QueuedMapId;
		QueuedMapId.Reset();
		if (Next != this->Config.MapId)
		{
			this->Config.MapId = Next;
			this->RebuildMapRows();
		}
		this->LoadSelectedMap(nullptr);
	}
}

void STestPlatformUI::OnPrimaryClicked()
{
	if (bBusy || bLoadingMap)
	{
		return;
	}
	if (Session.IsRunning() || bRunMode)
	{
		// 返回配置 / 收起配置: a *view* verb. The session keeps running and the
		// camera keeps following it. It used to call StopSessionNow() while the
		// label said 返回配置 -- text said "go back", the action destroyed the
		// session. Stopping is 「停止」 on the run bar, and only that.
		SetRunExpanded(!bRunExpanded);
		return;
	}
	// entering the world: make sure the selected map is the one that is loaded
	if (SessionId.IsEmpty() || SessionMapId != Config.MapId || !Session.IsPreviewing())
	{
		LoadSelectedMap([this](bool bOk)
		{
			if (bOk)
			{
				StartSessionNow();
			}
		});
		return;
	}
	StartSessionNow();
}

void STestPlatformUI::BeginLoadAndStart()
{
	LoadSelectedMap([this](bool bOk)
	{
		if (bOk)
		{
			StartSessionNow();
		}
	});
}

void STestPlatformUI::StartSessionNow()
{
	if (!Api.IsValid() || SessionId.IsEmpty())
	{
		SetStatus(LOCTEXT("NoSession", "还没有可用的会话，请先选地图").ToString(), true);
		return;
	}
	bBusy = true;
	SetStatus(LOCTEXT("Starting", "启动主车…").ToString());
	// The session config was posted when the map was previewed, and /start builds
	// the agent from *that* copy: parameter edits made after the preview would be
	// invisible to it. Push the current parameter block first, so what starts is
	// what the panel shows. A failed push is reported, never silently skipped --
	// starting with stale parameters and calling it success is the bug this
	// whole change exists to remove.
	Api->SetAlgorithm(SessionId, Config,
		[this](bool bOk, const FString& Error)
	{
		if (!bOk)
		{
			bBusy = false;
			SetStatus(FString::Printf(TEXT("启动失败：参数未能下发（%s）"), *Error), true);
			return;
		}
		Api->StartSession(SessionId,
			[this](bool bStarted, const FSessionStatus& Status, const FString& StartError)
		{
			bBusy = false;
			if (bStarted)
			{
				Session = Status;
				// The panel stays up in its minimal state (top bar + run bar); the
				// world takes the screen behind it. Hiding the whole panel here is
				// what left a running session with no way to stop it (F1).
				SetSessionRunning(true);
				SetStatus(LOCTEXT("Running3", "运行中").ToString());
			}
			else
			{
				SetStatus(FString::Printf(TEXT("启动失败：%s"), *StartError), true);
			}
		});
	});
}

void STestPlatformUI::StopSessionNow()
{
	if (!Api.IsValid() || SessionId.IsEmpty())
	{
		return;
	}
	bBusy = true;
	bStopArmed = false;
	SetSessionStopping(true);
	SetStatus(LOCTEXT("Stopping", "停止中…").ToString());
	Api->StopSession(SessionId, [this](bool bOk, const FSessionStatus& Status, const FString& Error)
	{
		bBusy = false;
		Session = Status;
		// Run mode ends here and the config screen comes back. The module's own
		// restore path (HandleSessionState) does the same on a polled `stopped`,
		// so the panel returns whether the stop came from this button or from the
		// backend ending the run by itself (arrival / max_duration_s).
		SetSessionRunning(false);
		// No export verb in the panel: the backend writes the run's files as the
		// session ends (session_runner._export), and the result page downloads them
		// from /sessions/<id>/*.csv|json. The status line says where they land, not
		// that a button exported them.
		SetStatus(bOk
			? LOCTEXT("Stopped", "已停止，结果写在 runs/<session_id>/").ToString()
			: FString::Printf(TEXT("停止失败：%s"), *Error), !bOk);
	});
}



void STestPlatformUI::SetStatus(const FString& InText, bool bWarn)
{
	StatusDetail = InText;
	bWarnStatus = bWarn;
	UpdateChrome();
}

void STestPlatformUI::SetUIVisible(bool bVisible)
{
	bUIVisible = bVisible;
}

void STestPlatformUI::SetSessionStatus(const FSessionStatus& Status)
{
	// Whether a load is in flight is a fact the top bar needs even when the rest
	// of the session status is suppressed below: /health cannot answer honestly
	// during it (see UpdateChrome). /sessions/current is where the backend says
	// it, so read it before the early return.
	SetSessionLoadInFlight(Status.bValid && Status.State == TEXT("preview_loading"));
	// A click that asked for the world is waiting on this load (see
	// LoadSelectedMap). Its completion is the poll that says the world is there,
	// or one that says the load failed -- never the ack of the request that
	// started it. Handled before the busy return below, because the busy flags
	// are exactly what is held open while waiting.
	if (!PendingLoadSessionId.IsEmpty() && Status.bValid
		&& Status.Id == PendingLoadSessionId)
	{
		if (Status.State == TEXT("preview"))
		{
			CompletePendingLoad(Status, true, FString());
			return;
		}
		if (Status.State == TEXT("error") || Status.State == TEXT("stopped")
			|| Status.State == TEXT("finished"))
		{
			CompletePendingLoad(Status, false,
				Status.Error.IsEmpty()
					? FString::Printf(TEXT("后端报告状态 %s，地图没有加载"), *Status.State)
					: Status.Error);
			return;
		}
		// preview_loading: still loading, keep waiting. This answer is the
		// contact that keeps the TickRefresh deadline pushed out.
		LastPendingLoadContactAt = FPlatformTime::Seconds();
	}
	else if (!PendingLoadSessionId.IsEmpty() && Status.bValid
		&& (Status.State == TEXT("none")
			|| (!Status.Id.IsEmpty() && Status.Id != PendingLoadSessionId)))
	{
		// The backend restarted (state=none) or moved on to a different session
		// while we were waiting on PendingLoadSessionId. Release bLoadingMap/bBusy
		// immediately instead of sitting wedged until the 300 s timeout so
		// startup auto-load or user clicks can recover right away.
		UE_LOG(LogTestPlatformUI, Warning,
			TEXT("pending load %s vanished on backend (current=%s state=%s); clearing stale load lock"),
			*PendingLoadSessionId, *Status.Id, *Status.State);
		GLog->Flush();
		CompletePendingLoad(Status, false, TEXT("后端已重启，正在重新加载地图"));
	}
	if (bBusy || bLoadingMap)
	{
		return;
	}
	Session = Status;
	if (Status.bValid && !Status.Id.IsEmpty())
	{
		SessionId = Status.Id;
	}
	// Run mode follows the *polled* state, but only a definite answer may end it.
	//
	// `running` and `stopping` are a run. `stopped` / `finished` / `error` are the
	// ways out of one, and each of them is final. `preview` and `created` are
	// neither: a poll that was issued before POST /start came back can land after
	// the start did, and honouring its `preview` would drop the panel back to the
	// config screen for a frame and then re-enter the run -- a flicker at best,
	// and exactly the kind of "which state am I in" confusion F2 is about. So a
	// run is entered on `running`/`stopping` and left only on a terminal state.
	if (Status.IsRunning() || Status.State == TEXT("stopping"))
	{
		SetSessionStopping(Status.State == TEXT("stopping"));
		SetSessionRunning(true);
	}
	else if (Status.State == TEXT("stopped") || Status.State == TEXT("finished")
		|| Status.State == TEXT("error"))
	{
		SetSessionRunning(false);
	}
	if (Status.IsRunning())
	{
		// Only the run-to-run refresh: this line is shown by the **run bar**, and
		// the run bar is now the only place that prints a run status. It must use
		// RunStatusLine()'s format, because this string used to reach the bottom
		// bar as 「运行中 · 0.0 km/h · 22.6 s」 while the run bar said
		// 「运行中 · 0.0 km/h · 00:23」 -- the same fact, printed twice, in two
		// formats. One formatter, one format.
		SetStatus(RunStatusLine());
	}
	UpdateChrome();
}

void STestPlatformUI::SetFrameRate(float FrameSeconds, bool bVisible, float MaxFpsClamp)
{
	// TestPlatform.Fps 0 hides the chip for a clean capture. Visibility is the
	// whole chip (border included), not just its text.
	if (FpsChipBox.IsValid())
	{
		FpsChipBox->SetVisibility(bVisible ? EVisibility::Visible : EVisibility::Collapsed);
	}
	if (!bVisible || !FpsChipText.IsValid() || FrameSeconds <= 0.f)
	{
		return;
	}

	// A number, from a real measurement: the module passes the smoothed wall-clock
	// frame interval it measured in TickRuntime. Nothing here is a constant or a
	// value the backend reported.
	//
	// Below 10 fps the integer would lie: 0.6 fps rounds to "1 fps", which is a
	// 67 % overstatement in exactly the regime the heavy CARLA scene lives in. So
	// the sub-10 range keeps one decimal, and the ms value beside it stays exact.
	const float FrameMs = FrameSeconds * 1000.f;
	const float RawFps = 1.f / FrameSeconds;
	const FString FpsText = (RawFps < 9.95f)
		? FString::Printf(TEXT("%.1f fps"), RawFps)
		: FString::Printf(TEXT("%d fps"), FMath::RoundToInt(RawFps));
	FpsChipText->SetText(FText::FromString(
		FString::Printf(TEXT("%s · %.1f ms"), *FpsText, FrameMs)));

	// Colour by absolute frame rate only -- a threshold, not a judgement about
	// whether that is fast enough for any particular map.
	const float Fps = RawFps;
	const FLinearColor ChipColor = (Fps >= 50.f) ? Ui().Muted : ((Fps >= 25.f) ? Ui().Text : Ui().Warn);
	FpsChipText->SetColorAndOpacity(FSlateColor(ChipColor));

	FString Tip = FString::Printf(
		TEXT("实时帧率：%s，平均帧时间 %.1f ms（本机实测帧间隔，0.5 s 平滑）"),
		*FpsText, FrameMs);
	if (MaxFpsClamp > 0.f)
	{
		// Only claim a clamp when the engine really has one set. "接近" rather than
		// "等于": the smoothed value never lands exactly on the cap.
		const int32 ClampFps = FMath::RoundToInt(MaxFpsClamp);
		if (Fps >= static_cast<float>(ClampFps) - 1.f)
		{
			Tip += FString::Printf(
				TEXT("；读数已贴住 t.MaxFPS=%d 的上限，也就是说这是被钳住的，不是这台机器的极限"),
				ClampFps);
		}
		else
		{
			Tip += FString::Printf(
				TEXT("；t.MaxFPS=%d 设了上限，当前读数低于它，说明瓶颈在别处"),
				ClampFps);
		}
	}
	else
	{
		Tip += TEXT("；t.MaxFPS 未设上限（<=0），这个数就是当前的真实渲染速度");
	}
	FpsChipText->SetToolTipText(FText::FromString(Tip));
}

void STestPlatformUI::SetSessionLoadInFlight(bool bInFlight)
{
	const bool bChanged = bSessionLoadInFlight != bInFlight;
	bSessionLoadInFlight = bInFlight;
	if (bChanged)
	{
		// The backend's own load window (see TickRefresh): a world load blocks
		// this thread whether or not a panel click started it.
		const double At = FPlatformTime::Seconds();
		if (bInFlight)
		{
			SessionLoadInFlightFrom = At;
			SessionLoadInFlightTo = 0.0;
		}
		else
		{
			SessionLoadInFlightTo = At;
		}
		SyncCarlaProbeWindow();
	}
}

void STestPlatformUI::SyncCarlaProbeWindow()
{
	const bool bBlocked = IsCarlaProbeBlocked();
	if (bBlocked == bProbeBlocked)
	{
		return;
	}
	bProbeBlocked = bBlocked;
	if (!Api.IsValid())
	{
		return;
	}
	if (bBlocked)
	{
		// A probe issued now would only measure the blocked simulator, and an
		// answer already in flight was measured in the same window: drop both.
		Api->InvalidateCarlaState();
	}
	else
	{
		// The load is over: ask now rather than waiting up to 5 s for the next
		// poll, and force=true so the backend does not hand back the verdict it
		// cached while the world was loading.
		LastHealthPollAt = FPlatformTime::Seconds();
		Api->LoadHealth(/*bForce=*/true);
	}
	UpdateChrome();
}

void STestPlatformUI::ReloadCatalog()
{
	LastCatalogAttemptAt = FPlatformTime::Seconds();
	if (Api.IsValid())
	{
		// No "rebuild on the next tick" flag here: the next tick would rebuild
		// from the cache that has not been replaced yet. TickRefresh rebuilds
		// when CatalogRevision() moves, which is when the answer has landed.
		Api->LoadCatalog();
	}
}

bool STestPlatformUI::IsBackendReady() const
{
	return Api.IsValid() && Api->IsReady();
}

bool STestPlatformUI::IsBackendReachable() const
{
	if (!Api.IsValid())
	{
		return false;
	}
	// Nothing listening on the port outranks every answer the panel holds: no
	// process can answer from a port nobody holds, so the last /health reply is
	// already history. This is what makes an outage visible in ~0.5 s instead of
	// waiting out the 12 s request timeout (and it is the asymmetry that keeps
	// the gate honest: a *listening* port proves nothing, so it is not used to
	// turn "not reachable" back into "reachable").
	if (Api->IsBackendPortClosed())
	{
		return false;
	}
	// HasBackendAnswer() keeps the gate from claiming "not running" before the
	// first /health has come back: until then the state is simply unknown, and
	// "unknown" must not read as "the process is dead".
	return Api->HasBackendAnswer() && Api->IsBackendResponding();
}

bool STestPlatformUI::IsBackendPortListening() const
{
	return Api.IsValid() && Api->BackendPortState() == FTestPlatformApi::EBackendPortState::Listening;
}

// ---------------------------------------------------------------------- //
// the backend gate — the config page hides behind it
// (state machine: Source/TestPlatform/Public/TestPlatformBackendStartState.h)
// ---------------------------------------------------------------------- //
bool STestPlatformUI::BackendAutoStartEnabled() const
{
	// Two switches decide this (the project setting and the cvar) and the module
	// owns both, so the panel asks instead of reading them; default to on if
	// nothing is bound, because the gate's automatic path is what the page was
	// built around.
	return IsBackendAutoStartEnabled ? IsBackendAutoStartEnabled() : true;
}

FText STestPlatformUI::GateTitle() const
{
	if (bGateFailed)
	{
		return LOCTEXT("GateFailedTitle", "后端没有就绪");
	}
	// A dead process is not a starting one. The title is the one line the eye
	// lands on, so the difference between 「还在启动」 and 「已经退出了」 belongs
	// here rather than in the small print under it.
	if (bGateProcessGone)
	{
		return LOCTEXT("GateTitleGone", "后端进程已退出");
	}
	return LOCTEXT("GateTitle", "正在启动后端");
}

FText STestPlatformUI::GateProgress() const
{
	if (bGateFailed)
	{
		// The verdict below says it all; a frozen "0.0 s" next to it would read
		// as a stalled clock.
		return FText::GetEmpty();
	}
	// 阶段 + 已等待秒数. The seconds are the proof that the panel is alive and
	// the wait is bounded: a gate without a clock is indistinguishable from a
	// hang, which is exactly what the old "waiting" state looked like.
	const double Elapsed = FMath::Max(0.0, FPlatformTime::Seconds() - GateOpenedAt);
	FString Phase;
	if (bGateProcessGone)
	{
		// Port closed and nothing answering: no amount of waiting turns that into
		// an answer, and 「等待后端应答…」 was the sentence that made an outage look
		// like a slow start for a whole minute. Say what is actually true, and say
		// what the panel is doing about it (it relaunches once per gate episode).
		Phase = (bBackendStartPending || !bGateLaunchIssued)
			? FString::Printf(TEXT("后端进程已退出（%s 无监听），正在启动新的后端…"),
				*FTestPlatformApi::RootUrl())
			: FString::Printf(TEXT("后端进程已退出（%s 无监听）"),
				*FTestPlatformApi::RootUrl());
	}
	else
	{
		switch (GatePhase)
		{
		case TestPlatformBackendStart::EPhase::Launching:
			Phase = LOCTEXT("GatePhaseLaunching", "正在启动后端进程…").ToString();
			break;
		case TestPlatformBackendStart::EPhase::Catalog:
			Phase = LOCTEXT("GatePhaseCatalog", "正在加载地图与车辆清单…").ToString();
			break;
		case TestPlatformBackendStart::EPhase::Probing:
		case TestPlatformBackendStart::EPhase::None:
		default:
			// A listening port separates "nobody is there" from "it is there but
			// has not answered yet". A 20 s-per-request backend used to read as a
			// slow start here; naming the listener gives the user the one fact the
			// panel actually holds.
			Phase = IsBackendPortListening()
				? FString::Printf(TEXT("后端在，但还没有应答（%s 在监听）"), *FTestPlatformApi::RootUrl())
				: LOCTEXT("GatePhaseProbing", "等待后端应答…").ToString();
			break;
		}
	}
	return FText::FromString(FString::Printf(TEXT("%s %.1f s"), *Phase, Elapsed));
}

FText STestPlatformUI::GateHint() const
{
	if (bGateFailed)
	{
		if (IsBackendReachable())
		{
			// Up but useless: restarting cannot fix a catalog the backend refuses
			// to serve, so point at its own error output instead of at 「重试」.
			// (The line above already says *what* is missing, so this one is only
			// about what to do.)
			return LOCTEXT("GateHintCatalog",
				"先看终端窗口里后端报的错，再点「重试」重新读取；重新启动一个后端没有用——"
				"第二个实例绑不上同一个端口。");
		}
		// The verdict above already says the process never answered; this line is
		// the way out, not a second diagnosis.
		return LOCTEXT("GateHintProcess",
			"点「重试」重新发起启动；或点「手动启动」自己开一个终端跑 launch.ps1；"
			"「日志位置」会写出窗口标题与命令。");
	}
	if (!IsBackendReachable())
	{
		if (!BackendAutoStartEnabled())
		{
			return LOCTEXT("GateHintNoAuto",
				"后端自动启动已关闭（BackendAutoStart / TestPlatform.BackendAutoStart），"
				"需要你启动它；起来之后这个页面会自己打开，不用刷新。");
		}
		if (bGateProcessGone)
		{
			// A dead process needs a different action from a slow one: restarting
			// is the fix, and the gate already issued it once for this episode.
			return LOCTEXT("GateHintGone",
				"后端进程已经不在了，面板会重新启动一个新的后端；它起来后这个页面会自己打开，"
				"不用刷新。想自己开就在终端里跑 launch.ps1（「日志位置」会写出命令）。");
		}
		return LOCTEXT("GateHintWaiting",
			"地图、路线、车辆与算法都由后端提供；它启动后这个页面会自己打开，不用刷新。");
	}
	return LOCTEXT("GateHintCatalogLoading", "后端已应答，正在读取地图、车辆与算法列表。");
}

FText STestPlatformUI::GateVerdict() const
{
	const int32 WindowSeconds = FMath::RoundToInt(BackendStartTimeoutSeconds);
	if (IsBackendReachable())
	{
		return FText::FromString(FString::Printf(
			TEXT("后端进程已经启动，但 %d 秒内没有拉到地图与车辆清单（读 %s 没有成功）。"),
			WindowSeconds, *FTestPlatformApi::RootUrl()));
	}
	// A refused launch (the launcher itself said why no process was started)
	// says more than the generic exit wording, so it wins while nothing is
	// listening. It must not win over a port that *is* listening: that would be
	// the user's own manually started backend, and the live fact is the better
	// answer. Note that no other stored text is consulted here -- BackendStartError
	// is 「上次：」 history, and replaying it as the verdict is exactly what kept
	// a killed backend reading 「端口仍在监听」 (STestPlatformUI.cpp:GateVerdict).
	if (bBackendStartRefused && !IsBackendPortListening() && !BackendStartError.IsEmpty())
	{
		return FText::FromString(BackendStartError);
	}
	// The timeout alone cannot tell "the process is gone" from "it is there but
	// slow": both leave the request unanswered. The port is the tie-breaker the
	// panel owns locally, so each sentence below states only the fact that was
	// actually observed. (A 20 s-per-request backend answering nothing for 45 s
	// used to land here as 「进程没有起来」 while something was still listening.)
	if (Api.IsValid() && Api->IsBackendPortClosed())
	{
		return FText::FromString(FString::Printf(
			TEXT("后端进程已退出：%d 秒内 %s 没有应答，端口也没有监听了。"),
			WindowSeconds, *FTestPlatformApi::RootUrl()));
	}
	if (IsBackendPortListening())
	{
		return FText::FromString(FString::Printf(
			TEXT("后端在，但 %d 秒内 %s 没有应答（端口仍在监听：进程没有退出，是请求超时）。"),
			WindowSeconds, *FTestPlatformApi::RootUrl()));
	}
	return FText::FromString(FString::Printf(
		TEXT("后端 %d 秒内 %s 没有应答；端口状态未知，既不能断定进程已退出，也不能断定它在。"),
		WindowSeconds, *FTestPlatformApi::RootUrl()));
}

EVisibility STestPlatformUI::GateVerdictVisibility() const
{
	return bGateFailed ? EVisibility::Visible : EVisibility::Collapsed;
}

EVisibility STestPlatformUI::GateLastErrorVisibility() const
{
	// While red the verdict *is* this text; 「上次」 is for afterwards -- the gate
	// is waiting again (a backend that worked dropped) but has not forgotten why
	// it was red the first time.
	return (!bGateFailed && !BackendStartError.IsEmpty())
		? EVisibility::Visible : EVisibility::Collapsed;
}

EVisibility STestPlatformUI::GateLogVisibility() const
{
	return bShowGateLog ? EVisibility::Visible : EVisibility::Collapsed;
}

EVisibility STestPlatformUI::GateActionsVisibility() const
{
	// Always there: with the automatic start switched off these three are the
	// only way out, and after a timeout they are what the red state is for.
	return EVisibility::Visible;
}

bool STestPlatformUI::IsGateStartEnabled() const
{
	return !bBackendStartPending;
}

FString STestPlatformUI::GateLogText() const
{
	if (GetBackendLogLocation)
	{
		const FString Where = GetBackendLogLocation();
		if (!Where.IsEmpty())
		{
			return Where;
		}
	}
	// The backend writes no log file: it prints to the terminal the launcher
	// opened, so the honest answer is where that window is and what it runs.
	return FString::Printf(
		TEXT("后端把输出打在启动它的终端窗口里（标题「CARLA TestPlatform Backend」），不是文件；"
			 "后端目录 %s，手动命令 pwsh -File launch.ps1 -Port 8765。"),
		TEXT("Source\\TestPlatform\\Platform\\backend"));
}

void STestPlatformUI::OnGateRetryClicked()
{
	// 重试 re-arms the deadline first: the operator pressed it because the wait
	// ran out, so the next window starts now, not 45 s ago.
	GateOpenedAt = FPlatformTime::Seconds();
	bGateFailed = false;
	bGateLaunchIssued = true;
	RequestBackendStart();
}

void STestPlatformUI::OnGateManualClicked()
{
	// 手动启动 is the same launch the automatic path issues (a terminal window
	// running launch.ps1), with the receipt on screen: the window title, the
	// directory and the command, so the user can type in that window and see why
	// the backend is not coming up.
	bShowGateLog = true;
	GateOpenedAt = FPlatformTime::Seconds();
	bGateFailed = false;
	bGateLaunchIssued = true;
	RequestBackendStart();
}

void STestPlatformUI::RequestBackendStart()
{
	if (bBackendStartPending)
	{
		return;
	}
	if (IsBackendReachable())
	{
		// It answers: a second instance cannot bind the port, and the only thing
		// that can still be missing is the catalog. This is the useful verb in the
		// "up but no configuration" failure, and the one place 重试 differs from
		// restarting a process.
		SetStatus(LOCTEXT("BackendAlreadyUp", "后端已在应答，正在重新读取地图与车辆清单…").ToString());
		ReloadCatalog();
		return;
	}
	FString Error;
	if (!OnStartBackend || !OnStartBackend(Error))
	{
		// Refused outright (no pwsh, no backend root, the window could not open):
		// the same red gate the timeout produces, but carrying the launcher's own
		// reason instead of a stopwatch, so the user can act on it.
		bGateFailed = true;
		bBackendStartRefused = true;
		BackendStartError = Error.IsEmpty()
			? LOCTEXT("BackendStartRefused", "启动后端失败：终端窗口没有创建成功").ToString()
			: Error;
		SetStatus(BackendStartError, true);
		return;
	}
	bBackendStartPending = true;
	SetStatus(LOCTEXT("BackendStarting", "正在终端窗口中启动后端…").ToString());
}

TSharedRef<SWidget> STestPlatformUI::MakeBackendGate()
{
	// A scrim, not a card: the gate owns the whole config area while it is up, so
	// it has to read as "this page is not ready yet" and not as a dialog floating
	// over a page that is. The skin is the panel's own, minus the columns it
	// replaces.
	return SNew(SBorder)
		.BorderImage(&Brush(Ui().Shell))
		.Padding(FMargin(24.f))
		[
			SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.MaxDesiredWidth(760.f)
			[
				SNew(SVerticalBox)
				// title
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return GateTitle(); })
					.Font(F(18, true))
					.ColorAndOpacity_Lambda([this]()
					{
						return FSlateColor(bGateFailed ? Ui().Warn : Ui().Text);
					})
				]
				// 阶段 + 已等待秒数
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 10.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return GateProgress(); })
					.Font(F(12, true)).ColorAndOpacity(FSlateColor(Ui().Accent))
				]
				// where it is talking to, so a wrong port is visible at a glance
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 4.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(
						TEXT("后端地址 %s"), *FTestPlatformApi::RootUrl())))
					.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
				]
				// what is happening, and what the user can do about it
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 14.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return GateHint(); })
					.Font(F(11)).ColorAndOpacity(FSlateColor(Ui().Muted))
					.AutoWrapText(true).WrapTextAt(640.f)
					.Justification(ETextJustify::Center)
				]
				// the verdict: only while red
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 12.f, 0.f, 0.f))
				[
					SNew(SBox)
					.Visibility_Lambda([this]() { return GateVerdictVisibility(); })
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return GateVerdict(); })
						.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Warn))
						.AutoWrapText(true).WrapTextAt(640.f)
						.Justification(ETextJustify::Center)
					]
				]
				// 「上次：…」 -- the diagnostic outlives the failure it came from
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 8.f, 0.f, 0.f))
				[
					SNew(SBox)
					.Visibility_Lambda([this]() { return GateLastErrorVisibility(); })
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return FText::FromString(FString::Printf(
								TEXT("上次：%s"), *BackendStartError));
						})
						.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
						.AutoWrapText(true).WrapTextAt(640.f)
						.Justification(ETextJustify::Center)
					]
				]
				// the three ways out of a gate that is not lifting by itself
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 18.f, 0.f, 0.f))
				[
					SNew(SBox)
					.Visibility_Lambda([this]() { return GateActionsVisibility(); })
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SButton)
							.ButtonStyle(&BtnPrimary())
							.ContentPadding(FMargin(18.f, 6.f))
							.IsEnabled_Lambda([this]() { return IsGateStartEnabled(); })
							.ToolTipText(LOCTEXT("GateRetryTip",
								"再等一轮：后端还没应答就重新启动它，已经应答就重新读取地图与车辆清单。"))
							.OnClicked_Lambda([this]()
							{
								OnGateRetryClicked();
								return FReply::Handled();
							})
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									return bBackendStartPending
										? LOCTEXT("GateRetryBusy", "重试中…")
										: LOCTEXT("GateRetry", "重试");
								})
								.Font(F(11, true)).ColorAndOpacity(FSlateColor(Ui().Ink))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SButton)
							.ButtonStyle(&BtnGhost())
							.ContentPadding(FMargin(16.f, 6.f))
							.IsEnabled_Lambda([this]() { return IsGateStartEnabled(); })
							.ToolTipText(LOCTEXT("GateManualTip",
								"在终端窗口里手动启动后端（同 launch.ps1），并把窗口标题与命令显示出来。"))
							.OnClicked_Lambda([this]()
							{
								OnGateManualClicked();
								return FReply::Handled();
							})
							[Text(LOCTEXT("GateManual", "手动启动").ToString(), 11)]
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.ButtonStyle(&BtnGhost())
							.ContentPadding(FMargin(16.f, 6.f))
							.ToolTipText(LOCTEXT("GateLogTip",
								"后端把输出打在启动它的终端窗口里；这里写出窗口标题、目录与命令。"))
							.OnClicked_Lambda([this]()
							{
								bShowGateLog = !bShowGateLog;
								return FReply::Handled();
							})
							[Text(LOCTEXT("GateLog", "日志位置").ToString(), 11)]
						]
					]
				]
				// where the backend's output actually is
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				.Padding(FMargin(0.f, 14.f, 0.f, 0.f))
				[
					SNew(SBox)
					.Visibility_Lambda([this]() { return GateLogVisibility(); })
					[
						SNew(SBorder)
						.BorderImage(&Brush(Ui().Card))
						.Padding(FMargin(10.f, 8.f))
						[
							SNew(STextBlock)
							.Text_Lambda([this]() { return FText::FromString(GateLogText()); })
							.Font(F(10)).ColorAndOpacity(FSlateColor(Ui().Muted))
							.AutoWrapText(true).WrapTextAt(700.f)
						]
					]
				]
			]
		];
}

void STestPlatformUI::UpdateChrome()
{
	// Is the backend process answering right now? Everything the top bar says
	// about the session and its clock is a fact *it* reported, so when it stops
	// answering those chips must go neutral instead of repeating the last answer
	// forever (a dead backend used to leave "会话 · 预览中 / 同步模式 · 20 Hz" on
	// screen while the server chip already said 未知). Reachability also folds
	// in the local port fact, so a closed port flips these chips on the tick it
	// is seen instead of after the next /health poll.
	const bool bBackendUp = IsBackendReachable();
	if (StatusText.IsValid())
	{
		StatusText->SetText(FText::FromString(StatusDetail));
		StatusText->SetColorAndOpacity(FSlateColor(bWarnStatus ? Ui().Warn : Ui().Muted));
	}
	if (SessionChipText.IsValid())
	{
		// 未知 is the only honest word while nothing answers: the last state the
		// backend reported is no longer current, and claiming it is exactly the
		// stale chip the review flagged.
		SessionChipText->SetText(FText::FromString(bBackendUp
			? FString::Printf(TEXT("会话 · %s"), *StateText(Session.State))
			: FString(TEXT("会话 · 未知"))));
		SessionChipText->SetColorAndOpacity(FSlateColor(bBackendUp ? StateColor() : Ui().Dim));
	}
	if (SyncChipText.IsValid())
	{
		// The chip follows the backend's report of the clock it is really
		// running: 20 Hz (or whatever fixed delta) while synchronous, 已失去 once
		// the simulator dropped it, — once there is nothing true to print.
		FString SyncText = TEXT("同步模式 · —");
		FLinearColor SyncColor = Ui().Dim;
		FString SyncTip = TEXT("后端没有报告同步状态");
		if (!bBackendUp)
		{
			// "No answer" is all this chip knows; whether the process is gone is
			// the health chip's question (it has the port), and overstating it
			// here was part of the same mistake.
			SyncTip = TEXT("后端没有应答，同步状态未知");
		}
		else if (Session.bSyncLost)
		{
			SyncText = TEXT("同步模式 · 已失去");
			SyncColor = Ui().Warn;
			SyncTip = Session.SyncLostDetail.IsEmpty()
				? TEXT("模拟器已退出同步模式，仿真仍在运行（按最后已知步长计时）")
				: Session.SyncLostDetail;
		}
		else if (Session.IsActive() && Session.bSyncMode && (Session.TickHz > 0.f || Session.FixedDelta > 0.f))
		{
			// The chip prints the rate the loop was *measured* running at, which is
			// neither 1/FixedDelta nor the target: a degraded preview keeps the
			// engine's small step and only ticks less often (0.5 Hz on a 0.03333 s
			// step), and a host that cannot keep up runs several times slower than
			// the rate the backend asked for -- an independently observed session
			// stepped 5.4 times a second while the backend wanted 20, and this chip
			// used to print the 20 next to a health chip reading "5.4 fps".
			// tick_hz is 0 on backends from before the measurement existed -- fall
			// back to the step then. A backend that does measure sends its target
			// until the first window closes, which is the 测量中 branch below.
			// Both branches below need these two: the simulated step (1/FixedDelta)
			// and the rate the backend is aiming at.
			const float StepHz = Session.FixedDelta > 0.f ? 1.f / Session.FixedDelta : 0.f;
			// The target, 0 when this backend does not report it (then the step is
			// the only rate it knows and there is nothing to compare against).
			const float TargetHz = Session.TargetTickHz > 0.f ? Session.TargetTickHz : 0.f;
			// The rate has not been measured yet: until the first window closes the
			// backend sends its *target* in tick_hz, and printing that as observed
			// made the chip state 20 Hz for a second and then silently revise itself
			// (see ETestPlatformTickRate). Say what is actually known instead.
			if (Session.TickRate == ETestPlatformTickRate::Measuring)
			{
				SyncText = TargetHz > 0.f
					? FString::Printf(TEXT("同步模式 · 测量中（目标 %s）"), *FormatHz(TargetHz))
					: TEXT("同步模式 · 测量中");
				SyncColor = Ui().Muted;
				SyncTip = (StepHz > 0.f && TargetHz > 0.f)
					? FString::Printf(
						TEXT("刚启动，实测频率还在统计（固定步长 %.4f s，目标 %s Hz）"),
						Session.FixedDelta, *FormatHz(TargetHz))
					: TEXT("刚启动，实测频率还在统计");
			}
			else
			{
				const float RateHz = Session.TickHz > 0.f ? Session.TickHz : StepHz;
				// "Noticeably different" means the difference is more than 5% (and never
				// less than 0.15 Hz, or a 0.5 Hz preview would flash two numbers over a
				// rounding wobble). Within that, one number is the honest, uncluttered
				// answer.
				const bool bTargetDiffers = TargetHz > 0.f
					&& !FMath::IsNearlyEqual(RateHz, TargetHz, FMath::Max(0.15f, TargetHz * 0.05f));
				const FString RateText = FormatHz(RateHz);
				SyncText = bTargetDiffers
					? FString::Printf(TEXT("同步模式 · %s Hz（目标 %s）"), *RateText, *FormatHz(TargetHz))
					: FString::Printf(TEXT("同步模式 · %s Hz"), *RateText);
				// A shortfall is the thing an operator must not miss, so the chip stops
				// looking neutral when the host cannot hold the pace it asked for.
				SyncColor = bTargetDiffers ? Ui().Warn : Ui().Muted;
				// The tooltip always carries all three numbers, whatever the label had
				// room for: step (simulated), measured (wall clock), target.
				if (Session.FixedDelta > 0.f && TargetHz > 0.f)
				{
					SyncTip = FString::Printf(
						TEXT("固定步长 %.4f s · 实测 %s Hz（目标 %s Hz，由后端报告）"),
						Session.FixedDelta, *RateText, *FormatHz(TargetHz));
				}
				else if (Session.FixedDelta > 0.f && !FMath::IsNearlyEqual(RateHz, StepHz, 0.05f))
				{
					SyncTip = FString::Printf(
						TEXT("固定步长 %.4f s · 实测 %s Hz（由后端报告）"),
						Session.FixedDelta, *RateText);
				}
				else if (Session.FixedDelta > 0.f)
				{
					SyncTip = FString::Printf(
						TEXT("固定步长 %.4f s（由后端报告）"), Session.FixedDelta);
				}
				else
				{
					SyncTip = FString::Printf(TEXT("实测 %s Hz（由后端报告）"), *RateText);
				}
			}
		}
		else if (Session.IsActive() && !Session.bSyncMode)
		{
			SyncText = TEXT("异步模式");
			SyncColor = Ui().Accent;
			SyncTip = TEXT("配置预览默认采用异步模式，UE 自由帧率渲染；开始运行后自动切入同步模式");
		}
		SyncChipText->SetText(FText::FromString(SyncText));
		SyncChipText->SetColorAndOpacity(FSlateColor(SyncColor));
		SyncChipText->SetToolTipText(FText::FromString(SyncTip));
	}
	// 运行设置 -> 时间步长 prints the same clock as the sync chip, so it is
	// refreshed from the same place: a value only as fresh as the last chrome
	// update is acceptable, a value fixed when the row was built is not.
	UpdateTimestepText();
	if (ServerChipText.IsValid())
	{
		// The address in this chip is CARLA's RPC endpoint, so it has to be the
		// endpoint the backend is really probing — GET /health reports it under
		// carla.host / carla.port (CARLA_HOST / CARLA_PORT in the backend). A
		// constant here prints a lie as soon as the backend is pointed elsewhere.
		// Until an answer carrying it has been parsed there is nothing honest to
		// print, so the address is a dash rather than an invented default.
		const FString Address = (Api.IsValid() && Api->HasCarlaEndpoint())
			? FString::Printf(TEXT("%s : %d"), *Api->CarlaHost(), Api->CarlaPort())
			: FString(TEXT("—"));
		// The state after the dot comes from the same probe (/health ->
		// carla.connected). "the backend answered" is not the same thing: the
		// backend serves the catalog with the simulator closed and still reports
		// connected=false.
		//
		// A failed probe is only evidence of "not connected" when CARLA had a
		// chance to answer. During a blocking load_world (30-90 s on the HD
		// maps) the probe's 1 s timeout always expires, so that window is its
		// own case: "could not tell" (未知), never 未连接. A probe that *succeeds*
		// during it is still displayed as 已连接 — that answer is positive
		// evidence, so there is no reason to hide it.
		const bool bBlocked = IsCarlaProbeBlocked();
		const bool bKnown = Api.IsValid() && Api->HasCarlaState();
		const bool bConnected = bKnown && Api->IsCarlaConnected();
		const FString State = bConnected
			? FString(TEXT("已连接"))
			: ((bKnown && !bBlocked) ? FString(TEXT("未连接")) : FString(TEXT("未知")));
		ServerChipText->SetText(FText::FromString(
			FString::Printf(TEXT("服务器 %s · %s"), *Address, *State)));
		// The dot reads the same State string, so it cannot drift from the text:
		// teal only when the probe says connected, grey (Ui().Muted) when it says
		// not connected, dimmer grey (Ui().Dim) while nothing can be decided.
		if (ServerDot.IsValid())
		{
			const FLinearColor DotColor = (State == TEXT("已连接")) ? Ui().Accent
				: ((State == TEXT("未连接")) ? Ui().Muted : Ui().Dim);
			ServerDot->SetBorderImage(&Brush(DotColor));
		}
	}
	if (HealthChipText.IsValid() && Api.IsValid())
	{
		// The chip answers one question per state, never a mixture: backend not
		// answering is not "tick 中断" (nothing is expected to tick), and a head
		// that is stalled right now is not "正常". The retained trace is the
		// third case: the stall is over, but the bar refuses to look clean.
		//
		// "Not answering" is folded together with the local port fact, not
		// deferred to the next /health round trip: a closed port cannot be
		// answered by anybody, so the last answer (which still says responding)
		// is already history. This is what makes a killed backend reach
		// 「后端已退出」 on the tick the 0.5 s probe sees the port gone, instead
		// of after the 5 s /health poll plus its timeout.
		const bool bAnswered = Api->HasBackendAnswer();
		const bool bUp = bAnswered && Api->IsBackendResponding()
			&& !Api->IsBackendPortClosed();
		FString Label;
		FLinearColor Color = Ui().Dim;
		FString Tip;
		const FString TickState = Api->HasTickState() ? Api->TickState() : TEXT("—");
		const FString Period = Api->HasExpectedTickPeriod()
			? FString::Printf(TEXT("%.0f ms"), Api->ExpectedTickPeriod() * 1000.0)
			: TEXT("—");
		const FString Threshold = Api->HasTickStallThreshold()
			? FString::Printf(TEXT("%.1f s"), Api->TickStallThreshold())
			: TEXT("—");
		if (!bAnswered)
		{
			Label = TEXT("健康 · 检测中");
			Color = Ui().Dim;
			Tip = TEXT("还没有收到后端 /health 的应答，tick 活性未知。");
		}
		else if (!bUp)
		{
			// A timeout is not an outage. The port is the fact that separates
			// them: something listening means the process is still there and only
			// its answer is late; nothing listening is the only case that
			// licenses 已退出. Each label is a different sentence, so the three
			// states never read the same at a glance (「后端未运行」 for a live,
			// slow backend was the review's blocking finding).
			if (IsBackendPortListening())
			{
				Label = TEXT("健康 · 后端在，未应答");
				Color = Ui().Warn;
				Tip = FString::Printf(
					TEXT("后端进程在（%s 仍在监听），但 /health 没有应答：这是请求超时，不是进程不在。等它恢复；一直这样就看后端是不是卡住或过载了。"),
					*FTestPlatformApi::RootUrl());
			}
			else if (Api->IsBackendPortClosed())
			{
				Label = TEXT("健康 · 后端已退出");
				Color = Ui().Warn;
				Tip = FString::Printf(
					TEXT("后端 /health 没有应答，且 %s 的端口已无监听：这是后端进程不在，不是 tick 中断。用工具条上的「启动后端」拉起它。"),
					*FTestPlatformApi::RootUrl());
			}
			else
			{
				// The port probe has not concluded yet (or has not run): claiming
				// either side would be a guess, and the old text guessed "not
				// running" from the timeout alone.
				Label = TEXT("健康 · 应答超时");
				Color = Ui().Warn;
				Tip = TEXT("后端 /health 没有应答；端口状态还没探到，所以既不能说进程不在，也不能说它在。");
			}
		}
		else if (Api->IsTickStalledNow())
		{
			const double Seconds = Api->HasSecondsSinceLastTick() ? Api->SecondsSinceLastTick() : 0.0;
			Label = FString::Printf(TEXT("健康 · tick 中断中 %.1f s"), Seconds);
			Color = Ui().Warn;
			Tip = FString::Printf(
				TEXT("后端 /health 报告 stalled：tick_state=%s，已 %.1f s 没有 tick，阈值 %s，预期周期 %s。\n%s"),
				*TickState, Seconds, *Threshold, *Period, *Api->TickStallReason());
		}
		else if (Api->HasTickInterruption())
		{
			// The trace the whole change exists for: the editor was frozen, the
			// panel could not paint, and after recovery it still says how long.
			const FDateTime At = Api->TickInterruptionAt();
			Label = FString::Printf(TEXT("健康 · tick 中断 %.1f s · %s"),
				Api->TickInterruptionSeconds(), *At.ToString(TEXT("%H:%M")));
			Color = Ui().Warn;
			// Clickability is advertised without widening the chip: the cursor
			// changes on hover and the tooltip says what a click does, first line.
			Tip = FString::Printf(
				TEXT("点击清除这条痕迹。\n上一次 tick 中断：%.1f s（%s 观察到，tick_state 现为 %s，阈值 %s）。\n这是事后痕迹，不会自己消失。\n最大 %.1f s（自上次清除）"),
				Api->TickInterruptionSeconds(), *At.ToString(TEXT("%Y-%m-%d %H:%M:%S")),
				*TickState, *Threshold, Api->MaxTickInterruptionSeconds());
		}
		else
		{
			Label = TEXT("健康 · 正常");
			Color = Ui().Accent;
			Tip = FString::Printf(
				TEXT("tick 正常：tick_state=%s，预期周期 %s，中断阈值 %s。\n（编辑器卡死期间这块面板自己也画不出来；恢复后会在这里留下「tick 中断 N s」的痕迹。）"),
				*TickState, *Period, *Threshold);
		}
		HealthChipText->SetText(FText::FromString(Label));
		HealthChipText->SetColorAndOpacity(FSlateColor(Color));
		if (HealthChipButton.IsValid())
		{
			HealthChipButton->SetToolTipText(FText::FromString(Tip));
			// The chip's width is tight, so the clickable state is shown by the
			// cursor rather than by extra text: hand only while there is a trace
			// a click would clear.
			HealthChipButton->SetCursor(Api->HasTickInterruption()
				? EMouseCursor::Hand
				: EMouseCursor::Default);
		}
	}
	if (MapChipText.IsValid())
	{
		MapChipText->SetText(FText::FromString(
			Config.MapId.IsEmpty() ? TEXT("未选地图") : Config.MapId));
	}
	if (WeatherChipText.IsValid())
	{
		const FWeatherInfo* Found = Api.IsValid()
			? Api->Weather().FindByPredicate(
				[this](const FWeatherInfo& Info) { return Info.Id == Config.WeatherId; })
			: nullptr;
		WeatherChipText->SetText(FText::FromString(IsCustomWeatherSelected()
			? CustomWeatherName()
			: (Found ? Found->Name : TEXT("天气"))));
	}
	if (CaptionText.IsValid())
	{
		const FMapInfo* Map = Api.IsValid() ? Api->FindMap(Config.MapId) : nullptr;
		CaptionText->SetText(FText::FromString(Map
			? FString::Printf(TEXT("%s · %d 条道路 · %d 路口 · road_id / lane_id / s"),
				*Map->Id, Map->Roads, Map->Junctions)
			: FString()));
	}
	if (PrimaryTopLabel.IsValid())
	{
		// Collapsed during a run (see MakeTopBar), so there is no run-time label to
		// keep in step: this button only ever starts one.
		PrimaryTopLabel->SetText(bBusy || bLoadingMap
			? LOCTEXT("Working", "处理中…")
			: LOCTEXT("Enter", "进入 CARLA 世界 →"));
	}
	if (PrimaryBottomLabel.IsValid())
	{
		// The whole bottom bar is collapsed during a run (BottomBarVisibility), so
		// this label only ever means "start a run" -- it cannot be the run-time
		// toggle, and pretending it could is what put a second 返回配置 on screen.
		PrimaryBottomLabel->SetText(bBusy || bLoadingMap
			? LOCTEXT("Working2", "加载地图中…")
			: LOCTEXT("Enter2", "进入 CARLA 世界 →"));
	}
	if (RunBarText.IsValid())
	{
		RunBarText->SetText(FText::FromString(RunStatusLine()));
		RunBarText->SetColorAndOpacity(FSlateColor(bStopping ? Ui().Warn : Ui().Text));
	}
	if (ReturnLabelText.IsValid())
	{
		ReturnLabelText->SetText(ReturnLabel());
	}
	if (StopLabelText.IsValid())
	{
		// 停止 -> 确认停止？ for StopConfirmSeconds; no modal dialog.
		// This is the only stop label in the panel (the bottom bar's copy is gone),
		// so the confirmation state cannot be shown in one place and not the other.
		StopLabelText->SetText(StopLabel());
	}
}

void STestPlatformUI::UpdateTimestepText()
{
	// The row may only print a clock the backend actually reported: an active
	// synchronous session with a positive fixed delta. Everything else — no
	// session, a preview still loading, or a simulator that dropped sync while
	// the run continues — prints 「—」 instead of the value the session was
	// configured with, because there is no fixed clock in those states.
	if (TimestepText.IsValid())
	{
		if (Session.IsActive() && Session.bSyncMode && Session.FixedDelta > 0.f)
		{
			const int32 Hz = FMath::Max(1, FMath::RoundToInt(1.f / Session.FixedDelta));
			TimestepText->SetText(FText::FromString(
				FString::Printf(TEXT("%.2f s · %d Hz"), Session.FixedDelta, Hz)));
		}
		else if (Session.IsActive() && !Session.bSyncMode)
		{
			TimestepText->SetText(FText::FromString(TEXT("异步（运行时 0.05 s）")));
		}
		else
		{
			TimestepText->SetText(FText::FromString(TEXT("—")));
		}
	}
}

FString STestPlatformUI::StateText(const FString& State) const
{
	if (State == TEXT("running")) return TEXT("运行中");
	if (State == TEXT("preview")) return TEXT("预览中");
	if (State == TEXT("preview_loading")) return TEXT("加载中");
	if (State == TEXT("stopping")) return TEXT("停止中");
	if (State == TEXT("stopped")) return TEXT("已停止");
	if (State == TEXT("error")) return TEXT("错误");
	if (State == TEXT("created")) return TEXT("待加载");
	return TEXT("未开始");
}

FLinearColor STestPlatformUI::StateColor() const
{
	if (Session.State == TEXT("running")) return Ui().Accent;
	if (Session.State == TEXT("error")) return Ui().Warn;
	return Ui().Muted;
}

void STestPlatformUI::RebuildAll()
{
	if (!Api.IsValid() || !Api->IsReady())
	{
		return;
	}
	if (Config.MapId.IsEmpty() && Api->Maps().Num() > 0)
	{
		// default scenario map: Town10 (HD) when the catalog has it
		const FString Preferred = TEXT("Town10HD");
		const bool bHasPreferred = Api->Maps().ContainsByPredicate(
			[&Preferred](const FMapInfo& Info) { return Info.Id == Preferred; });
		Config.MapId = bHasPreferred ? Preferred : Api->Maps()[0].Id;
	}
	if (Config.EgoBlueprint.IsEmpty() && Api->Vehicles().Num() > 0)
	{
		const FVehicleInfo* Tesla = Api->Vehicles().FindByPredicate(
			[](const FVehicleInfo& Info) { return Info.Id == TEXT("vehicle.tesla.model3"); });
		Config.EgoBlueprint = Tesla ? Tesla->Id : Api->Vehicles()[0].Id;
	}
	if (Config.WeatherId.IsEmpty() && Api->Weather().Num() > 0)
	{
		Config.WeatherId = Api->Weather()[0].Id;
	}
	if (Config.TrafficId.IsEmpty() && Api->Traffic().Num() > 0)
	{
		const FTrafficInfo* Light = Api->Traffic().FindByPredicate(
			[](const FTrafficInfo& Info) { return Info.Id == TEXT("light"); });
		Config.TrafficId = Light ? Light->Id : Api->Traffic()[0].Id;
	}
	if (Config.AlgoId.IsEmpty() && Api->Algorithms().Num() > 0)
	{
		Config.AlgoId = Api->Algorithms()[0].Id;
	}
	const TArray<FMapPreset>& Presets = Api->PresetsFor(Config.MapId);
	if (Presets.Num() > 0 && !Presets.ContainsByPredicate(
			[this](const FMapPreset& P) { return P.Id == Config.RoutePresetId; }))
	{
		Config.RoutePresetId = Presets[0].Id;
	}

	// -TestPlatformWeather= (automation): the state an unattended run cannot
	// click its way into. Consumed once.
	if (!StartupWeatherId.IsEmpty())
	{
		const FString Wanted = StartupWeatherId;
		StartupWeatherId.Reset();
		SelectWeather(Wanted);
	}

	RebuildMapRows();
	RebuildRouteChips();
	RebuildVehicles();
	RebuildWeather();
	RebuildAgent();
	RebuildRunSettings();
	RebuildSummary();
	// Initial default map preview (Town10HD) is driven by TickRefresh once
	// backend + catalog + CARLA RPC are all ready, so it never fires before
	// CARLA is connected and never gets skipped by a stale SessionId.
}

EActiveTimerReturnType STestPlatformUI::TickRefresh(double Time, float DeltaTime)
{
	if (!Api.IsValid())
	{
		return EActiveTimerReturnType::Continue;
	}
	const double Now = FPlatformTime::Seconds();
	// ---- backend liveness, from outside the panel ---------------------------
	// Is the backend still *there*? The /health answer takes up to 12 s to say
	// no (it waits for a connection that will never come), and it says nothing
	// at all while the game thread is blocked. The OS socket table answers on
	// the calling thread, immediately, with a different fact: nothing is bound
	// to the port, so nobody can answer. That is the fact the gate needs to
	// print 「后端进程已退出」 instead of 「等待后端应答」 for a minute.
	Api->RefreshBackendPortState();
	const bool bPortClosed = Api->IsBackendPortClosed();
	const bool bPortStateChanged = (bPortClosed != bLastBackendPortClosed);
	bLastBackendPortClosed = bPortClosed;
	if (bPortStateChanged)
	{
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend liveness: %s"),
			bPortClosed
				? *FString::Printf(
					TEXT("nothing is listening on %s any more -- the backend process is gone (%.1f s after panel construction)"),
					*FTestPlatformApi::RootUrl(), Now - ConstructedAt)
				: *FString::Printf(TEXT("something is listening on %s again"), *FTestPlatformApi::RootUrl()));
		GLog->Flush();
	}
	// ---- the freeze witness -------------------------------------------------
	// This timer is the only thing in the panel that runs on the game thread
	// often enough to notice that the game thread stopped running. A suspended
	// editor cannot paint, so live stall reporting from inside the panel is
	// impossible; what is possible -- and what the operator actually needs -- is
	// the trace after the fact. The gap is measured with the platform clock,
	// which keeps advancing while the process is suspended.
	//
	// A map load blocks this same thread by design (30-90 s on the HD maps), so
	// a gap that lies inside a load window is the load, not a stall; without
	// that distinction every entry into the world would leave a trace. There
	// are two windows, both time intervals: the one a panel click opens, and
	// the one the polled session declares (preview_loading). Everything else
	// >= 5 s is a real freeze -- with or without a session.
	{
		const double Gap = (LastTickRefreshAt > 0.0) ? (Now - LastTickRefreshAt) : 0.0;
		if (Gap >= TickInterruptionMinSeconds)
		{
			const double GapStart = Now - Gap;
			// The gap overlaps a window when the window had begun before now and
			// the gap began before the window ended (end == 0 means "still open").
			auto WindowCovers = [](double From, double To, double InGapStart, double InNow) -> bool
			{
				if (From <= 0.0 || InNow <= From)
				{
					return false;
				}
				const double End = (To > 0.0) ? To : InNow;
				return InGapStart < End;
			};
			const bool bPanelLoad = WindowCovers(LoadBlockFrom, LoadBlockTo, GapStart, Now);
			const bool bBackendLoad =
				WindowCovers(SessionLoadInFlightFrom, SessionLoadInFlightTo, GapStart, Now);
			FString Window;
			if (bPanelLoad && bBackendLoad)
			{
				Window = TEXT("panel and backend map-load windows");
			}
			else if (bPanelLoad)
			{
				Window = TEXT("a panel map-load window");
			}
			else if (bBackendLoad)
			{
				Window = TEXT("a backend map-load window");
			}
			if (!Window.IsEmpty())
			{
				UE_LOG(LogTestPlatformUI, Log,
					TEXT("tick liveness: %.1f s game-thread gap lies inside %s; not recorded"),
					Gap, *Window);
			}
			else
			{
				// The gap is real, but its cause is not decidable yet. A backend that
				// died blocks this same thread through CARLA's sync-cue grace (60 s),
				// and the last /health answer predates the freeze. Defer the verdict
				// to an answer produced *after* the gap: force the probe on this very
				// tick (LastHealthPollAt = 0 makes the poll below fire now).
				bPendingGap = true;
				PendingGapSeconds = (PendingGapSeconds > 0.0)
					? FMath::Max(PendingGapSeconds, Gap) : Gap;
				PendingGapEndedAt = Now;
				PendingGapAnswerSerial = Api->BackendAnswerSerial();
				PendingGapSessionId = GapSessionIdBaseline;
				PendingGapSettleUntil = Now + PendingGapSettleSeconds;
				const bool bSessionThen = Session.IsRunning() || bLastSessionWasRunning;
				PendingGapContext = FString::Printf(TEXT("state %s, %s"),
					Session.State.IsEmpty() ? TEXT("none") : *Session.State,
					bSessionThen ? TEXT("a session was running") : TEXT("no session was running"));
				LastHealthPollAt = 0.0;
				UE_LOG(LogTestPlatformUI, Log,
					TEXT("tick liveness: %.1f s game-thread gap ended (%s); asking the backend whether it was up across the gap before keeping a trace"),
					Gap, *PendingGapContext);
				GLog->Flush();
			}
		}
		LastTickRefreshAt = Now;
	}
	const bool bReady = Api->IsReady();
	const bool bReachable = IsBackendReachable();
	// The stop confirmation is a timed window, not a modal: it expires on its own
	// while the run bar stays usable.
	TickStopConfirm();
	// Rebuild when the catalog itself moved, not "once, the first time it was
	// ready": a /algorithms answer that declares new parameters (or a whole new
	// algorithm) has to re-render the panel without an editor restart, and that
	// is exactly what a revision bump means. It also covers the first load, since
	// the initial revision is 0 and the first answer makes it 1.
	if (bReady && Api->CatalogRevision() != LastCatalogRevision)
	{
		LastCatalogRevision = Api->CatalogRevision();
		RebuildAll();
	}
	// Startup default map reconciliation (Town10HD): wait until backend + catalog
	// + CARLA RPC are all ready, and reconcile against the actual UE world so a
	// stale backend session from a previous UE run never leaves UE stuck on the
	// empty entry map, and transient startup errors retry cleanly.
	if (bPreloadingMap && GetMapPreloadProgress)
	{
		const int32 Pct = FMath::Clamp(FMath::RoundToInt(GetMapPreloadProgress() * 100.f), 1, 99);
		const FString ProgressText = FString::Printf(
			TEXT("正在后台异步预加载 %s … %d%%（界面可正常操作）"), *PreloadingMapId, Pct);
		if (LoadingText.IsValid())
		{
			LoadingText->SetText(FText::FromString(ProgressText));
		}
		SetStatus(ProgressText);
	}
	// If the backend restarted and now reports state="none" while UE is already
	// on a town map in config mode, re-arm auto-attach so UE immediately creates
	// a lightweight preview session (get_world(), zero map reload) and restores
	// live 3D vehicle inspection & weather control automatically.
	if (bInitialMapLoaded && !bRunMode && bReachable && bReady && Api->IsCarlaConnected()
		&& Session.bValid && Session.State == TEXT("none")
		&& !bPreloadingMap && !bLoadingMap && !bBusy)
	{
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend restarted with state=none; re-arming automatic preview attach for %s"),
			*Config.MapId);
		bInitialMapLoaded = false;
		InitialAutoLoadAttempts = 0;
		LastInitialAutoLoadAt = 0.0;
	}
	if (!bInitialMapLoaded && !bRunMode && bReachable && bReady && !Config.MapId.IsEmpty())
	{
		const bool bStillOnEntry = !IsOnEntryMap || IsOnEntryMap();
		const bool bHasLivePreview = Session.bValid && Session.State == TEXT("preview");
		if (!bStillOnEntry && bHasLivePreview)
		{
			bInitialMapLoaded = true;
		}
		else
		{
			const bool bNeedPreview = bStillOnEntry
				|| !Session.bValid
				|| Session.State == TEXT("none")
				|| Session.State == TEXT("stopped")
				|| Session.State == TEXT("error");
			const bool bBackendLoading = Session.bValid && Session.State == TEXT("preview_loading");
			if (bNeedPreview && Api->IsCarlaConnected() && !bPreloadingMap && !bLoadingMap && !bBusy && !bBackendLoading
				&& InitialAutoLoadAttempts < MaxInitialAutoLoadAttempts
				&& (LastInitialAutoLoadAt <= 0.0
					|| (Now - LastInitialAutoLoadAt) >= InitialAutoLoadRetrySeconds))
			{
				++InitialAutoLoadAttempts;
				LastInitialAutoLoadAt = Now;
				UE_LOG(LogTestPlatformUI, Log,
					TEXT("initial map auto-load attempt %d/%d: loading %s (onEntry=%s, prevSession=%s, prevState=%s)"),
					InitialAutoLoadAttempts, MaxInitialAutoLoadAttempts,
					*Config.MapId,
					bStillOnEntry ? TEXT("true") : TEXT("false"),
					*SessionId, *Session.State);
				GLog->Flush();
				LoadSelectedMap([this](bool bOk)
				{
					if (bOk)
					{
						bInitialMapLoaded = true;
					}
				});
			}
		}
	}
	// The backend may come up after Construct: the module spawns it at ~10 s, or
	// the operator starts it with the button / by hand. Adopt it without a
	// click: retry the catalog while /health answers, never overlap attempts,
	// and stop for good once IsReady() is true (no reload on every tick).
	if (!bReady && bReachable && !Api->IsCatalogLoadInFlight() &&
		Now - LastCatalogAttemptAt >= 3.0)
	{
		LastCatalogAttemptAt = Now;
		Api->LoadCatalog();
	}
	if (!bLoggedBackendAnswer && bReachable)
	{
		bLoggedBackendAnswer = true;
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend health answered: reachable %.1f s after panel construction"),
			Now - ConstructedAt);
		GLog->Flush();
	}
	if (bReady && !bLastBackendReady)
	{
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend adopted: catalog ready with %d maps, %.1f s after panel construction"),
			Api->Maps().Num(), Now - ConstructedAt);
		GLog->Flush();
	}
	// ---- the backend gate ------------------------------------------------
	// The config page is the backend's catalog, so it must not be shown before
	// there is one: the gate owns the config area from the first frame and lifts
	// only on /health *plus* a loaded catalog. The decision itself lives in
	// TestPlatformBackendStartState.h (driven by
	// Tests/TestPlatform/BackendStartState.test.cpp); this block only turns the
	// answer into panel side effects.
	const bool bGateEligible = bUIVisible && !bRunMode;
	const bool bGateShouldBeUp = bGateEligible && !(bReachable && bReady);

	// A new episode: the clock starts now and nothing has been launched for it
	// yet. Both halves matter -- a deadline inherited from the previous episode
	// would go red before this one had a chance to run.
	if (bGateShouldBeUp && !bGateUp)
	{
		GateOpenedAt = Now;
		bGateLaunchIssued = false;
		bShowGateLog = false;
		// Backend dropped out: once it comes back up, allow automatic re-attach
		// of the preview session to the currently loaded UE map.
		bInitialMapLoaded = false;
		InitialAutoLoadAttempts = 0;
		LastInitialAutoLoadAt = 0.0;
		// If the backend dropped out while a map load was pending, clear the
		// stale load lock so once the backend comes back, auto-load can retry.
		if (bLoadingMap && !PendingLoadSessionId.IsEmpty())
		{
			UE_LOG(LogTestPlatformUI, Warning,
				TEXT("backend gate opened while waiting on pending load %s; clearing stale load lock"),
				*PendingLoadSessionId);
			CompletePendingLoad(FSessionStatus(), false, TEXT("后端断开，等待恢复后重试加载地图"));
		}
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend gate: opened %.1f s after panel construction (health=%s catalog=%s auto-start=%s); the config page stays hidden until both answer"),
			Now - ConstructedAt,
			bReachable ? TEXT("up") : TEXT("down"),
			bReady ? TEXT("loaded") : TEXT("empty"),
			BackendAutoStartEnabled() ? TEXT("on") : TEXT("off"));
		GLog->Flush();
	}
	const bool bWasGateUp = bGateUp;
	bGateUp = bGateShouldBeUp;

	// The gate starts the backend itself instead of waiting for the module's 10 s
	// poll: the page in front of the user says "starting", so it has to actually
	// be starting. Once per episode, and only after the first /health has come
	// back -- a backend that is merely slow to bind must be adopted, not
	// duplicated (the second instance could not bind the port anyway).
	// If the backend process exited while the gate is open (port closed), retry
	// launching periodically (every 3 s) so a 50 ms pwsh mutex-release window
	// right after a crash never leaves the gate wedged. TestPlatformModule's OS
	// mutex + 20 s cooldown still strictly prevent duplicate windows.
	static double LastClosedPortRetryAt = 0.0;
	if (bGateUp && !bReachable && bPortClosed && BackendAutoStartEnabled()
		&& (bPortStateChanged || (Now - LastClosedPortRetryAt) >= 3.0))
	{
		LastClosedPortRetryAt = Now;
		bGateLaunchIssued = false;
		bBackendStartPending = false;
	}

	if (bGateUp && !bReachable && !bGateLaunchIssued && !bBackendStartPending
		&& BackendAutoStartEnabled() && Api->HasBackendAnswer())
	{
		bGateLaunchIssued = true;
		RequestBackendStart();
	}

	TestPlatformBackendStart::FGateInput GateIn;
	GateIn.bInGate = bGateEligible;
	GateIn.bReachable = bReachable;
	GateIn.bReady = bReady;
	GateIn.bPending = bBackendStartPending;
	GateIn.bFailed = bGateFailed;
	GateIn.ElapsedSeconds = Now - GateOpenedAt;
	GateIn.TimeoutSeconds = BackendStartTimeoutSeconds;
	// Nothing listening on the port is the one thing the gate could not see
	// before: it printed 「等待后端应答」 for silence, and an outage read as a slow
	// start for the whole deadline. This does not shorten the deadline -- a
	// process that died can come back inside it -- it only lets the gate say
	// which of the two it is looking at.
	GateIn.bPortClosed = bPortClosed;
	const TestPlatformBackendStart::FGateTick Gate =
		TestPlatformBackendStart::Advance(GateIn);

	bBackendStartPending = Gate.bPending;
	bGateFailed = Gate.bFailed;
	bGateProcessGone = Gate.bProcessGone;
	GatePhase = Gate.Phase;

	if (Gate.bRaiseFailure)
	{
		// This is a snapshot of the verdict *now*, for 「上次：」 only. The red
		// gate keeps re-deriving its verdict from the live port state, so this
		// text must not be replayed (see GateVerdict).
		bBackendStartRefused = false;
		BackendStartError = GateVerdict().ToString();
		SetStatus(BackendStartError, true);
		UE_LOG(LogTestPlatformUI, Warning,
			TEXT("backend gate: %s after %.1f s (health=%s catalog=%s); staying red until /health answers *and* the catalog loads"),
			ANSI_TO_TCHAR(TestPlatformBackendStart::FailureName(Gate.Failure)),
			Now - GateOpenedAt,
			bReachable ? TEXT("up") : TEXT("down"),
			bReady ? TEXT("loaded") : TEXT("empty"));
		GLog->Flush();
	}
	// The failure is not final: /health is polled every 2 s regardless, so the
	// first usable answer lifts the gate -- no click, no restart. The stored
	// text survives (it is what 「上次：」 prints) because a backend that drops
	// later must not lose its first diagnosis.
	//
	// Both ways out land here: the normal one (the gate simply became useless)
	// and the late one (the red state was showing when the answer finally came).
	else if (Gate.bClearFailure || (!Gate.bGateVisible && bWasGateUp))
	{
		LastCatalogAttemptAt = 0.0; // adopt on the next tick
		SetStatus(Gate.bClearFailure
			? LOCTEXT("BackendUpLate", "后端已就绪，正在进入配置页…").ToString()
			: LOCTEXT("BackendUp", "后端已就绪").ToString());
		UE_LOG(LogTestPlatformUI, Log,
			TEXT("backend gate: released after %.1f s with %d maps%s; config page shown"),
			Now - GateOpenedAt, Api->Maps().Num(),
			Gate.bClearFailure ? TEXT(" (the red state had been showing)") : TEXT(""));
		GLog->Flush();
	}

	// a blocking LoadMap can outlive its request (engine-side freeze): never
	// leave the UI stuck in "loading" forever. Covers the deferred load too --
	// that is the state a click waiting on preview_loading is in. Deadline is
	// silence from the backend, not wall clock: a cold Town10HD load here runs
	// for minutes while the backend keeps saying preview_loading, and failing it
	// at 300 s would report a failure for a load that is still going.
	const double PendingDeadline = (PendingLoadSessionId.IsEmpty() ? 0.0 : LastPendingLoadContactAt);
	if ((bLoadingMap || !PendingLoadSessionId.IsEmpty())
		&& LoadStartedAt > 0.0 && Now - FMath::Max(LoadStartedAt, PendingDeadline) > 300.0)
	{
		const bool bHadPending = !PendingLoadSessionId.IsEmpty();
		if (bHadPending)
		{
			FSessionStatus TimeoutStatus;
			CompletePendingLoad(TimeoutStatus, false,
				TEXT("地图加载超过 300 秒没有完成（多发生在 Town10HD 这类高清图），请重试或换一张"));
		}
		bLoadingMap = false;
		bBusy = false;
		LoadStartedAt = 0.0;
		LoadBlockTo = FPlatformTime::Seconds();
		if (LoadingBox.IsValid())
		{
			LoadingBox->SetVisibility(EVisibility::Collapsed);
		}
		if (!bHadPending)
		{
			SetStatus(TEXT("地图加载超时（多发生在 Town10HD 这类高清图），请重试或换一张"), true);
		}
	}
	// CARLA's connection is live state, not a launch-time fact: /health
	// re-probes it (the backend caches the answer for 5 s), so keep polling
	// while the panel is up instead of freezing whatever was true at startup.
	// Not while a load is in flight though: the probe would only measure the
	// block (see UpdateChrome / SyncCarlaProbeWindow). Poll faster while the
	// backend is not ready yet: that is the adoption heartbeat.
	SyncCarlaProbeWindow();
	const double HealthInterval = (bReady && bReachable) ? 5.0 : 2.0;
	if (!IsCarlaProbeBlocked() && Now - LastHealthPollAt >= HealthInterval)
	{
		LastHealthPollAt = Now;
		Api->LoadHealth();
	}
	// ---- decide a pending freeze ------------------------------------------
	// The probe forced at gap end has had time to answer by now. One fresh
	// answer decides it: a reachable backend means the game thread stopped on
	// its own (a local freeze, keep the trace); an unreachable one means the
	// backend process was gone and the block was CARLA's sync-cue grace, not a
	// tick interruption. This runs *before* the repaint gate below, so the
	// decision reaches the chip on the same tick it is taken.
	if (bPendingGap)
	{
		const bool bFreshAnswer = Api->BackendAnswerSerial() > PendingGapAnswerSerial;
		const bool bNoAnswerTimeout = !bFreshAnswer
			&& (Now - PendingGapEndedAt) >= PendingGapAnswerTimeoutSeconds;
		// A map load started outside the panel (a script posting preview_map, the
		// shell's 进入 CARLA 世界 button) holds this very thread, so no poll can
		// observe `preview_loading` before the gap. What it leaves behind is a new
		// carla session, which is what tells a load apart from a freeze. Both
		// sources are read because either can lag: the polled session is not gated
		// by the load window, /health's tick block is gated but epoch-checked.
		// A freeze verdict also waits out a settle window -- the load's new session
		// id only arrives with the next session poll, seconds later, and deciding
		// on the first post-gap /health answer would call a load a freeze.
		const FString PolledSessionId = Session.Id;
		const FString TickSessionId =
			Api->HasCarlaTickSession() ? Api->CarlaTickSessionId() : FString();
		const bool bPolledSwap = !PendingGapSessionId.IsEmpty()
			&& !PolledSessionId.IsEmpty() && PolledSessionId != PendingGapSessionId;
		const bool bTickSwap = !PendingGapSessionId.IsEmpty()
			&& !TickSessionId.IsEmpty() && TickSessionId != PendingGapSessionId;
		const bool bSessionSwapped = bPolledSwap || bTickSwap;
		const FString NowSessionId = bPolledSwap ? PolledSessionId : TickSessionId;
		const bool bLoadStillDeclared = Api->HasCarlaTickSession()
			&& Api->CarlaTickSessionState() == TEXT("preview_loading");
		const bool bSettled = Now >= PendingGapSettleUntil;
		if (bSessionSwapped || bLoadStillDeclared)
		{
			UE_LOG(LogTestPlatformUI, Log,
				TEXT("tick liveness: %.1f s game-thread gap lies inside a backend map-load window (%s); not recorded"),
				PendingGapSeconds,
				bSessionSwapped
					? *FString::Printf(TEXT("carla session %s -> %s"),
						*PendingGapSessionId, *NowSessionId)
					: TEXT("carla session still preview_loading"));
			bPendingGap = false;
			PendingGapSeconds = 0.0;
			PendingGapSessionId.Reset();
			PendingGapContext.Reset();
			GLog->Flush();
		}
		// Nothing listening on the backend's port decides it on this tick, without
		// waiting for an answer that cannot come: a port nobody holds has no
		// process behind it, so the block was CARLA's sync-cue wait, not a local
		// freeze. This is the sentence the acceptance run needed 60.1 s to print
		// -- and it used to be printed only after the 20 s fallback, because the
		// probe waited on an answer instead of looking at the port.
		else if (bPortClosed)
		{
			UE_LOG(LogTestPlatformUI, Log,
				TEXT("tick liveness: %.1f s game-thread gap (%s) with nothing listening on %s; the backend process is gone -- this is a backend outage, not a tick interruption"),
				PendingGapSeconds, *PendingGapContext, *FTestPlatformApi::RootUrl());
			bPendingGap = false;
			PendingGapSeconds = 0.0;
			PendingGapSessionId.Reset();
			PendingGapContext.Reset();
			GLog->Flush();
		}
		// The backend's own answer decides a freeze, one answer after the gap:
		// a reachable backend means the game thread, not CARLA, was gone.
		else if ((bFreshAnswer && bSettled) || bNoAnswerTimeout)
		{
			const bool bBackendUp = IsBackendReachable();
			FString BackendEvidence;
			if (bFreshAnswer)
			{
				// A ConnectionError is still an answer: the request completed and
				// told us the backend is not there. Saying "answered right after the
				// gap" for an outage would misread the evidence in the log.
				BackendEvidence = bBackendUp
					? FString(TEXT("the backend answered right after the gap"))
					: FString(TEXT("the backend's next answer said it is not reachable"));
			}
			else
			{
				BackendEvidence = FString::Printf(
					TEXT("fallback: no fresh backend answer within %.0f s; the last answer said %s"),
					PendingGapAnswerTimeoutSeconds,
					bBackendUp ? TEXT("reachable") : TEXT("not reachable"));
			}
			if (bBackendUp)
			{
				Api->RecordTickInterruption(PendingGapSeconds);
				UE_LOG(LogTestPlatformUI, Warning,
					TEXT("tick liveness: game thread did not run for %.1f s (%s); %s, so this was a local freeze -- keeping a 'tick 中断' trace in the top bar"),
					PendingGapSeconds, *PendingGapContext, *BackendEvidence);
			}
			else
			{
				UE_LOG(LogTestPlatformUI, Log,
					TEXT("tick liveness: %.1f s game-thread gap was followed by a backend that does not answer (%s; %s); this is a backend outage, not a tick interruption"),
					PendingGapSeconds, *PendingGapContext, *BackendEvidence);
			}
			bPendingGap = false;
			PendingGapSeconds = 0.0;
			PendingGapSessionId.Reset();
			PendingGapContext.Reset();
			GLog->Flush();
		}
	}
	const bool bEndpointKnown = Api->HasCarlaEndpoint();
	const int32 Port = bEndpointKnown ? Api->CarlaPort() : 0;
	// The 时间步长 row is built from the polled session, and the session can
	// change its clock without moving any of the backend/CARLA flags above: a
	// new session with another fixed_delta, sync dropping mid-run, or the run
	// ending while the backend stays reachable. Those are inputs of the row, so
	// they are part of this gate — otherwise UpdateChrome would not run and the
	// row would keep printing the previous session's number until an unrelated
	// flag happened to flicker.
	const bool bSyncMode = Session.bSyncMode;
	const float FixedDelta = Session.FixedDelta;
	const bool bSessionActive = Session.IsActive();
	// Tick-liveness changes do not move any flag above: the retained trace is
	// recorded and cleared without touching the backend/CARLA state, and the
	// chip also has to go from 检测中 to 应答超时 / 已退出 / 在未应答 on the first
	// failed answer, and the port state itself can move while /health is silent
	// (bPortStateChanged above), so that fact is part of this gate too.
	const bool bAnswerKnown = Api->HasBackendAnswer();
	const bool bTickStalled = Api->IsTickStalledNow();
	const bool bHasTickTrace = Api->HasTickInterruption();
	const uint64 TraceRevision = Api->TickTraceRevision();
	const bool bTraceChanged = TraceRevision != LastTickTraceRevision;
	if (bTraceChanged)
	{
		LastTickTraceRevision = TraceRevision;
		if (bHasTickTrace)
		{
			UE_LOG(LogTestPlatformUI, Warning,
				TEXT("tick liveness: top bar now shows a retained interruption of %.1f s, observed %s"),
				Api->TickInterruptionSeconds(),
				*Api->TickInterruptionAt().ToString(TEXT("%Y-%m-%d %H:%M:%S")));
			GLog->Flush();
		}
		else
		{
			UE_LOG(LogTestPlatformUI, Log, TEXT("tick liveness: retained interruption cleared"));
			GLog->Flush();
		}
	}
	if (bReady != bLastBackendReady ||
		bReachable != bLastBackendReachable ||
		bPortStateChanged ||
		bAnswerKnown != bLastBackendAnswerKnown ||
		bTickStalled != bLastTickStalled ||
		bHasTickTrace != bLastHasTickTrace ||
		bTraceChanged ||
		Api->IsCarlaConnected() != bLastCarlaConnected ||
		Api->HasCarlaState() != bLastCarlaKnown ||
		bEndpointKnown != bLastCarlaEndpointKnown ||
		Port != LastCarlaPort ||
		bSyncMode != bLastSyncMode ||
		!FMath::IsNearlyEqual(FixedDelta, LastFixedDelta) ||
		bSessionActive != bLastSessionActive)
	{
		bLastBackendReady = bReady;
		bLastBackendReachable = bReachable;
		bLastBackendAnswerKnown = bAnswerKnown;
		bLastTickStalled = bTickStalled;
		bLastHasTickTrace = bHasTickTrace;
		bLastCarlaConnected = Api->IsCarlaConnected();
		bLastCarlaKnown = Api->HasCarlaState();
		bLastCarlaEndpointKnown = bEndpointKnown;
		LastCarlaPort = Port;
		bLastSyncMode = bSyncMode;
		LastFixedDelta = FixedDelta;
		bLastSessionActive = bSessionActive;
		UpdateChrome();
	}
	bLastSessionWasRunning = Session.IsRunning();
	// Baseline for the next gap's load test (see GapSessionIdBaseline). Only
	// advanced when no gap is awaiting a verdict: while one is pending, the
	// answer that resolves it is exactly the one that must not overwrite the
	// pre-gap session.
	if (!bPendingGap)
	{
		// Prefer the polled session (it is not gated by the load window, so it is
		// the source that survives a load) and fall back to /health's tick block.
		GapSessionIdBaseline = !Session.Id.IsEmpty()
			? Session.Id
			: (Api->HasCarlaTickSession() ? Api->CarlaTickSessionId() : FString());
	}
	return EActiveTimerReturnType::Continue;
}

// ---------------------------------------------------------------------- //
// A transparent area over the world: drag pans, wheel zooms, double click resets.
//
// It also measures itself. This widget *is* the free 3D area of the
// configuration screen: it is the middle column's FillHeight row, so the only
// opaque things above and below it inside that column are the route chips and
// the legend, and the columns either side are the map rail and the settings
// rail. Reporting its own screen rectangle is therefore the same measurement as
// "the part of the world the operator can see", and it needs no knowledge of the
// cards at all -- which is what keeps this out of the layout. The backend frames
// the overview camera in the rectangle it receives (POST /route/view_rect).
DECLARE_DELEGATE_TwoParams(FOnCatcherGeometryChanged,
	const FVector2D& /*AbsolutePosition*/, const FVector2D& /*LocalSize*/);

class SViewportCatcher : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SViewportCatcher) {}
		SLATE_EVENT(FPointerEventHandler, OnDrag)
		SLATE_EVENT(FPointerEventHandler, OnWheel)
		SLATE_EVENT(FPointerEventHandler, OnDoubleClick)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		DragHandler = InArgs._OnDrag;
		WheelHandler = InArgs._OnWheel;
		DoubleClickHandler = InArgs._OnDoubleClick;
		SetCursor(EMouseCursor::GrabHandClosed);
		SetToolTipText(FText::FromString(TEXT("左键拖动平移 · 滚轮缩放 · 双击复位")));
		ChildSlot[SNew(SBox)];
	}

	/** This widget's own on-screen rect, in slate units, after it moved. */
	void SetOnGeometryChanged(FOnCatcherGeometryChanged InHandler)
	{
		GeometryHandler = MoveTemp(InHandler);
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
		const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
	{
		// The measurement point. AllottedGeometry is this widget's own geometry in
		// absolute space, so GetAbsolutePosition() is where it sits on screen and
		// GetAbsoluteSize() is how big it is -- exactly the free 3D area, with no
		// card coordinates hard-coded anywhere.
		//
		// *Absolute*Size, not GetLocalSize(): the position above is in absolute
		// units (which include the Slate render scale) while the local size is
		// unscaled, so mixing them made the reported width 1351 when the widget
		// really covers 1275 absolute units -- a rect that ran 77 px under the
		// right-hand settings column. Measured here rather than in Tick because
		// that is where a valid geometry exists: a tick can run before the first
		// layout pass, and GetCachedGeometry() returns identity until then.
		const FVector2D Position = FVector2D(AllottedGeometry.GetAbsolutePosition());
		const FVector2D Size = FVector2D(AllottedGeometry.GetAbsoluteSize());
		const bool bMoved = !bHasGeometry
			|| !Position.Equals(LastPosition, 0.5f)
			|| !Size.Equals(LastSize, 0.5f);
		if (bMoved)
		{
			bHasGeometry = true;
			LastPosition = Position;
			LastSize = Size;
		}
		const int32 Result = SCompoundWidget::OnPaint(Args, AllottedGeometry, MyCullingRect,
			OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);
		// After the base paint, so the handler sees the geometry of the frame it is
		// reporting and cannot affect this paint.
		if (bMoved && GeometryHandler.IsBound())
		{
			GeometryHandler.Execute(LastPosition, LastSize);
		}
		return Result;
	}

	virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (Event.GetEffectingButton() == EKeys::LeftMouseButton)
		{
			bDragging = true;
			return FReply::Handled().CaptureMouse(SharedThis(this));
		}
		return FReply::Unhandled();
	}

	virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (bDragging && DragHandler.IsBound())
		{
			return DragHandler.Execute(Geometry, Event);
		}
		return FReply::Unhandled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (Event.GetEffectingButton() == EKeys::LeftMouseButton && bDragging)
		{
			bDragging = false;
			return FReply::Handled().ReleaseMouseCapture();
		}
		return FReply::Unhandled();
	}

	virtual FReply OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (WheelHandler.IsBound())
		{
			return WheelHandler.Execute(Geometry, Event);
		}
		return FReply::Unhandled();
	}

	virtual FReply OnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (DoubleClickHandler.IsBound())
		{
			return DoubleClickHandler.Execute(Geometry, Event);
		}
		return FReply::Unhandled();
	}

private:
	FPointerEventHandler DragHandler;
	FPointerEventHandler WheelHandler;
	FPointerEventHandler DoubleClickHandler;
	FOnCatcherGeometryChanged GeometryHandler;
	bool bDragging = false;
	mutable bool bHasGeometry = false;
	mutable FVector2D LastPosition = FVector2D::ZeroVector;
	mutable FVector2D LastSize = FVector2D::ZeroVector;
};

TSharedRef<SWidget> STestPlatformUI::MakeViewportCatcher()
{
	TSharedRef<SViewportCatcher> Catcher = SNew(SViewportCatcher)
		.OnDrag(FPointerEventHandler::CreateLambda(
			[this](const FGeometry&, const FPointerEvent& Event) -> FReply
			{
				if (OnPan)
				{
					OnPan(Event.GetCursorDelta());
				}
				return FReply::Handled();
			}))
		.OnWheel(FPointerEventHandler::CreateLambda(
			[this](const FGeometry&, const FPointerEvent& Event) -> FReply
			{
				if (OnZoom)
				{
					OnZoom(Event.GetWheelDelta());
				}
				return FReply::Handled();
			}))
		.OnDoubleClick(FPointerEventHandler::CreateLambda(
			[this](const FGeometry&, const FPointerEvent&) -> FReply
			{
				if (OnResetView)
				{
					OnResetView();
				}
				return FReply::Handled();
			}));
	Catcher->SetOnGeometryChanged(FOnCatcherGeometryChanged::CreateLambda(
		[this](const FVector2D& Position, const FVector2D& Size)
		{
			OnCatcherGeometry(Position, Size);
		}));
	return Catcher;
}

// ---------------------------------------------------------------------- //
// measuring the free 3D area
// ---------------------------------------------------------------------- //
void STestPlatformUI::OnCatcherGeometry(const FVector2D& AbsolutePosition,
	const FVector2D& LocalSize)
{
	// The catcher reports absolute slate units. Turn that into the normalized rect
	// the backend frames the overview in -- but only while the config layout is
	// actually the thing on screen: during a run the catcher is collapsed, its
	// geometry is stale, and the world owns the whole screen (ReportFullViewRect
	// covers that case).
	if (!IsConfigLayoutShown())
	{
		return;
	}
	FVector2D ViewportSize = FVector2D::ZeroVector;
	if (!GetViewportSize(ViewportSize) || ViewportSize.X <= 0.0 || ViewportSize.Y <= 0.0)
	{
		return;
	}
	// Two spaces, two denominators, on purpose:
	//   * the *ratio* is measured in the catcher's own space (absolute slate
	//     units against the panel's absolute size), so the rect is the fraction
	//     of the screen the free strip really occupies;
	//   * the viewport sent alongside is in real pixels, because the backend's
	//     fit is a pixel computation (focal = width / 2) and must not be told a
	//     Slate number instead.
	const FVector2D CatcherSpace = GetCatcherSpaceSize();
	if (CatcherSpace.X <= 0.0 || CatcherSpace.Y <= 0.0)
	{
		return;
	}
	UE_LOG(LogTestPlatformUI, Log,
		TEXT("view rect: catcher pos (%.1f,%.1f) size (%.1f,%.1f) | panel space (%.1f,%.1f) | pixels (%.1f,%.1f)"),
		AbsolutePosition.X, AbsolutePosition.Y, LocalSize.X, LocalSize.Y,
		CatcherSpace.X, CatcherSpace.Y, ViewportSize.X, ViewportSize.Y);
	const FVector4 Rect(
		FMath::Clamp(AbsolutePosition.X / CatcherSpace.X, 0.f, 1.f),
		FMath::Clamp(AbsolutePosition.Y / CatcherSpace.Y, 0.f, 1.f),
		FMath::Clamp(LocalSize.X / CatcherSpace.X, 0.f, 1.f),
		FMath::Clamp(LocalSize.Y / CatcherSpace.Y, 0.f, 1.f));
	// Remembered so leaving a run can restore this rect without waiting for a
	// measurement that will never come (the catcher comes back at its old size,
	// so "geometry changed" is false and nothing would be reported).
	if (Rect.Z > 0.f && Rect.W > 0.f)
	{
		CachedCatcherRect = Rect;
		CachedCatcherViewport = ViewportSize;
		bHasCatcherRect = true;
	}
	PublishViewRect(Rect, ViewportSize);
}

void STestPlatformUI::ReportFullViewRect()
{
	FVector2D ViewportSize = FVector2D::ZeroVector;
	if (!GetViewportSize(ViewportSize) || ViewportSize.X <= 0.0 || ViewportSize.Y <= 0.0)
	{
		return;
	}
	// The panel is collapsed: nothing covers the world, so the free area is the
	// whole screen. Reporting it (instead of clearing the rect) is deliberate --
	// "cleared" is the backend's fallback to the whole-map pose, which is a much
	// wider view than a running session wants when it snaps back.
	PublishViewRect(FVector4(0.f, 0.f, 1.f, 1.f), ViewportSize);
}

void STestPlatformUI::PublishViewRect(const FVector4& Rect, const FVector2D& ViewportSize)
{
	// Only on a real change: the catcher re-measures whenever a chip label
	// changes width, and posting on every one of those would be a request per
	// frame for a sub-pixel difference.
	const bool bChanged =
		!bViewRectReported
		|| FMath::Abs(Rect.X - LastViewRect.X) > ViewRectEpsilon
		|| FMath::Abs(Rect.Y - LastViewRect.Y) > ViewRectEpsilon
		|| FMath::Abs(Rect.Z - LastViewRect.Z) > ViewRectEpsilon
		|| FMath::Abs(Rect.W - LastViewRect.W) > ViewRectEpsilon
		|| !ViewportSize.Equals(LastViewRectViewport, 0.5f);
	if (!bChanged)
	{
		return;
	}
	// A rect with no area would ask the backend to fit the route into nothing.
	if (Rect.Z <= KINDA_SMALL_NUMBER || Rect.W <= KINDA_SMALL_NUMBER)
	{
		return;
	}
	bViewRectReported = true;
	LastViewRect = Rect;
	LastViewRectViewport = ViewportSize;
	UE_LOG(LogTestPlatformUI, Log,
		TEXT("view rect publish: (%.4f,%.4f,%.4f,%.4f) viewport (%.0f,%.0f) run=%d cached=%d"),
		Rect.X, Rect.Y, Rect.Z, Rect.W, ViewportSize.X, ViewportSize.Y,
		bRunMode ? 1 : 0, bHasCatcherRect ? 1 : 0);
	if (OnViewRectChanged)
	{
		OnViewRectChanged(Rect, ViewportSize);
	}
}

bool STestPlatformUI::GetViewportSize(FVector2D& OutSize) const
{
	// The *real* pixel size of the rendered frame, which is what the backend's
	// projection needs: it computes a focal length in pixels (viewport width / 2)
	// and converts a route extent in metres into pixels with it.
	//
	// Deliberately NOT the panel's Slate local size. The two are not the same
	// number -- this panel measures 2035x1080 slate units in a 1920x1019 pixel
	// window at the project's screen percentage, because Slate applies its own
	// scale -- and using the slate number made the backend frame the route for a
	// focal length 6 % too long. The normalized rect is unaffected (it is a ratio
	// of two lengths in the same space); only this denominator is in pixels.
	if (GEngine != nullptr && GEngine->GameViewport != nullptr &&
		GEngine->GameViewport->Viewport != nullptr)
	{
		const FIntPoint Size = GEngine->GameViewport->Viewport->GetSizeXY();
		if (Size.X > 0 && Size.Y > 0)
		{
			OutSize = FVector2D(Size.X, Size.Y);
			return true;
		}
	}
	if (const FGeometry* Geometry = GetCachedGeometry_Maybe())
	{
		const FVector2D LocalSize = FVector2D(Geometry->GetLocalSize());
		if (LocalSize.X > 0.0 && LocalSize.Y > 0.0)
		{
			OutSize = LocalSize;
			return true;
		}
	}
	return false;
}

FVector2D STestPlatformUI::GetCatcherSpaceSize() const
{
	// The space the catcher's absolute coordinates live in -- the panel's own
	// absolute size. The normalized rect must divide two lengths from *this*
	// space; mixing it with the pixel size above would be a scale error in the
	// ratio as well.
	if (const FGeometry* Geometry = GetCachedGeometry_Maybe())
	{
		const FVector2D AbsoluteSize = FVector2D(Geometry->GetAbsoluteSize());
		if (AbsoluteSize.X > 0.0 && AbsoluteSize.Y > 0.0)
		{
			return AbsoluteSize;
		}
	}
	return FVector2D::ZeroVector;
}

const FGeometry* STestPlatformUI::GetCachedGeometry_Maybe() const
{
	// GetCachedGeometry() is only meaningful after a layout pass, and it is a
	// protected member of SWidget; the panel asks from a paint callback it
	// scheduled itself, so the cached geometry is valid by then. Guarded so a
	// first-frame call (identity geometry, zero size) falls through to the
	// engine viewport instead of normalizing by zero.
	return &GetCachedGeometry();
}

// ---------------------------------------------------------------------- //
// thumbnails
// ---------------------------------------------------------------------- //
const FSlateBrush* STestPlatformUI::Thumb(const FString& Url, const FVector2D& DrawSize)
{
	const FString Key = FString::Printf(TEXT("%s|%.0fx%.0f"), *Url, DrawSize.X, DrawSize.Y);
	if (TSharedPtr<FSlateBrush>* Found = ThumbCache.Find(Key))
	{
		return Found->Get();
	}
	FetchThumb(Key, DrawSize);
	return nullptr;
}

void STestPlatformUI::FetchThumb(const FString& Key, const FVector2D& DrawSize)
{
	if (ThumbPending.Contains(Key) || !Api.IsValid())
	{
		return;
	}
	ThumbPending.Add(Key);
	// Key is "<url>|<w>x<h>": the browser needs the url only
	FString Url = Key;
	FString SizePart;
	Url.Split(TEXT("|"), &Url, &SizePart);
	Api->FetchBytes(Url, [WeakThis = TWeakPtr<STestPlatformUI>(SharedThis(this)), Key, DrawSize](
		bool bOk, const TArray<uint8>& Bytes)
	{
		TSharedPtr<STestPlatformUI> This = WeakThis.Pin();
		if (!This.IsValid())
		{
			return;
		}
		This->ThumbPending.Remove(Key);
		if (!bOk || Bytes.Num() == 0)
		{
			return;
		}
		UTexture2D* Texture = FImageUtils::ImportBufferAsTexture2D(Bytes);
		if (Texture == nullptr)
		{
			return;
		}
		Texture->SRGB = true;
		Texture->UpdateResource();
		This->ThumbTextures.Emplace(Texture); // keep it alive: the brush holds it raw
		TSharedPtr<FSlateBrush> ImageBrush = MakeShared<FSlateImageBrush>(Texture, DrawSize);
		This->ThumbCache.Add(Key, ImageBrush);
		This->RebuildMapRows();
		This->RebuildVehicles();
	});
}

#undef LOCTEXT_NAMESPACE
























