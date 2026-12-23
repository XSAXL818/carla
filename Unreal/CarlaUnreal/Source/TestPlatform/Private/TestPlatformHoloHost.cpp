#include "TestPlatformHoloHost.h"
#include "SEvaluationReportView.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/PlatformProcess.h"
#include "Kismet/KismetSystemLibrary.h"
#include "UnrealEngine.h"
#include "Widgets/SWindow.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Brushes/SlateNoResource.h"
#include "InputCoreTypes.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Rendering/DrawElementTypes.h"
#include "Rendering/DrawElements.h"
#include "Rendering/RenderingCommon.h"
#include "Rendering/SlateLayoutTransform.h"
#include "Rendering/SlateRenderer.h"
#include "STestPlatformUI.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateTypes.h"
#include "TestPlatformApi.h"
#include "TestPlatformHoloGeometry.h"
#include "TestPlatformLog.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBackgroundBlur.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCanvas.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

DEFINE_LOG_CATEGORY_STATIC(LogTestPlatformHolo, Log, All);

// ---------------------------------------------------------------------- //
// geometry
//
// Every rectangle below was read off the generator that baked the artwork
// (Saved/holo/gen_textures.py) and its layout.json, which records the exact
// width each pill was measured at. They are design-space pixels in a
// 1920x1080 frame; the shell scales that frame to the viewport, so a hotspot
// can never drift from the picture it sits on.
// ---------------------------------------------------------------------- //

namespace
{
	/** How often the headless panel's own refresh runs (its active timer was 0.25 s). */
	constexpr double PanelRefreshSeconds = 0.25;

	/** Project-exclusive composite font roles (see TYPOGRAPHY_SPEC.md). */
	enum class EHoloFontRole : uint8
	{
		Display,
		Sans,
		Mono,
	};

	/** Builds a Slate font backed by /Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHolo*,
	 *  with optional metallic UI FontMaterial and graceful fallback to engine defaults. */
	FSlateFontInfo MakeHoloFont(EHoloFontRole Role, FName Typeface, float SizePt, bool bMetallic = false)
	{
		static TWeakObjectPtr<UFont> CachedDisplay;
		static TWeakObjectPtr<UFont> CachedSans;
		static TWeakObjectPtr<UFont> CachedMono;
		static TWeakObjectPtr<UMaterialInterface> CachedMetallicMat;

		auto LoadFont = [](TWeakObjectPtr<UFont>& Cache, const TCHAR* Path) -> UFont*
		{
			if (!Cache.IsValid())
			{
				Cache = LoadObject<UFont>(nullptr, Path);
			}
			return Cache.Get();
		};

		UFont* FontObj = nullptr;
		FName FallbackStyle = Typeface;
		switch (Role)
		{
		case EHoloFontRole::Display:
			FontObj = LoadFont(CachedDisplay, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloDisplay.UF_CarlaHoloDisplay"));
			break;
		case EHoloFontRole::Mono:
			FontObj = LoadFont(CachedMono, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloMono.UF_CarlaHoloMono"));
			FallbackStyle = FName("Mono");
			break;
		case EHoloFontRole::Sans:
		default:
			FontObj = LoadFont(CachedSans, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloSans.UF_CarlaHoloSans"));
			break;
		}

		FSlateFontInfo Info = FontObj
			? FSlateFontInfo(FontObj, FMath::RoundToInt(SizePt), Typeface)
			: FCoreStyle::GetDefaultFontStyle(FallbackStyle, SizePt);
		Info.Size = SizePt;

		if (bMetallic)
		{
			if (!CachedMetallicMat.IsValid())
			{
				CachedMetallicMat = LoadObject<UMaterialInterface>(
					nullptr, TEXT("/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontMetallic.M_HoloFontMetallic"));
			}
			if (CachedMetallicMat.IsValid())
			{
				Info.FontMaterial = CachedMetallicMat.Get();
			}
		}
		return Info;
	}

	/** A rectangle in design space. The struct and every value live in the
	 *  generated header, so a hotspot can never drift from the baked artwork. */
	using HoloGeo::FHoloRect;

	/** The eight custom-weather sliders, in the order the artwork draws them. */
	const TCHAR* const WeatherSliderKeys[8] = {
		TEXT("sun_azimuth_angle"), TEXT("wetness"), TEXT("cloudiness"), TEXT("fog_density"),
		TEXT("precipitation"), TEXT("wind_intensity"), TEXT("precipitation_deposits"), TEXT("dust_storm") };

	/** Values of the built-in CARLA weather presets, mirrored so selecting a
	 *  preset can refresh the eight sliders below the dropdown without a
	 *  round trip. Numbers match carla.WeatherParameters.<Preset>; the
	 *  sun_azimuth_angle sentinel (-1) is shown as 0° so the weather ball sits
	 *  at zenith instead of reading "-1°". */
	struct FWeatherPresetDisplay
	{
		const TCHAR* Id;
		float SunAzimuth;
		float SunAltitude;
		float Cloudiness;
		float Precipitation;
		float Deposits;
		float Wetness;
		float Fog;
		float Wind;
		float Dust;
	};
	const FWeatherPresetDisplay WeatherPresetDisplayValues[] = {
		{ TEXT("ClearNoon"),     0.f,  45.f,   5.f,   0.f,  0.f,  0.f,  2.f,  10.f, 0.f },
		{ TEXT("CloudyNoon"),    0.f,  45.f,  60.f,   0.f,  0.f,  0.f,  3.f,  10.f, 0.f },
		{ TEXT("WetNoon"),       0.f,  45.f,   5.f,   0.f, 50.f,  0.f,  3.f,  10.f, 0.f },
		{ TEXT("HardRainNoon"),  0.f,  45.f, 100.f, 100.f, 90.f,  0.f,  7.f, 100.f, 0.f },
		{ TEXT("ClearSunset"),   0.f,  15.f,   5.f,   0.f,  0.f,  0.f,  2.f,  10.f, 0.f },
		{ TEXT("MidRainyNight"), 0.f, -90.f,  80.f,  60.f, 60.f, 80.f, 60.f,  60.f, 0.f },
	};
	const FWeatherPresetDisplay* FindWeatherPresetDisplay(const FString& WeatherId)
	{
		for (const FWeatherPresetDisplay& Entry : WeatherPresetDisplayValues)
		{
			if (WeatherId == Entry.Id)
			{
				return &Entry;
			}
		}
		return nullptr;
	}
	bool FindWeatherPresetParamValue(const FWeatherPresetDisplay& Preset, const FString& Key, float& OutValue)
	{
		if (Key == TEXT("sun_azimuth_angle")) { OutValue = Preset.SunAzimuth; return true; }
		if (Key == TEXT("sun_altitude_angle")) { OutValue = Preset.SunAltitude; return true; }
		if (Key == TEXT("cloudiness")) { OutValue = Preset.Cloudiness; return true; }
		if (Key == TEXT("precipitation")) { OutValue = Preset.Precipitation; return true; }
		if (Key == TEXT("precipitation_deposits")) { OutValue = Preset.Deposits; return true; }
		if (Key == TEXT("wetness")) { OutValue = Preset.Wetness; return true; }
		if (Key == TEXT("fog_density")) { OutValue = Preset.Fog; return true; }
		if (Key == TEXT("wind_intensity")) { OutValue = Preset.Wind; return true; }
		if (Key == TEXT("dust_storm")) { OutValue = Preset.Dust; return true; }
		return false;
	}

	/** The three header tabs. The first one is the page that exists; the two
	 *  others are reserved and answer with a note when they are clicked. */
	const TCHAR* const TabNames[3] = { TEXT("场景配置"), TEXT("场景库"), TEXT("AI创建") };

	/** The frames of one vehicle's turntable sheet. */
	constexpr int32 VehicleFrameCount = 48;

	/** How fast the turntable turns while the pointer rests on a slot. */
	constexpr float VehicleFramesPerSecond = 24.f;

	/** The aspect of one frame of a turntable sheet (170x102), as the
	 *  renderer produced it. It is only a fallback: once the texture is
	 *  built, its real size is measured. */
	constexpr float VehicleFrameAspect = 170.f / 102.f;

	/** Resting frame index for each bay so every car faces radially outward
	 *  along its sector center on the 45°-pitched 16-sector circular ring
	 *  (at 7.5 deg/frame: -46.3, -34.8, -21.8, -7.4, +7.4, +21.8, +34.8, +46.3 deg). */
	constexpr int32 VehicleBaseFrames[8] = { 42, 43, 45, 47, 1, 3, 5, 6 };

	/** The eighteen turntable sheets, one per catalog vehicle. */
	const TCHAR* const VehicleTexIds[18] = {
		TEXT("T_Veh_tesla_model3"), TEXT("T_Veh_lincoln_mkz"), TEXT("T_Veh_audi_tt"),
		TEXT("T_Veh_mercedes_ccc"), TEXT("T_Veh_nissan_patrol"), TEXT("T_Veh_dodge_charger"),
		TEXT("T_Veh_mini_cooper"), TEXT("T_Veh_kia_niro"), TEXT("T_Veh_fuso_mitsubishi"),
		TEXT("T_Veh_taxi_ford"), TEXT("T_Veh_ford_mustang"), TEXT("T_Veh_chevrolet_impala"),
		TEXT("T_Veh_ford_crown"), TEXT("T_Veh_mercedes_sprinter"), TEXT("T_Veh_ford_ambulance"),
		TEXT("T_Veh_dodgecop_charger"), TEXT("T_Veh_carlacola"), TEXT("T_Veh_firetruck") };

	/** The five weather chips; the fifth is the synthetic custom preset. */
	const TCHAR* const WeatherPresetIds[4] = {
		TEXT("ClearNoon"), TEXT("CloudyNoon"), TEXT("HardRainNoon"), TEXT("ClearSunset") };

	/** The eight pedestal slots, in the order the artwork draws them. */
	const TCHAR* const VehicleIds[8] = {
		TEXT("vehicle.tesla.model3"), TEXT("vehicle.lincoln.mkz"), TEXT("vehicle.ue4.audi.tt"),
		TEXT("vehicle.ue4.mercedes.ccc"), TEXT("vehicle.nissan.patrol"), TEXT("vehicle.dodge.charger"),
		TEXT("vehicle.mini.cooper"), TEXT("vehicle.kia.niro") };

	const TCHAR* const VehicleDisplayNames[8] = {
		TEXT("Tesla Model 3"), TEXT("Lincoln MKZ"), TEXT("Audi TT"),
		TEXT("Mercedes Coupé"), TEXT("Nissan Patrol"), TEXT("Dodge Charger"),
		TEXT("MINI Cooper"), TEXT("Kia Niro") };

	/** The four background-traffic segments. */
	const TCHAR* const TrafficIds[4] = { TEXT("none"), TEXT("light"), TEXT("standard"), TEXT("dense") };

	/** The two algorithm rows the artwork shows. */
	const TCHAR* const AlgorithmIds[2] = { TEXT("carla.behavior"), TEXT("carla.basic") };

	/**
	 * The two route renderers the cockpit offers, in cycle order: the racing
	 * line (the T-008 material ribbon) and the debug lines. The backend's third
	 * one -- the panel's own geometric band -- is not on offer here; see
	 * FTestPlatformHoloHost::Tick, which keeps the state inside these two.
	 */
	const TCHAR* const RendererIds[2] = { TEXT("racing"), TEXT("debug") };

	/** Racing-line widths the width chip cycles through (metres). */
	constexpr float RacingWidthSteps[] = { 2.f, 2.5f, 3.f, 3.5f, 4.f, 5.f, 6.f };

	/** A tick rate as few glyphs as possible: 20.0 -> "20", 5.327 -> "5.3".
	 *  The header line has room for one or two numbers, not three. */
	FString FormatHz(float Hz)
	{
		const float Rounded = FMath::RoundToFloat(Hz);
		return FMath::IsNearlyEqual(Hz, Rounded, 0.05f)
			? FString::Printf(TEXT("%d"), FMath::RoundToInt(Rounded))
			: FString::Printf(TEXT("%.1f"), Hz);
	}

	/** Text-block indices, i.e. the position of each string in layout.json. */
	namespace Text
	{
		constexpr int32 ServerLine = 5;      // the header's SERVER line
		constexpr int32 MapActiveBadge = 14; // the ACTIVE badge, moved onto the selected card
		constexpr int32 RouteChip0 = 31;     // 31..34
		constexpr int32 RouteHint = 35;
		constexpr int32 RacingWidth = 36;
		constexpr int32 Renderer = 37;
		constexpr int32 WidthWorld = 38;
		constexpr int32 WidthLane = 39;
		constexpr int32 VehicleName0 = 48;   // 48, 50, ... 62
		constexpr int32 WeatherPreset0 = 68; // 68..72
		constexpr int32 WeatherValue0 = 74;  // 74, 76, ... 88
		constexpr int32 AlgoBehavior = 92;
		constexpr int32 AlgoActive = 93;
		constexpr int32 AlgoBasic = 94;
		constexpr int32 BehaviorSeg0 = 97;   // 97..99
		constexpr int32 TargetSpeed = 101;
		constexpr int32 Sampling = 103;
		constexpr int32 Timestep = 112;
		constexpr int32 TrafficSeg0 = 114;   // 114..117
		constexpr int32 SummaryMap = 130;
		constexpr int32 SummaryEgo = 132;
		constexpr int32 SummaryRoute = 134;
		constexpr int32 SummaryWeather = 136;
		constexpr int32 SummaryAlgo = 138;
		// The three header tabs. They take over the three blocks the
		// cleared wordmark left behind (T000..T002): the registrations
		// stay, so the index contract is neither broken nor stretched.
		constexpr int32 Tab0 = 0;        // 0..2
		constexpr int32 HeaderReload = 7;
		constexpr int32 HeaderEnterWorld = 8;
	}

	/** The groups of runtime-drawn selection frames. At most one frame of a
	 *  group is visible at a time, so a group is exclusive by construction --
	 *  whatever the artwork baked into it. */
	namespace SelGroup
	{
		enum Type
		{
			RouteChip = 0,
			Renderer = 1,
			WeatherPreset = 2,
			Tab = 3,
			AlgoRow = 4,
			BehaviorSeg = 5,
			TrafficSeg = 6,
			Count = 7
		};
	}

	/** The six map cards, in the order the artwork draws them. */
	const TCHAR* const MapCardIds[6] = {
		TEXT("Town10HD"), TEXT("Town01"), TEXT("Town02"), TEXT("Town04"), TEXT("Town06"), TEXT("Town07") };
	const TCHAR* const MapCardDesc[6] = {
		TEXT("城市环线 · 高密街区"),
		TEXT("经典小镇 · 双向单道"),
		TEXT("住宅街区 · 密集路口"),
		TEXT("高速环道 · 多车道"),
		TEXT("立体立交 · 长直道"),
		TEXT("乡村田野 · 窄弯道"),
	};

	/**
	 * The scrollable map list.
	 *
	 * The left column is a list of map cards now, and the cards are live Slate
	 * widgets: each one carries the level's own screenshot, so it cannot be
	 * baked into a picture. The artwork only draws the panel behind them.
	 * Every number is design space, like every other rectangle in this file.
	 */
	namespace MapList
	{
		/** 左栏只保留独立悬浮的地图卡片列表（无外框、无搜索框、无顶部小地图）；
		 *  ListX/ListW 较卡片左缘多留 10px 辉光余量，避免选中态外发光被裁剪。 */
		constexpr float ListX = 20.f;
		constexpr float ListY = 122.f;
		constexpr float ListW = 372.f;
		constexpr float ListH = 944.f;

		/** 常态卡片 326x198（2x 贴图 T_MapCard* 为 652x396）；选中后等比放大至 ~339x206。
		 *  共六张地图卡（Town10HD / 01 / 02 / 04 / 06 / 07），列表可滚动。 */
		constexpr float CardW = 326.f;
		constexpr float CardH = 208.f;
		constexpr float CardGap = 8.f;

		/** 每个槽位在上下左右都预留呼吸与外发光空间；卡片本体放进 CardBody，
		 *  仅 CardBody 做渲染缩放，不会挤压下方其它卡片位置。 */
		constexpr float SlotW = 364.f;
		constexpr float SlotH = 212.f;
		constexpr float ActiveScale = 1.04f;
		constexpr float HoverScale = 1.022f;

		constexpr float ShotX = 9.f;
		constexpr float ShotY = 7.f;
		constexpr float ShotW = 308.f;
		constexpr float ShotH = 154.f;
		constexpr float NameX = 14.f;

		/** The teal the map names and the ACTIVE tag are drawn in (#22d3ee). */
		const FLinearColor& MapTeal()
		{
			static const FLinearColor Teal(0.133f, 0.827f, 0.933f, 1.f);
			return Teal;
		}
	}

	FHoloRect VehicleSlotRect(int32 Slot)
	{
		return HoloGeo::VehicleSlots[FMath::Clamp(Slot, 0, 7)];
	}

	FHoloRect WeatherSliderRect(int32 Slider)
	{
		return HoloGeo::WeatherSliders[FMath::Clamp(Slider, 0, 7)];
	}

	/** Transparent until hovered, so a hotspot never hides the artwork. */
	const FButtonStyle& HoloHotspotStyle()
	{
		static FButtonStyle Style;
		static bool bBuilt = false;
		if (!bBuilt)
		{
			bBuilt = true;
			FSlateBrush Clear;
			Clear.DrawAs = ESlateBrushDrawType::NoDrawType;
			FSlateBrush Hover = *FCoreStyle::Get().GetBrush("WhiteBrush");
			Hover.TintColor = FSlateColor(FLinearColor(0.133f, 0.827f, 0.933f, 0.12f));
			FSlateBrush Pressed = *FCoreStyle::Get().GetBrush("WhiteBrush");
			Pressed.TintColor = FSlateColor(FLinearColor(0.133f, 0.827f, 0.933f, 0.24f));
			Style.SetNormal(Clear);
			Style.SetHovered(Hover);
			Style.SetPressed(Pressed);
			Style.SetDisabled(Clear);
			Style.SetNormalPadding(FMargin(0.f));
			Style.SetPressedPadding(FMargin(0.f));
		}
		return Style;
	}

	/** Holographic scrollbar for the map list: 6px rounded cyan thumb on a
	 *  faint dark track, replacing the stock grey Slate scrollbar. */
	const FScrollBarStyle& HoloMapScrollBarStyle()
	{
		static const FScrollBarStyle Style = []()
		{
			static const FSlateNoResource Empty;
			static const FSlateRoundedBoxBrush Track(
				FLinearColor(0.035f, 0.098f, 0.173f, 0.42f), 3.f,
				FLinearColor(0.133f, 0.827f, 0.933f, 0.12f), 1.f);
			static const FSlateRoundedBoxBrush Thumb(
				FLinearColor(0.133f, 0.827f, 0.933f, 0.40f), 3.f,
				FLinearColor(0.706f, 0.961f, 1.f, 0.35f), 1.f);
			static const FSlateRoundedBoxBrush ThumbHover(
				FLinearColor(0.133f, 0.827f, 0.933f, 0.72f), 3.f,
				FLinearColor(0.706f, 0.961f, 1.f, 0.55f), 1.f);
			static const FSlateRoundedBoxBrush ThumbDrag(
				FLinearColor(0.176f, 0.831f, 0.749f, 0.95f), 3.f,
				FLinearColor(1.f, 1.f, 1.f, 0.70f), 1.f);
			FScrollBarStyle S;
			S.HorizontalBackgroundImage = Empty;
			S.HorizontalTopSlotImage = Empty;
			S.HorizontalBottomSlotImage = Empty;
			S.VerticalBackgroundImage = Track;
			S.VerticalTopSlotImage = Track;
			S.VerticalBottomSlotImage = Track;
			S.NormalThumbImage = Thumb;
			S.HoveredThumbImage = ThumbHover;
			S.DraggedThumbImage = ThumbDrag;
			S.Thickness = 6.f;
			return S;
		}();
		return Style;
	}

	/** Draws nothing in any state. A header tab uses this: its own box
	 *  (SHoloTabArt) owns every pixel of the tab, so the shared hotspot wash
	 *  must not paint over it -- and the wash would spill 2px outside the
	 *  frame, because the click rect is larger than the frame. */
	const FButtonStyle& HoloTabButtonStyle()
	{
		static FButtonStyle Style;
		static bool bBuilt = false;
		if (!bBuilt)
		{
			bBuilt = true;
			FSlateBrush Clear;
			Clear.DrawAs = ESlateBrushDrawType::NoDrawType;
			Style.SetNormal(Clear);
			Style.SetHovered(Clear);
			Style.SetPressed(Clear);
			Style.SetDisabled(Clear);
			Style.SetNormalPadding(FMargin(0.f));
			Style.SetPressedPadding(FMargin(0.f));
		}
		return Style;
	}

	/** Converts an sRGB hex color + linear alpha into Slate's linear color space
	 *  so dark obsidian UI surfaces never wash out under sRGB gamma encoding. */
	FLinearColor HoloHex(uint8 R, uint8 G, uint8 B, float A = 1.f)
	{
		FLinearColor C = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		C.A = A;
		return C;
	}

	/** The art spec gives its colours as sRGB hex, and Slate wants linear.
	 *  Passing the sRGB floats straight into FLinearColor renders one gamma
	 *  step brighter than the hex says, so the tab colours go through here. */
	FLinearColor Srgb(float R, float G, float B)
	{
		auto ToLinear = [](float C)
		{
			return C <= 0.04045f ? C / 12.92f : FMath::Pow((C + 0.055f) / 1.055f, 2.4f);
		};
		return FLinearColor(ToLinear(R), ToLinear(G), ToLinear(B), 1.f);
	}
}

// ---------------------------------------------------------------------- //
// IHoloAnimated
//
// An overlay widget that wants to be repainted every frame.
//
// The cockpit's animations are deliberately confined to the overlay layer and
// to render transforms. A widget that changed its own size would move the
// hotspot that sits on it and the click would land somewhere else; a widget
// that changed its own position would do the same. So an animated widget may
// only change what it draws.
// ---------------------------------------------------------------------- //

class IHoloAnimated
{
public:
	virtual ~IHoloAnimated() = default;
	/** Advances the widget's own animation and repaints it if it changed. */
	virtual void AnimateHolo(float DeltaSeconds) = 0;
};

// ---------------------------------------------------------------------- //
// SHoloSlider
//
// The eight weather sliders are baked into the region texture, so the track
// and the knob are a picture. This widget owns the input and repaints the
// filled part and the knob on top of that picture, which is what makes the
// control follow the value instead of only looking like it does.
// ---------------------------------------------------------------------- //

class SHoloSlider : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloSlider) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
		SLATE_ARGUMENT(int32, Index)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		Index = InArgs._Index;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(226.f, 24.f);
	}

	virtual void AnimateHolo(float DeltaSeconds) override
	{
		// Repaint when the value behind this slider changes (e.g. choosing a
		// weather preset moves the knob and fills the track) even though no
		// pointer event touched the widget.
		const float Fraction = FMath::Clamp(CurrentFraction(), 0.f, 1.f);
		if (!FMath::IsNearlyEqual(Fraction, LastFraction, 0.0005f))
		{
			LastFraction = Fraction;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		const float Fraction = FMath::Clamp(CurrentFraction(), 0.f, 1.f);
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		// Hotspot is 24px tall now, so the track centre rides the widget centre.
		const float CenterY = Size.Y * 0.5f;
		constexpr float TrackH = 5.f;
		constexpr float GlowH = 11.f;
		constexpr float HaloSize = 22.f;
		constexpr float KnobSize = 13.f;
		constexpr float CoreSize = 5.f;
		const FLinearColor Accent = (Index == 0)
			? Srgb(0.984f, 0.749f, 0.141f)   // #FBBF24: 太阳方位角走暖琥珀，与左侧天气球表盘呼应
			: Srgb(0.133f, 0.827f, 0.933f);  // #22D3EE: 其余气象项走青绿光轨
		const FLinearColor GlowColor(Accent.R, Accent.G, Accent.B, 0.24f);
		const FLinearColor Core(0.016f, 0.063f, 0.118f, 1.f);
		static const TSharedRef<FSlateBrush> HaloBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::White, HaloSize * 0.5f, FVector2f(HaloSize, HaloSize));
		static const TSharedRef<FSlateBrush> KnobBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::White, KnobSize * 0.5f, FVector2f(KnobSize, KnobSize));
		static const TSharedRef<FSlateBrush> KnobCoreBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::White, CoreSize * 0.5f, FVector2f(CoreSize, CoreSize));
		if (Fraction > 0.f)
		{
			const float FillW = FMath::Max(4.f, Size.X * Fraction);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(FillW, GlowH),
					FSlateLayoutTransform(FVector2f(0.f, CenterY - GlowH * 0.5f))),
				White, ESlateDrawEffect::None, GlowColor);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(FillW, TrackH),
					FSlateLayoutTransform(FVector2f(0.f, CenterY - TrackH * 0.5f))),
				White, ESlateDrawEffect::None, Accent);
		}
		const float KnobX = Size.X * Fraction;
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
			AllottedGeometry.ToPaintGeometry(
				FVector2f(HaloSize, HaloSize),
				FSlateLayoutTransform(FVector2f(
					KnobX - HaloSize * 0.5f, CenterY - HaloSize * 0.5f))),
			&HaloBrush.Get(), ESlateDrawEffect::None, FLinearColor(Accent.R, Accent.G, Accent.B, 0.30f));
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
			AllottedGeometry.ToPaintGeometry(
				FVector2f(KnobSize, KnobSize),
				FSlateLayoutTransform(FVector2f(
					KnobX - KnobSize * 0.5f, CenterY - KnobSize * 0.5f))),
			&KnobBrush.Get(), ESlateDrawEffect::None, Accent);
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 2,
			AllottedGeometry.ToPaintGeometry(
				FVector2f(CoreSize, CoreSize),
				FSlateLayoutTransform(FVector2f(
					KnobX - CoreSize * 0.5f, CenterY - CoreSize * 0.5f))),
			&KnobCoreBrush.Get(), ESlateDrawEffect::None,
			(Index == 0) ? FLinearColor(1.f, 0.96f, 0.85f, 1.f) : Core);
		return LayerId + 3;
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
		{
			return FReply::Unhandled();
		}
		bDragging = true;
		MoveTo(MyGeometry, MouseEvent);
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (!bDragging || !HasMouseCapture())
		{
			return FReply::Unhandled();
		}
		MoveTo(MyGeometry, MouseEvent);
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent&) override
	{
		if (!bDragging)
		{
			return FReply::Unhandled();
		}
		bDragging = false;
		// The backend only hears about a drag when the button comes up: every
		// request costs a CARLA RPC round trip and a drag emits dozens of steps.
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnWeatherSliderReleased(Index);
		}
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
	{
		bDragging = false;
	}

private:
	float CurrentFraction() const
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			return Pinned->GetWeatherSliderFraction(Index);
		}
		return 0.f;
	}

	void MoveTo(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
	{
		const FVector2D Local = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
		const double Width = MyGeometry.GetLocalSize().X;
		const float Fraction = Width > 0.0
			? FMath::Clamp(static_cast<float>(Local.X / Width), 0.f, 1.f)
			: 0.f;
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnWeatherSliderMoved(Index, Fraction);
		}
	}

	TWeakPtr<FTestPlatformHoloHost> Host;
	int32 Index = 0;
	bool bDragging = false;
	float LastFraction = -1.f;
};

// ---------------------------------------------------------------------- //
// SHoloViewportCatcher
//
// The free 3D band. Drag pans the overview camera, the wheel zooms it and a
// double click resets it -- exactly what the native panel's catcher does, so
// the cockpit does not turn the map into a dead picture.
// ---------------------------------------------------------------------- //

class SHoloViewportCatcher : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SHoloViewportCatcher) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(HoloGeo::FreeView.W, HoloGeo::FreeView.H);
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&,
		FSlateWindowElementList&, int32 LayerId, const FWidgetStyle&, bool) const override
	{
		// Nothing: the live world shows through this rectangle.
		return LayerId;
	}

	virtual FReply OnMouseButtonDown(const FGeometry&, const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton
			&& MouseEvent.GetEffectingButton() != EKeys::RightMouseButton)
		{
			return FReply::Unhandled();
		}
		bDragging = true;
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry&, const FPointerEvent& MouseEvent) override
	{
		if (!bDragging || !HasMouseCapture())
		{
			return FReply::Unhandled();
		}
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnViewportPan(MouseEvent.GetCursorDelta());
		}
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent&) override
	{
		if (!bDragging)
		{
			return FReply::Unhandled();
		}
		bDragging = false;
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& MouseEvent) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnViewportZoom(MouseEvent.GetWheelDelta());
		}
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonDoubleClick(const FGeometry&, const FPointerEvent&) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnViewportReset();
		}
		return FReply::Handled();
	}

	virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
	{
		bDragging = false;
	}

private:
	TWeakPtr<FTestPlatformHoloHost> Host;
	bool bDragging = false;
};

// ---------------------------------------------------------------------- //
// SHoloMapDragCatcher
//
// Invisible input layer over the map card column. Press and drag up/down
// scrolls the list (content follows the pointer); a press without movement
// selects the card under the pointer; the wheel scrolls as before. Drag
// distance and scroll offset are both in the canvas' design pixels because
// AbsoluteToLocal maps the scaled viewport back to the 1920x1080 design space.
// ---------------------------------------------------------------------- //

class SHoloMapDragCatcher final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SHoloMapDragCatcher) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		SetVisibility(EVisibility::Visible);
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(346.f, 944.f);
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&,
		FSlateWindowElementList&, int32 LayerId, const FWidgetStyle&, bool) const override
	{
		return LayerId;
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
		{
			return FReply::Unhandled();
		}
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		if (!Pinned.IsValid())
		{
			return FReply::Unhandled();
		}
		bPressed = true;
		bDragging = false;
		StartLocal = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
		PressScroll = Pinned->GetMapListScrollOffset();
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		if (!Pinned.IsValid())
		{
			return FReply::Unhandled();
		}
		if (!bPressed || !HasMouseCapture())
		{
			Pinned->OnMapListHoverAt(MouseEvent.GetScreenSpacePosition());
			return FReply::Unhandled();
		}
		const FVector2D Cur = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
		if (!bDragging && FMath::Abs(Cur.Y - StartLocal.Y) >= 6.f)
		{
			bDragging = true;
			Pinned->ClearMapListHover();
		}
		if (bDragging)
		{
			// Dragging content down (positive delta) reveals earlier cards,
			// i.e. reduces the scroll offset.
			Pinned->SetMapListScrollOffset(PressScroll - float(Cur.Y - StartLocal.Y));
		}
		return FReply::Handled();
	}

	virtual void OnMouseEnter(const FGeometry&, const FPointerEvent& MouseEvent) override
	{
		if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnMapListHoverAt(MouseEvent.GetScreenSpacePosition());
		}
	}

	virtual void OnMouseLeave(const FPointerEvent&) override
	{
		if (!bDragging)
		{
			if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				Pinned->ClearMapListHover();
			}
		}
	}

	virtual FCursorReply OnCursorQuery(const FGeometry&, const FPointerEvent&) const override
	{
		if (bDragging)
		{
			return FCursorReply::Cursor(EMouseCursor::GrabHand);
		}
		if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			if (Pinned->IsMapCardHovered())
			{
				return FCursorReply::Cursor(EMouseCursor::Hand);
			}
		}
		return FCursorReply::Unhandled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (!bPressed)
		{
			return FReply::Unhandled();
		}
		const bool bWasDrag = bDragging;
		bPressed = false;
		bDragging = false;
		if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			if (!bWasDrag)
			{
				Pinned->OnMapListClickAt(MouseEvent.GetScreenSpacePosition());
			}
			if (MyGeometry.IsUnderLocation(MouseEvent.GetScreenSpacePosition()))
			{
				Pinned->OnMapListHoverAt(MouseEvent.GetScreenSpacePosition());
			}
			else
			{
				Pinned->ClearMapListHover();
			}
		}
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual FReply OnMouseWheel(const FGeometry&,
		const FPointerEvent& MouseEvent) override
	{
		if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->SetMapListScrollOffset(
				Pinned->GetMapListScrollOffset() - MouseEvent.GetWheelDelta() * 64.f);
			Pinned->RequestMapListHoverRefresh(MouseEvent.GetScreenSpacePosition());
			return FReply::Handled();
		}
		return FReply::Unhandled();
	}

	virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
	{
		bPressed = false;
		bDragging = false;
	}

private:
	TWeakPtr<FTestPlatformHoloHost> Host;
	bool bPressed = false;
	bool bDragging = false;
	FVector2D StartLocal = FVector2D::ZeroVector;
	float PressScroll = 0.f;
};

// ---------------------------------------------------------------------- //
// SHoloVehicleSlot
//
// One pedestal slot. The artwork no longer draws a "3D SLOT" pill: the slot
// shows the vehicle itself -- a turntable sheet that was rendered offline
// (tools/holo/render_vehicle_shots.py) with the 24 frames of one turn side
// by side. The widget cuts the frame it needs out of that sheet with the
// brush's UV region and advances it while the pointer rests on the slot, so
// the car turns when you look at it.
//
// The slot is also the control: clicking it selects the vehicle, and the
// vehicle in force wears a cyan frame plus the amber badge above it.
// ---------------------------------------------------------------------- //

/** Moves a value towards its target at a fixed speed, and lands on it. */
static float HoloFadeStep(float Current, float Target, float DeltaSeconds, float Speed)
{
	const float Next = FMath::FInterpTo(Current, Target, DeltaSeconds, Speed);
	return FMath::IsNearlyEqual(Next, Target, 0.002f) ? Target : Next;
}

/** The animated face of an overlay widget, whatever its own type is. */
template <typename WidgetType>
static TSharedPtr<IHoloAnimated> AsAnimated(const TSharedPtr<WidgetType>& Widget)
{
	return StaticCastSharedPtr<IHoloAnimated>(Widget);
}

/** The same, for a widget that is only held by reference. */
template <typename WidgetType>
static TSharedPtr<IHoloAnimated> AsAnimated(const TSharedRef<WidgetType>& Widget)
{
	return AsAnimated(TSharedPtr<WidgetType>(Widget));
}

class SHoloVehicleSlot : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloVehicleSlot) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
		SLATE_ARGUMENT(int32, Index)
		/** The height of the picture inside the slot, in design pixels. */
		SLATE_ARGUMENT(float, PictureHeight)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		Index = InArgs._Index;
		PictureHeight = InArgs._PictureHeight;
		Brush = MakeShared<FSlateBrush>(*FCoreStyle::Get().GetBrush("WhiteBrush"));
		Brush->DrawAs = ESlateBrushDrawType::Image;
	}

	/** Points the slot at its turntable sheet. */
	void SetSheet(UTexture2D* Texture)
	{
		Brush->SetResourceObject(Texture);
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(123.f, 58.f);
	}

	/**
	 * The slot's own animation: the hover wash fades in and out, and the frame
	 * of the vehicle in force breathes. Only the paint changes -- the slot
	 * keeps its own size, so the hotspot on it stays where it is.
	 */
	void TriggerRotateTransition(int32 Delta, int32 SlotIndex)
	{
		RotateDir = (Delta >= 0) ? 1.f : -1.f;
		RotateDelay = float((Delta >= 0) ? SlotIndex : (7 - SlotIndex)) * 0.012f;
		RotateAnimElapsed = 0.f;
	}

	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bHovered = Pinned.IsValid() && Pinned->IsVehicleHovered(Index);
		const bool bSelected = Pinned.IsValid() && Pinned->IsVehicleSelected(Index);
		const float TargetWash = bHovered ? 0.12f : 0.f;
		const float TargetSelect = bSelected ? 1.f : 0.f;
		const float NextWash = HoloFadeStep(WashAlpha, TargetWash, DeltaSeconds, 14.f);
		const float NextSelectAlpha = HoloFadeStep(SelectAlpha, TargetSelect, DeltaSeconds, 14.f);
		bool bChanged = !FMath::IsNearlyEqual(NextWash, WashAlpha, 0.002f)
			|| !FMath::IsNearlyEqual(NextSelectAlpha, SelectAlpha, 0.002f);
		WashAlpha = NextWash;
		SelectAlpha = NextSelectAlpha;
		if (!bSelected && !FMath::IsNearlyEqual(SelectBrightness, 0.75f, 0.002f))
		{
			SelectBrightness = 0.75f;
			bChanged = true;
		}

		constexpr float RotateDuration = 0.14f;
		if (RotateAnimElapsed < RotateDelay + RotateDuration)
		{
			RotateAnimElapsed += DeltaSeconds;
			const float T = FMath::Clamp((RotateAnimElapsed - RotateDelay) / RotateDuration, 0.f, 1.f);
			const float Ease = 1.f - FMath::Square(1.f - T);
			SetRenderTransform(FSlateRenderTransform(FVector2D(RotateDir * 24.f * (1.f - Ease), 0.f)));
			SetRenderOpacity(FMath::Lerp(0.15f, 1.f, Ease));
			bChanged = true;
		}
		else if (!bRotateSettled)
		{
			bRotateSettled = true;
			SetRenderTransform(FSlateRenderTransform(FVector2D::ZeroVector));
			SetRenderOpacity(1.f);
		}
		if (RotateAnimElapsed < RotateDelay + RotateDuration)
		{
			bRotateSettled = false;
		}
		if (bChanged || (SelectAlpha > 0.002f && !FMath::IsNearlyEqual(SelectAlpha, TargetSelect, 0.002f)))
		{
			if (bSelected)
			{
				SelectBrightness = 0.75f + 0.25f * (Pinned.IsValid() ? Pinned->HoloBreath(2.2f) : 0.5f);
			}
			BreathAccum = 0.f;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
		else if (bSelected)
		{
			// Steady-state selected halo breath runs smoothly at 20 Hz instead of 60 Hz.
			BreathAccum += DeltaSeconds;
			if (BreathAccum >= 0.05f)
			{
				BreathAccum = 0.f;
				SelectBrightness = 0.75f + 0.25f * (Pinned.IsValid() ? Pinned->HoloBreath(2.2f) : 0.5f);
				Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bSelected = Pinned.IsValid() && Pinned->IsVehicleSelected(Index);

		// 1) Paint the 3D perspective sector highlight BEHIND the car so the
		// ring wedge lights up under its wheels without occluding the chassis.
		const int32 SafeIdx = FMath::Clamp(Index, 0, 7);
		const HoloGeo::FHoloRect& SlotRect = HoloGeo::VehicleSlots[SafeIdx];
		const HoloGeo::FHoloQuad& Quad = HoloGeo::VehicleBayQuads[SafeIdx];
		FVector2f Bay[4];
		FVector2f Centroid = FVector2f::ZeroVector;
		for (int32 k = 0; k < 4; ++k)
		{
			Bay[k] = FVector2f(Quad.X[k] - SlotRect.X, Quad.Y[k] - SlotRect.Y);
			Centroid += Bay[k];
		}
		Centroid *= 0.25f;

		auto MakeClosedLoop = [](const FVector2f* Pts)
		{
			TArray<FVector2f> Loop;
			Loop.Reserve(5);
			for (int32 k = 0; k < 4; ++k)
			{
				Loop.Add(Pts[k]);
			}
			Loop.Add(Pts[0]);
			return Loop;
		};

		const TArray<FVector2f> OuterPoly = MakeClosedLoop(Bay);
		if (WashAlpha > 0.001f)
		{
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), TArray<FVector2f>(OuterPoly),
				ESlateDrawEffect::None, FLinearColor(0.133f, 0.827f, 0.933f, WashAlpha * 2.2f), true, 4.5f);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), TArray<FVector2f>(OuterPoly),
				ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, FMath::Clamp(WashAlpha * 5.0f, 0.f, 0.85f)), true, 1.6f);
		}

		if (SelectAlpha > 0.002f)
		{
			const float AlphaMul = SelectAlpha * SelectBrightness;
			FVector2f InsetBay[4];
			for (int32 k = 0; k < 4; ++k)
			{
				InsetBay[k] = FMath::Lerp(Bay[k], Centroid, 0.12f);
			}
			const TArray<FVector2f> InnerPoly = MakeClosedLoop(InsetBay);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), TArray<FVector2f>(OuterPoly),
				ESlateDrawEffect::None, FLinearColor(0.133f, 0.827f, 0.933f, 0.34f * AlphaMul), true, 6.0f);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), InnerPoly,
				ESlateDrawEffect::None, FLinearColor(0.133f, 0.827f, 0.933f, 0.24f * AlphaMul), true, 6.0f);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(), TArray<FVector2f>(OuterPoly),
				ESlateDrawEffect::None, FLinearColor(0.55f, 0.95f, 1.0f, AlphaMul), true, 2.2f);
		}

		// 2) Paint the car turntable ON TOP, bottom-aligned to PictureHeight so
		// the wheels sit cleanly on the 3D tilted sector pad.
		if (Brush->GetResourceObject() != nullptr)
		{
			const UTexture2D* SheetTexture = Cast<UTexture2D>(Brush->GetResourceObject());
			const int32 TexWidth = SheetTexture ? SheetTexture->GetSizeX() : 0;
			const int32 TexHeight = SheetTexture ? SheetTexture->GetSizeY() : 0;
			float Aspect = VehicleFrameAspect;
			if (TexWidth > 0 && TexHeight > 0
				&& TexWidth % VehicleFrameCount == 0
				&& TexWidth >= VehicleFrameCount * 16)
			{
				Aspect = (float(TexWidth) / float(VehicleFrameCount)) / float(TexHeight);
			}
			float Width = FMath::Min(Size.X * 1.28f, PictureHeight * Aspect);
			float Height = Width / Aspect;
			const float U = float(CurrentFrame()) / float(VehicleFrameCount);
			Brush->SetUVRegion(FBox2f(FVector2f(U, 0.f),
				FVector2f(U + 1.f / float(VehicleFrameCount), 1.f)));
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 2,
				AllottedGeometry.ToPaintGeometry(FVector2f(Width, Height),
					FSlateLayoutTransform(FVector2f((Size.X - Width) * 0.5f, PictureHeight - Height))),
				Brush.Get(), ESlateDrawEffect::None, FLinearColor::White);
		}
		else
		{
			// No turntable sheet yet (catalog vehicles beyond the 8 pre-rendered):
			// draw a restrained holographic wireframe silhouette instead of a blank bay.
			const float BaseY = PictureHeight;
			const float W = FMath::Min(Size.X * 0.92f, 96.f);
			const float H = W * 0.46f;
			const float Cx = Size.X * 0.5f;
			auto P = [Cx, W, H, BaseY](float nx, float ny)
			{
				return FVector2f(Cx + nx * W * 0.5f, BaseY - (1.f - ny) * H);
			};
			auto DrawLoop = [&](const TArray<FVector2f>& Pts, float WidthLine, const FLinearColor& Color)
			{
				TArray<FVector2f> Closed = Pts;
				if (Closed.Num() > 0)
				{
					Closed.Add(Pts[0]);
				}
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 2,
					AllottedGeometry.ToPaintGeometry(), Closed, ESlateDrawEffect::None, Color, true, WidthLine);
			};
			const FLinearColor BodyLine(0.133f, 0.827f, 0.933f, 0.62f);
			const FLinearColor DetailLine(0.133f, 0.827f, 0.933f, 0.34f);
			DrawLoop({ P(-0.92f, 0.05f), P(-0.98f, 0.34f), P(-0.86f, 0.50f), P(-0.46f, 0.56f),
				P(-0.20f, 0.90f), P(0.34f, 0.90f), P(0.66f, 0.58f), P(0.92f, 0.52f),
				P(0.98f, 0.30f), P(0.90f, 0.05f) }, 1.5f, BodyLine);
			DrawLoop({ P(-0.36f, 0.58f), P(-0.16f, 0.84f), P(0.30f, 0.84f), P(0.56f, 0.58f) }, 1.1f, DetailLine);
			auto AddWheel = [&](float nx)
			{
				TArray<FVector2f> Wheel;
				const float R = 0.17f * H;
				for (int32 k = 0; k < 10; ++k)
				{
					const float Ang = 2.f * PI * float(k) / 10.f;
					Wheel.Add(FVector2f(Cx + nx * W * 0.5f + R * FMath::Cos(Ang), BaseY - R + R * FMath::Sin(Ang)));
				}
				DrawLoop(Wheel, 1.2f, BodyLine);
			};
			AddWheel(-0.58f);
			AddWheel(0.58f);
		}

		return LayerId + 3;
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
		{
			return FReply::Unhandled();
		}
		bPressed = true;
		bDragging = false;
		bDragHandled = false;
		StartDragX = float(MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition()).X);
		LastDragX = StartDragX;
		DragAccum = 0.f;
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (!bPressed || !HasMouseCapture())
		{
			return FReply::Unhandled();
		}
		const float CurX = float(MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition()).X);
		if (!bDragging && FMath::Abs(CurX - StartDragX) >= 6.f)
		{
			bDragging = true;
		}
		if (bDragging)
		{
			bDragHandled = true;
			const float Step = 64.f;
			DragAccum += CurX - LastDragX;
			if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				// Dragging content left (negative delta) advances the ring.
				while (DragAccum <= -Step)
				{
					Pinned->RotateVehicleRing(1);
					DragAccum += Step;
				}
				while (DragAccum >= Step)
				{
					Pinned->RotateVehicleRing(-1);
					DragAccum -= Step;
				}
			}
		}
		LastDragX = CurX;
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry&,
		const FPointerEvent&) override
	{
		if (!bPressed)
		{
			return FReply::Unhandled();
		}
		const bool bWasDrag = bDragHandled;
		bPressed = false;
		bDragging = false;
		bDragHandled = false;
		if (!bWasDrag)
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				Pinned->OnSelectVehicle(Index);
			}
		}
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
	{
		bPressed = false;
		bDragging = false;
		bDragHandled = false;
	}

	virtual void OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnHoverVehicle(Index);
		}
	}

	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnUnhoverVehicle(Index);
		}
	}

	virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& MouseEvent) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->RotateVehicleRing(MouseEvent.GetWheelDelta() > 0.f ? -1 : 1);
			return FReply::Handled();
		}
		return FReply::Unhandled();
	}

private:
	/** The frame on screen: rests on the bay's radial-outward heading, and
	 *  spins smoothly from that heading while hovered. */
	int32 CurrentFrame() const
	{
		const int32 Base = VehicleBaseFrames[FMath::Clamp(Index, 0, 7)];
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		if (!Pinned.IsValid() || !Pinned->IsVehicleHovered(Index))
		{
			return Base;
		}
		const int32 Delta = FMath::FloorToInt(Pinned->VehicleFrame() * float(VehicleFrameCount));
		return (Base + FMath::Clamp(Delta, 0, VehicleFrameCount - 1)) % VehicleFrameCount;
	}

	TWeakPtr<FTestPlatformHoloHost> Host;
	int32 Index = 0;
	float PictureHeight = 66.f;
	TSharedPtr<FSlateBrush> Brush;
	/** The live opacity of the hover wash. */
	float WashAlpha = 0.f;

public:
	/** The wash's live opacity: the log reads it to show the fade. */
	float CurrentWash() const { return WashAlpha; }

private:
	/** The live brightness and synchronized fade alpha of the frame of the vehicle in force. */
	float SelectBrightness = 0.75f;
	float SelectAlpha = 0.f;
	float BreathAccum = 0.f;
	float RotateAnimElapsed = 1.f;
	float RotateDelay = 0.f;
	float RotateDir = 1.f;
	bool bRotateSettled = true;
	/** Horizontal press-and-drag gesture (swipe left/right rotates the ring). */
	bool bPressed = false;
	bool bDragging = false;
	bool bDragHandled = false;
	float StartDragX = 0.f;
	float LastDragX = 0.f;
	float DragAccum = 0.f;
};

/** Frameless glowing dual-chevron arrow for ring rotation (35% idle -> 95% hover + nudge). */
class SHoloSideArrow final : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloSideArrow) : _bLeft(true) {}
		SLATE_ARGUMENT(bool, bLeft)
		SLATE_ATTRIBUTE(bool, IsHovered)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		bLeft = InArgs._bLeft;
		IsHoveredAttr = InArgs._IsHovered;
		SetVisibility(EVisibility::HitTestInvisible);
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(16.f, 26.f);
	}

	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const bool bHov = IsHoveredAttr.Get(false);
		const float Target = bHov ? 1.f : 0.f;
		const float Next = HoloFadeStep(HoverLerp, Target, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(Next, HoverLerp, 0.002f))
		{
			HoverLerp = Next;
			const float NudgeX = (bLeft ? -3.f : 3.f) * HoverLerp;
			const float Scale = FMath::Lerp(1.f, 1.14f, HoverLerp);
			SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
			SetRenderTransform(FSlateRenderTransform(FScale2D(Scale), FVector2D(NudgeX, 0.f)));
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FVector2f S(AllottedGeometry.GetLocalSize());
		const float Alpha = FMath::Lerp(0.38f, 1.0f, HoverLerp);
		const FLinearColor LineColor = FMath::Lerp(
			FLinearColor(0.38f, 0.88f, 0.98f, Alpha),
			FLinearColor(0.86f, 0.98f, 1.0f, Alpha),
			HoverLerp);
		auto DrawChevron = [&](float XTip, float XWing, float HalfH, float Width, float GlowA, float LineA)
		{
			TArray<FVector2f> Pts;
			Pts.Add(FVector2f(XWing, S.Y * 0.5f - HalfH));
			Pts.Add(FVector2f(XTip, S.Y * 0.5f));
			Pts.Add(FVector2f(XWing, S.Y * 0.5f + HalfH));
			if (GlowA > 0.01f)
			{
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
					AllottedGeometry.ToPaintGeometry(), Pts, ESlateDrawEffect::None,
					FLinearColor(0.133f, 0.827f, 0.933f, GlowA), true, Width + 3.5f);
			}
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(), Pts, ESlateDrawEffect::None,
				FLinearColor(LineColor.R, LineColor.G, LineColor.B, LineA), true, Width);
		};
		const float Tip1 = bLeft ? (S.X * 0.18f) : (S.X * 0.82f);
		const float Wing1 = bLeft ? (S.X * 0.60f) : (S.X * 0.40f);
		const float Tip2 = bLeft ? (S.X * 0.48f) : (S.X * 0.52f);
		const float Wing2 = bLeft ? (S.X * 0.86f) : (S.X * 0.14f);
		DrawChevron(Tip1, Wing1, S.Y * 0.36f, 1.6f, 0.38f * HoverLerp, Alpha);
		DrawChevron(Tip2, Wing2, S.Y * 0.25f, 1.25f, 0.24f * HoverLerp, Alpha * 0.68f);
		return LayerId + 2;
	}

private:
	bool bLeft = true;
	TAttribute<bool> IsHoveredAttr;
	float HoverLerp = 0.f;
};

// ---------------------------------------------------------------------- //
// SHoloSolarDome
//
// Live overlay over the oblique-perspective weather ball baked into
// T_HoloWeather. The texture carries the static ground grid, the road
// stretching to the vanishing point (102, 62), the horizon, the tilted
// solar orbit / ticks and the E/W readout marks. This widget paints
// everything that reacts to the live weather state using the same 2.5D
// projection (f=150, camera height=22):
//   - sun progress arc along the tilted orbit, light cone, ground spot and
//     glowing sun disc for sun_azimuth_angle [-180, +180];
//   - overcast sky wash + perspective cloud bands (cloudiness, wind);
//   - slanted two-depth rain streaks and road splashes (precipitation, wind);
//   - perspective wind streamlines (wind_intensity);
//   - longitudinal wet sheen along the road, sun reflection streak,
//     perspective puddles and rain ripples (wetness / deposits);
//   - fused fog / dust haze veil + drifting dust motes
//     (fog_density / dust_storm).
// Ground and sky geometry stay clear of the bottom readout strip (y >= 92).
// ---------------------------------------------------------------------- //

class SHoloSolarDome final : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloSolarDome) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		SetVisibility(EVisibility::HitTestInvisible);
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(212.f, 112.f);
	}

	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		if (!Pinned.IsValid())
		{
			return;
		}
		const float Dt = FMath::Clamp(DeltaSeconds, 0.f, 0.1f);
		AnimTime += Dt;

		auto ReadFrac = [&Pinned](const TCHAR* Key, float DefaultValue)
		{
			return FMath::Clamp(Pinned->GetWeatherParamValue(Key, DefaultValue) / 100.f, 0.f, 1.f);
		};
		const float TargetAzimuthNow = Pinned->GetSunAzimuthDeg();
		const float TCloud = ReadFrac(TEXT("cloudiness"), 10.f);
		const float TRain = ReadFrac(TEXT("precipitation"), 0.f);
		const float TFog = ReadFrac(TEXT("fog_density"), 0.f);
		const float TWet = ReadFrac(TEXT("wetness"), 0.f);
		const float TDeposit = ReadFrac(TEXT("precipitation_deposits"), 0.f);
		const float TDust = ReadFrac(TEXT("dust_storm"), 0.f);
		const float TWind = ReadFrac(TEXT("wind_intensity"), 10.f);

		auto Ease = [Dt](float& Current, float Target, float Speed)
		{
			if (FMath::Abs(Target - Current) < 0.002f)
			{
				const bool bChanged = !FMath::IsNearlyEqual(Current, Target, 0.0005f);
				Current = Target;
				return bChanged;
			}
			const float Prev = Current;
			Current = FMath::FInterpTo(Current, Target, Dt, Speed);
			if (FMath::Abs(Target - Current) < 0.002f)
			{
				Current = Target;
			}
			return !FMath::IsNearlyEqual(Prev, Current, 0.0005f);
		};

		if (!bHasAzimuth)
		{
			bHasAzimuth = true;
			DisplayAzimuth = TargetAzimuthNow;
			TargetAzimuth = TargetAzimuthNow;
			DisplayCloud = TCloud;
			TargetCloud = TCloud;
			DisplayRain = TRain;
			TargetRain = TRain;
			DisplayFog = TFog;
			TargetFog = TFog;
			DisplayWet = TWet;
			TargetWet = TWet;
			DisplayDeposit = TDeposit;
			TargetDeposit = TDeposit;
			DisplayDust = TDust;
			TargetDust = TDust;
			DisplayWind = TWind;
			TargetWind = TWind;
			Pinned->SetSunAngleReadout(DisplayAzimuth);
			Invalidate(EInvalidateWidgetReason::Paint);
			return;
		}

		TargetAzimuth = TargetAzimuthNow;
		TargetCloud = TCloud;
		TargetRain = TRain;
		TargetFog = TFog;
		TargetWet = TWet;
		TargetDeposit = TDeposit;
		TargetDust = TDust;
		TargetWind = TWind;

		bool bDirty = false;
		if (!FMath::IsNearlyEqual(DisplayAzimuth, TargetAzimuth, 0.08f))
		{
			const float Prev = DisplayAzimuth;
			DisplayAzimuth = FMath::FInterpTo(DisplayAzimuth, TargetAzimuth, Dt, 16.f);
			if (FMath::Abs(TargetAzimuth - DisplayAzimuth) < 0.15f)
			{
				DisplayAzimuth = TargetAzimuth;
			}
			if (!FMath::IsNearlyEqual(Prev, DisplayAzimuth, 0.01f))
			{
				Pinned->SetSunAngleReadout(DisplayAzimuth);
				bDirty = true;
			}
		}
		else if (!FMath::IsNearlyEqual(DisplayAzimuth, TargetAzimuth, 0.01f))
		{
			DisplayAzimuth = TargetAzimuth;
			Pinned->SetSunAngleReadout(DisplayAzimuth);
			bDirty = true;
		}

		bDirty |= Ease(DisplayCloud, TargetCloud, 8.f);
		bDirty |= Ease(DisplayRain, TargetRain, 8.f);
		bDirty |= Ease(DisplayFog, TargetFog, 8.f);
		bDirty |= Ease(DisplayWet, TargetWet, 8.f);
		bDirty |= Ease(DisplayDeposit, TargetDeposit, 8.f);
		bDirty |= Ease(DisplayDust, TargetDust, 8.f);
		bDirty |= Ease(DisplayWind, TargetWind, 8.f);

		// Cloud drift, rain fall, wind lines and dust motes are time-driven:
		// keep interactive edits at full frame rate, throttle idle ambient drift to 15 Hz.
		const bool bMotion = DisplayCloud > 0.01f || DisplayRain > 0.01f || DisplayFog > 0.01f
			|| DisplayDust > 0.01f || DisplayWet > 0.01f || DisplayDeposit > 0.01f
			|| DisplayWind > 0.13f;
		if (bDirty)
		{
			AmbientAccum = 0.f;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
		else if (bMotion)
		{
			AmbientAccum += DeltaSeconds;
			if (AmbientAccum >= (1.f / 15.f))
			{
				AmbientAccum = 0.f;
				Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer();
		if (White == nullptr || Renderer == nullptr)
		{
			return LayerId;
		}
		const FSlateResourceHandle WhiteHandle = Renderer->GetResourceHandle(*White);
		const FSlateRenderTransform& RT = AllottedGeometry.GetAccumulatedRenderTransform();

		// Canvas-local coordinates of the 212x112 weather ball.
		constexpr float FOCAL = 150.f;
		constexpr float CAM_H = 22.f;
		constexpr float HX = 102.f;      // vanishing point x
		constexpr float HY = 62.f;       // horizon y
		const float Az = FMath::Clamp(DisplayAzimuth, -180.f, 180.f);
		const float Theta = (PI * 0.5f) * (1.f - Az / 180.f);
		const float T = AnimTime;

		const float Cloud = DisplayCloud;
		const float Rain = DisplayRain;
		const float Fog = DisplayFog;
		const float Wet = DisplayWet;
		const float Deposit = DisplayDeposit;
		const float Dust = DisplayDust;
		const float Wind = DisplayWind;

		// Sun visibility is attenuated by cloud / fog / dust, but the core
		// keeps a floor so the azimuth node stays readable in bad weather.
		const float SunVis = FMath::Clamp(
			(1.f - 0.55f * Cloud) * (1.f - 0.50f * Fog) * (1.f - 0.55f * Dust), 0.18f, 1.f);

		auto MakeVertex = [&RT](const FVector2f& Pos, const FColor& Color)
		{
			return FSlateVertex::Make<ESlateVertexRounding::Disabled>(
				RT, Pos, FVector2f(0.5f, 0.5f), Color);
		};
		auto Byte = [](float A01) -> uint8
		{
			return (uint8)FMath::Clamp(FMath::RoundToInt(A01 * 255.f), 0, 255);
		};
		auto Col = [&Byte](int32 Rc, int32 Gc, int32 Bc, float A01) -> FColor
		{
			return FColor((uint8)FMath::Clamp(Rc, 0, 255), (uint8)FMath::Clamp(Gc, 0, 255),
				(uint8)FMath::Clamp(Bc, 0, 255), Byte(A01));
		};
		auto Rand01 = [](int32 Seed) -> float
		{
			return FMath::Frac(FMath::Sin(float(Seed) * 12.9898f + 0.37f) * 43758.5453f);
		};

		// 2.5D perspective projection shared with gen_textures.py gen_weather:
		//   scale = f / d;  px = HX + X*scale;  py = HY + (CAM_H - Y)*scale.
		auto Proj = [FOCAL, CAM_H, HX, HY](float X, float Y, float D) -> FVector2f
		{
			const float Sc = FOCAL / FMath::Max(D, 1.f);
			return FVector2f(HX + X * Sc, HY + (CAM_H - Y) * Sc);
		};
		// Tilted solar orbit: yaw 10°, pitch/back tilt 15°, centre depth 185,
		// radius 92. theta runs from pi (east, -180°) through pi/2 (zenith,
		// 0°) to 0 (west, +180°).
		auto OrbitByTheta = [](float Th) -> FVector3f
		{
			const float U = 92.f * FMath::Cos(Th);
			const float V = 92.f * FMath::Sin(Th);
			const float C10 = FMath::Cos(10.f * PI / 180.f);
			const float S10 = FMath::Sin(10.f * PI / 180.f);
			const float C15 = FMath::Cos(15.f * PI / 180.f);
			const float S15 = FMath::Sin(15.f * PI / 180.f);
			return FVector3f(U * C10, V * C15, 185.f - U * S10 + V * S15);
		};
		auto OrbitToScreen = [&OrbitByTheta, &Proj](float Th) -> FVector2f
		{
			const FVector3f W = OrbitByTheta(Th);
			return Proj(W.X, W.Y, W.Z);
		};

		const FVector3f SunW = OrbitByTheta(Theta);
		const FVector2f SunPos = Proj(SunW.X, SunW.Y, SunW.Z);
		const float SunScale = 185.f / FMath::Max(SunW.Z, 1.f);
		const FVector2f SunGround = Proj(SunW.X, 0.f, SunW.Z);

		// One vertex-colored batch in strict back-to-front order: indices are
		// blended in submission order, so every translucent layer from the
		// road up to the atmosphere composites in a single draw call.
		TArray<FSlateVertex> Verts;
		TArray<SlateIndex> Indices;
		Verts.Reserve(4096);
		Indices.Reserve(16384);

		auto PushVert = [&Verts, &MakeVertex](const FVector2f& Pos, const FColor& Color) -> SlateIndex
		{
			const SlateIndex Index = (SlateIndex)Verts.Num();
			Verts.Add(MakeVertex(Pos, Color));
			return Index;
		};
		auto AddTri = [&Indices](SlateIndex A, SlateIndex B, SlateIndex C)
		{
			Indices.Add(A);
			Indices.Add(B);
			Indices.Add(C);
		};
		auto AddQuad = [&PushVert, &AddTri](const FVector2f& P0, const FVector2f& P1,
			const FVector2f& P2, const FVector2f& P3,
			const FColor& C0, const FColor& C1, const FColor& C2, const FColor& C3)
		{
			const SlateIndex A = PushVert(P0, C0);
			const SlateIndex B = PushVert(P1, C1);
			const SlateIndex C = PushVert(P2, C2);
			const SlateIndex D = PushVert(P3, C3);
			AddTri(A, B, C);
			AddTri(A, C, D);
		};
		auto AddSeg = [&AddQuad](const FVector2f& A, const FVector2f& B, float HalfW,
			const FColor& CA, const FColor& CB)
		{
			const float Dx = B.X - A.X;
			const float Dy = B.Y - A.Y;
			const float Len = FMath::Max(0.001f, FMath::Sqrt(Dx * Dx + Dy * Dy));
			const float Px = -Dy / Len * HalfW;
			const float Py = Dx / Len * HalfW;
			AddQuad(FVector2f(A.X - Px, A.Y - Py), FVector2f(A.X + Px, A.Y + Py),
				FVector2f(B.X + Px, B.Y + Py), FVector2f(B.X - Px, B.Y - Py),
				CA, CA, CB, CB);
		};
		auto AddDisc = [&PushVert, &AddTri](const FVector2f& Center, float Rx, float Ry,
			const FColor& CenterColor, const FColor& EdgeColor, int32 Segments)
		{
			if (CenterColor.A == 0 && EdgeColor.A == 0)
			{
				return;
			}
			const SlateIndex CenterIdx = PushVert(Center, CenterColor);
			SlateIndex Prev = INDEX_NONE;
			for (int32 i = 0; i <= Segments; ++i)
			{
				const float Ang = (2.f * PI * float(i)) / float(Segments);
				const FVector2f Pos(Center.X + Rx * FMath::Cos(Ang), Center.Y + Ry * FMath::Sin(Ang));
				const SlateIndex Idx = PushVert(Pos, EdgeColor);
				if (i > 0)
				{
					AddTri(CenterIdx, Prev, Idx);
				}
				Prev = Idx;
			}
		};

		// ------------------------------------------------------------------ //
		// L1: road weather — wet sheen along the road, sun reflection streak,
		// perspective puddles and rain ripples.
		// ------------------------------------------------------------------ //
		if (Wet > 0.004f)
		{
			static const float WetD[7] = { 118.f, 130.f, 150.f, 180.f, 230.f, 300.f, 400.f };
			static const float WetA[7] = { 0.95f, 1.0f, 0.88f, 0.66f, 0.42f, 0.18f, 0.f };
			const int32 Cols = 6;
			auto LatProfile = [](float U)
			{
				return FMath::Pow(FMath::Max(0.f, FMath::Sin(PI * U)), 1.1f);
			};
			auto RoadCol = [&Col](float Lat, float Alpha) -> FColor
			{
				const float Mix = FMath::Clamp(Lat, 0.f, 1.f);
				return Col(
					FMath::RoundToInt(FMath::Lerp(103.f, 224.f, Mix)),
					FMath::RoundToInt(FMath::Lerp(232.f, 242.f, Mix)),
					FMath::RoundToInt(FMath::Lerp(249.f, 254.f, Mix)), Alpha);
			};
			for (int32 r = 0; r < 6; ++r)
			{
				for (int32 c = 0; c < Cols; ++c)
				{
					const float U0 = float(c) / float(Cols);
					const float U1 = float(c + 1) / float(Cols);
					const float X0 = -17.f + 34.f * U0;
					const float X1 = -17.f + 34.f * U1;
					const float L0 = LatProfile(U0);
					const float L1 = LatProfile(U1);
					const float A00 = 0.26f * Wet * WetA[r] * L0;
					const float A10 = 0.26f * Wet * WetA[r] * L1;
					const float A11 = 0.26f * Wet * WetA[r + 1] * L1;
					const float A01 = 0.26f * Wet * WetA[r + 1] * L0;
					AddQuad(
						Proj(X0, 0.f, WetD[r]), Proj(X1, 0.f, WetD[r]),
						Proj(X1, 0.f, WetD[r + 1]), Proj(X0, 0.f, WetD[r + 1]),
						RoadCol(L0, A00), RoadCol(L1, A10),
						RoadCol(L1, A11), RoadCol(L0, A01));
				}
			}

			// Warm or cooled reflection streak of the sun on the wet road.
			if (SunVis > 0.02f)
			{
				static const float StreakD[6] = { 118.f, 138.f, 165.f, 200.f, 245.f, 300.f };
				static const float StreakA[6] = { 0.95f, 0.88f, 0.72f, 0.52f, 0.28f, 0.f };
				const float Xc = FMath::Clamp(SunW.X, -12.f, 12.f);
				const float CoolMix = FMath::Clamp(
					(Fog * 0.8f + Rain * 0.4f + Cloud * 0.25f) * (0.4f + 0.6f * Wet), 0.f, 1.f);
				const int32 SR = FMath::RoundToInt(FMath::Lerp(251.f, 103.f, CoolMix));
				const int32 SG = FMath::RoundToInt(FMath::Lerp(191.f, 232.f, CoolMix));
				const int32 SB = FMath::RoundToInt(FMath::Lerp(36.f, 249.f, CoolMix));
				for (int32 r = 0; r < 5; ++r)
				{
					for (int32 c = 0; c < 3; ++c)
					{
						const float U0 = float(c) / 3.f;
						const float U1 = float(c + 1) / 3.f;
						const float Lat0 = FMath::Sin(PI * U0);
						const float Lat1 = FMath::Sin(PI * U1);
						const float X0 = Xc + (-1.f + 2.f * U0) * 4.5f;
						const float X1 = Xc + (-1.f + 2.f * U1) * 4.5f;
						const float A00 = 0.18f * Wet * SunVis * StreakA[r] * Lat0;
						const float A10 = 0.18f * Wet * SunVis * StreakA[r] * Lat1;
						const float A11 = 0.18f * Wet * SunVis * StreakA[r + 1] * Lat1;
						const float A01 = 0.18f * Wet * SunVis * StreakA[r + 1] * Lat0;
						AddQuad(
							Proj(X0, 0.f, StreakD[r]), Proj(X1, 0.f, StreakD[r]),
							Proj(X1, 0.f, StreakD[r + 1]), Proj(X0, 0.f, StreakD[r + 1]),
							Col(SR, SG, SB, A00), Col(SR, SG, SB, A10),
							Col(SR, SG, SB, A11), Col(SR, SG, SB, A01));
					}
				}
			}
		}

		if (Deposit > 0.02f)
		{
			struct FPuddle { float X; float D; float Rx; float Ry; };
			const FPuddle Puddles[3] = {
				{ -6.5f, 132.f, 13.0f, 2.6f },
				{ 7.0f, 165.f, 10.5f, 2.1f },
				{ -0.5f, 225.f, 7.0f, 1.3f },
			};
			const int32 Count = 1 + (Deposit > 0.25f ? 1 : 0) + (Deposit > 0.65f ? 1 : 0);
			const float Scale = 0.72f + 0.28f * Deposit;
			for (int32 i = 0; i < Count; ++i)
			{
				const FVector2f C = Proj(Puddles[i].X, 0.f, Puddles[i].D);
				const float Rx = Puddles[i].Rx * Scale;
				const float Ry = Puddles[i].Ry * Scale;
				const float FillA = (0.16f + 0.18f * Deposit) * (i == 0 ? 1.f : 0.9f);
				AddDisc(C, Rx, Ry, Col(14, 165, 233, FillA), Col(14, 165, 233, 0.f), 18);

				// Expanding ripple only while rain is falling.
				if (Rain > 0.15f && Deposit > 0.15f)
				{
					const float Rt = FMath::Frac(T * 0.55f + 0.37f * float(i));
					const float RRx = FMath::Max(0.8f, Rx * (0.35f + 0.58f * Rt));
					const float RRy = FMath::Max(0.35f, Ry * (0.35f + 0.58f * Rt));
					const float RA = 0.22f * Rain * Deposit * (1.f - Rt)
						* FMath::Clamp(Rt * 6.f, 0.f, 1.f);
					const int32 Segs = 18;
					SlateIndex PrevOuter = INDEX_NONE;
					SlateIndex PrevInner = INDEX_NONE;
					for (int32 s = 0; s <= Segs; ++s)
					{
						const float Ang = (2.f * PI * float(s)) / float(Segs);
						const float Co = FMath::Cos(Ang);
						const float Si = FMath::Sin(Ang);
						const SlateIndex Io = PushVert(
							FVector2f(C.X + (RRx + 0.5f) * Co, C.Y + (RRy + 0.25f) * Si),
							Col(186, 230, 253, RA));
						const SlateIndex Ii = PushVert(
							FVector2f(C.X + FMath::Max(0.f, RRx - 0.5f) * Co,
								C.Y + FMath::Max(0.f, RRy - 0.25f) * Si),
							Col(186, 230, 253, RA * 0.2f));
						if (s > 0)
						{
							AddTri(PrevOuter, PrevInner, Io);
							AddTri(PrevInner, Ii, Io);
						}
						PrevOuter = Io;
						PrevInner = Ii;
					}
				}

				// Top crescent highlight (#BAE6FD).
				const float ArcA = 0.22f + 0.26f * Deposit;
				const int32 ArcSegs = 12;
				FVector2f PrevP(0.f, 0.f);
				float PrevA = 0.f;
				for (int32 s = 0; s <= ArcSegs; ++s)
				{
					const float U = float(s) / float(ArcSegs);
					const float Ang = PI + PI * U;
					const FVector2f P(C.X + Rx * 0.96f * FMath::Cos(Ang),
						C.Y + Ry * 0.92f * FMath::Sin(Ang));
					const float A = ArcA * FMath::Pow(FMath::Max(0.f, FMath::Sin(PI * U)), 0.8f);
					if (s > 0)
					{
						AddQuad(FVector2f(PrevP.X, PrevP.Y - 0.45f),
							FVector2f(P.X, P.Y - 0.45f),
							FVector2f(P.X, P.Y + 0.40f),
							FVector2f(PrevP.X, PrevP.Y + 0.40f),
							Col(186, 230, 253, PrevA), Col(186, 230, 253, A),
							Col(186, 230, 253, A * 0.35f), Col(186, 230, 253, PrevA * 0.35f));
					}
					PrevP = P;
					PrevA = A;
				}
			}
		}

		// ------------------------------------------------------------------ //
		// Overcast sky wash behind the sun (screen-space, clipped above horizon)
		// ------------------------------------------------------------------ //
		if (Cloud > 0.01f)
		{
			const int32 Rows = 8;
			const int32 Cols = 6;
			for (int32 r = 0; r < Rows; ++r)
			{
				const float V0 = float(r) / float(Rows);
				const float V1 = float(r + 1) / float(Rows);
				const float Y0 = 4.f + (HY - 0.5f - 4.f) * V0;
				const float Y1 = 4.f + (HY - 0.5f - 4.f) * V1;
				for (int32 c = 0; c < Cols; ++c)
				{
					const float U0 = float(c) / float(Cols);
					const float U1 = float(c + 1) / float(Cols);
					const float X0 = 14.f + 174.f * U0;
					const float X1 = 14.f + 174.f * U1;
					auto WashCol = [&](float U, float V) -> FColor
					{
						const float Lat = FMath::Pow(FMath::Max(0.f, FMath::Sin(PI * U)), 0.9f);
						const float A = 0.20f * Cloud * (0.62f + 0.38f * V) * Lat;
						return Col(91, 127, 163, A);
					};
					AddQuad(FVector2f(X0, Y0), FVector2f(X1, Y0),
						FVector2f(X1, Y1), FVector2f(X0, Y1),
						WashCol(U0, V0), WashCol(U1, V0), WashCol(U1, V1), WashCol(U0, V1));
				}
			}
		}

		// ------------------------------------------------------------------ //
		// L2: sun light cone down to the road, ground spot and glowing sun node
		// ------------------------------------------------------------------ //
		{
			const FVector2f Base[5] = {
				FVector2f(SunGround.X - 22.f * SunScale, SunGround.Y),
				FVector2f(SunGround.X - 11.f * SunScale, SunGround.Y),
				FVector2f(SunGround.X, SunGround.Y),
				FVector2f(SunGround.X + 11.f * SunScale, SunGround.Y),
				FVector2f(SunGround.X + 22.f * SunScale, SunGround.Y) };
			const float BaseA[5] = { 0.f, 0.024f, 0.055f, 0.024f, 0.f };
			const SlateIndex Apex = PushVert(SunPos, Col(251, 191, 36, 0.26f * SunVis));
			SlateIndex Prev = INDEX_NONE;
			for (int32 b = 0; b < 5; ++b)
			{
				const SlateIndex Idx = PushVert(Base[b], Col(245, 180, 50, BaseA[b] * SunVis));
				if (b > 0)
				{
					AddTri(Apex, Prev, Idx);
				}
				Prev = Idx;
			}

			// Ground light patch under the sun projection.
			AddDisc(SunGround, 16.f * SunScale, 3.2f * SunScale,
				Col(251, 191, 36, 0.24f * SunVis), Col(251, 191, 36, 0.f), 16);

			// Three-layer glowing sun node (depth-scaled).
			AddDisc(SunPos, 14.f * SunScale, 14.f * SunScale,
				Col(245, 158, 11, 0.34f * SunVis), Col(245, 158, 11, 0.f), 20);
			AddDisc(SunPos, 5.8f * SunScale, 5.8f * SunScale,
				Col(251, 191, 36, 0.85f), Col(251, 191, 36, 0.f), 16);
			// Core keeps a 0.45 floor so the azimuth node never disappears.
			const float CoreA = FMath::Clamp(0.55f + 0.45f * SunVis, 0.55f, 1.f);
			AddDisc(SunPos, 2.6f * SunScale, 2.6f * SunScale,
				Col(255, 251, 235, CoreA), Col(255, 251, 235, CoreA), 12);
		}

		// ------------------------------------------------------------------ //
		// L3: perspective cloud bands at two depths
		// ------------------------------------------------------------------ //
		auto AddCloudBand = [&](float CenterY, float HalfH, float HalfW, float CenterX,
			int32 Rc, int32 Gc, int32 Bc, float PeakA, float Phase, float Speed, bool bTopHighlight)
		{
			if (PeakA < 0.004f)
			{
				return;
			}
			const int32 Cols = 14;
			const int32 Rows = 3;
			const float RowOff[3] = { -1.f, 0.f, 1.f };
			const float RowA[3] = { 0.96f, 0.78f, 0.f };
			const float YMax = HY - 0.8f;
			TArray<FVector2f> P;
			TArray<float> A;
			TArray<FVector2f> TopP;
			TArray<float> TopA;
			P.SetNumUninitialized((Cols + 1) * Rows);
			A.SetNumUninitialized((Cols + 1) * Rows);
			TopP.SetNumUninitialized(Cols + 1);
			TopA.SetNumUninitialized(Cols + 1);
			const float Drift = CenterX + FMath::Sin(T * 0.25f + Phase) * 4.f;
			for (int32 c = 0; c <= Cols; ++c)
			{
				const float U = float(c) / float(Cols);
				const float X = Drift + (-1.f + 2.f * U) * HalfW;
				const float Edge = FMath::Clamp((X - 8.f) / 8.f, 0.f, 1.f)
					* FMath::Clamp((204.f - X) / 8.f, 0.f, 1.f);
				const float Env = FMath::Pow(FMath::Max(0.f, FMath::Sin(PI * U)), 0.72f);
				const float Lump = 0.62f + 0.38f * FMath::Sin(U * 5.4f + Phase + T * Speed * 2.2f);
				const float Mod = Env * Lump * Edge;
				for (int32 r = 0; r < Rows; ++r)
				{
					FVector2f Pos(X, CenterY + RowOff[r] * HalfH);
					float Alpha = PeakA * Mod * RowA[r];
					if (Pos.Y > YMax)
					{
						const float Over = Pos.Y - YMax;
						Pos.Y = YMax;
						Alpha *= FMath::Clamp(1.f - Over / 2.f, 0.f, 1.f);
					}
					if (Pos.Y < 2.f)
					{
						Pos.Y = 2.f;
						Alpha = 0.f;
					}
					const int32 k = r * (Cols + 1) + c;
					P[k] = Pos;
					A[k] = Alpha;
				}
				FVector2f HP(X, CenterY - HalfH * 1.04f);
				float HA = FMath::Min(0.22f, PeakA * 0.80f) * Mod;
				if (HP.Y > YMax)
				{
					HP.Y = YMax;
					HA = 0.f;
				}
				if (HP.Y < 2.f)
				{
					HP.Y = 2.f;
					HA = 0.f;
				}
				TopP[c] = HP;
				TopA[c] = HA;
			}
			for (int32 r = 0; r < Rows - 1; ++r)
			{
				for (int32 c = 0; c < Cols; ++c)
				{
					const int32 I0 = r * (Cols + 1) + c;
					const int32 I1 = I0 + 1;
					const int32 I2 = I0 + (Cols + 1);
					const int32 I3 = I2 + 1;
					AddQuad(P[I0], P[I1], P[I3], P[I2],
						Col(Rc, Gc, Bc, A[I0]), Col(Rc, Gc, Bc, A[I1]),
						Col(Rc, Gc, Bc, A[I3]), Col(Rc, Gc, Bc, A[I2]));
				}
			}
			if (bTopHighlight)
			{
				for (int32 c = 0; c < Cols; ++c)
				{
					const FVector2f& P0 = TopP[c];
					const FVector2f& P1 = TopP[c + 1];
					const float A0 = TopA[c];
					const float A1 = TopA[c + 1];
					AddQuad(FVector2f(P0.X, P0.Y - 0.45f), FVector2f(P1.X, P1.Y - 0.45f),
						FVector2f(P1.X, P1.Y + 0.45f), FVector2f(P0.X, P0.Y + 0.45f),
						Col(186, 230, 253, A0), Col(186, 230, 253, A1),
						Col(186, 230, 253, A1 * 0.55f), Col(186, 230, 253, A0 * 0.55f));
				}
			}
		};

		if (Cloud > 0.015f)
		{
			const float Overcast = FMath::SmoothStep(0.58f, 1.0f, Cloud);
			if (Overcast > 0.01f)
			{
				AddCloudBand(54.0f, 3.2f, 44.f, 102.f, 8, 22, 38, 0.30f * Overcast,
					1.7f, 0.22f + 0.35f * Wind, false);
			}
			const float LFar = FMath::SmoothStep(0.24f, 0.78f, Cloud);
			if (LFar > 0.01f)
			{
				AddCloudBand(50.5f, 2.2f, 30.f, 102.f, 148, 184, 212, 0.19f * LFar,
					1.3f, 0.25f + 0.40f * Wind, false);
			}
			const float LNear = FMath::SmoothStep(0.03f, 0.42f, Cloud);
			AddCloudBand(43.5f, 3.8f, 46.f, 102.f, 148, 184, 212, 0.30f * LNear,
				0.4f, 0.30f + 0.45f * Wind, true);
			const float LHigh = FMath::SmoothStep(0.55f, 1.0f, Cloud);
			if (LHigh > 0.01f)
			{
				AddCloudBand(38.5f, 2.8f, 38.f, 96.f, 160, 194, 220, 0.24f * LHigh,
					2.6f, 0.34f + 0.50f * Wind, true);
			}
		}

		// ------------------------------------------------------------------ //
		// L3: perspective wind streamlines (driven by wind_intensity)
		// ------------------------------------------------------------------ //
		const float WindAmt = FMath::Clamp((Wind - 0.12f) / 0.50f, 0.f, 1.f);
		if (WindAmt > 0.02f)
		{
			const float RainDamp = (Rain > 0.4f && Wind > 0.3f) ? 0.6f : 1.f;
			const int32 Count = 2 + (Wind > 0.55f ? 1 : 0) + (Wind > 0.82f ? 1 : 0);
			const float PeakA = (0.14f + 0.26f * WindAmt) * RainDamp;
			static const float WDepth[4] = { 150.f, 230.f, 330.f, 195.f };
			static const float WLen[4] = { 36.f, 25.f, 18.f, 29.f };
			for (int32 i = 0; i < Count; ++i)
			{
				const float Seed = Rand01(i * 17 + 3);
				const float Seed2 = Rand01(i * 17 + 5);
				const float Scale = 150.f / WDepth[i];
				const float BaseY = Proj(0.f, 48.f, WDepth[i]).Y;
				const float Len = WLen[i] * (0.85f + 0.25f * Seed) + 4.f * WindAmt;
				const float Amp = 1.4f + 0.8f * Seed2;
				const float Speed = (18.f + 22.f * Wind) * Scale * (0.85f + 0.35f * Seed);
				const float Travel = 200.f + Len;
				const float StartX = 6.f - Len + FMath::Frac(Seed2 + T * Speed / Travel) * Travel;
				const int32 Segs = 8;
				TArray<FVector2f> Pts;
				TArray<float> AA;
				Pts.SetNumUninitialized(Segs + 1);
				AA.SetNumUninitialized(Segs + 1);
				for (int32 k = 0; k <= Segs; ++k)
				{
					const float U = float(k) / float(Segs);
					FVector2f P(StartX + Len * U,
						BaseY + Amp * FMath::Sin(U * 4.8f + Seed * 6.f + T * 1.6f));
					float Alpha = PeakA * FMath::Pow(FMath::Max(0.f, FMath::Sin(PI * U)), 1.25f);
					if (P.Y > HY - 0.6f || P.Y < 2.f || P.X < 4.f || P.X > 208.f)
					{
						Alpha = 0.f;
					}
					P.Y = FMath::Clamp(P.Y, 2.f, HY - 0.6f);
					P.X = FMath::Clamp(P.X, 4.f, 208.f);
					Pts[k] = P;
					AA[k] = Alpha;
				}
				const int32 Rc = (i % 2 == 0) ? 34 : 103;
				const int32 Gc = (i % 2 == 0) ? 211 : 232;
				const int32 Bc = (i % 2 == 0) ? 238 : 249;
				for (int32 k = 0; k < Segs; ++k)
				{
					AddQuad(FVector2f(Pts[k].X, Pts[k].Y - 0.45f),
						FVector2f(Pts[k + 1].X, Pts[k + 1].Y - 0.45f),
						FVector2f(Pts[k + 1].X, Pts[k + 1].Y + 0.45f),
						FVector2f(Pts[k].X, Pts[k].Y + 0.45f),
						Col(Rc, Gc, Bc, AA[k]), Col(Rc, Gc, Bc, AA[k + 1]),
						Col(Rc, Gc, Bc, AA[k + 1] * 0.7f), Col(Rc, Gc, Bc, AA[k] * 0.7f));
				}
			}
		}

		// ------------------------------------------------------------------ //
		// L3: two-depth rain streaks (far / near perspective layers) + splashes
		// ------------------------------------------------------------------ //
		if (Rain > 0.015f)
		{
			const float SlantK = 0.06f + 0.50f * Wind;
			const float RainAmp = 0.4f + 0.6f * Rain;
			auto AddRainLayer = [&](int32 SeedBase, int32 Count, float HalfSpan,
				float StartY, float LandY, float LenBase, float HalfWidth,
				float AlphaMin, float AlphaMax, float SpeedBase)
			{
				for (int32 i = 0; i < Count; ++i)
				{
					const float R0 = Rand01(SeedBase + i * 11 + 1);
					const float R1 = Rand01(SeedBase + i * 11 + 3);
					const float R2 = Rand01(SeedBase + i * 11 + 5);
					const float R3 = Rand01(SeedBase + i * 11 + 7);
					const float R4 = Rand01(SeedBase + i * 11 + 9);
					const float XBase = HX + (-HalfSpan + 2.f * HalfSpan * R0);
					const float Speed = SpeedBase * (0.80f + 0.35f * R2) * (0.85f + 0.25f * Rain);
					const float Span = FMath::Max(1.f, LandY - StartY);
					const float Prog = FMath::Frac(R1 + T * Speed / Span);
					const float TipY = StartY + Prog * Span;
					const float Len = LenBase * (0.75f + 0.45f * R3) * (0.80f + 0.40f * Rain);
					FVector2f Tail(XBase - SlantK * Len, TipY - Len);
					FVector2f Tip(XBase, TipY);
					float TailA = AlphaMin * RainAmp * FMath::Clamp(Prog * 5.f, 0.f, 1.f)
						* (0.72f + 0.28f * R4);
					float TipA = AlphaMax * RainAmp * (0.72f + 0.28f * R4);
					if (Tail.Y < 2.f)
					{
						Tail.Y = 2.f;
						TailA *= 0.5f;
					}
					if (Tip.Y > LandY)
					{
						Tip.Y = LandY;
					}
					const float Dx = Tip.X - Tail.X;
					const float Dy = Tip.Y - Tail.Y;
					const float DLen = FMath::Max(0.001f, FMath::Sqrt(Dx * Dx + Dy * Dy));
					const float PerpX = -Dy / DLen * HalfWidth;
					const float PerpY = Dx / DLen * HalfWidth;
					const int32 Rc = FMath::RoundToInt(FMath::Lerp(56.f, 103.f, R4));
					const int32 Gc = FMath::RoundToInt(FMath::Lerp(189.f, 232.f, R4));
					const int32 Bc = FMath::RoundToInt(FMath::Lerp(248.f, 249.f, R4));
					AddQuad(
						FVector2f(Tail.X - PerpX, Tail.Y - PerpY),
						FVector2f(Tail.X + PerpX, Tail.Y + PerpY),
						FVector2f(Tip.X + PerpX, Tip.Y + PerpY),
						FVector2f(Tip.X - PerpX, Tip.Y - PerpY),
						Col(Rc, Gc, Bc, TailA), Col(Rc, Gc, Bc, TailA),
						Col(Rc, Gc, Bc, TipA), Col(Rc, Gc, Bc, TipA));
				}
			};
			// Advisor review: cap both rain layers (max 8 far + 7 near) and soften
			// their alpha so the oblique road stays readable in heavy rain.
			AddRainLayer(100, 4 + FMath::RoundToInt(4.f * Rain), 56.f, 8.f, 73.f,
				5.f, 0.40f, 0.08f, 0.18f, 62.f);
			AddRainLayer(300, 3 + FMath::RoundToInt(4.f * Rain), 82.f, 4.f, 87.f,
				10.f, 0.60f, 0.18f, 0.40f, 92.f);

			if (Rain > 0.12f)
			{
				const int32 SplashCount = FMath::Clamp(2 + FMath::RoundToInt(2.f * Rain), 2, 4);
				for (int32 i = 0; i < SplashCount; ++i)
				{
					const float Period = 0.9f + 0.55f * Rand01(i * 23 + 1);
					const float L = FMath::Frac(T / Period + Rand01(i * 23 + 3));
					if (L > 0.42f)
					{
						continue;
					}
					const float Pulse = FMath::Sin((L / 0.42f) * PI);
					const float Sx = HX + (-42.f + 84.f * Rand01(i * 23 + 5));
					const float Srx = 1.9f + 1.3f * (L / 0.42f);
					const float SA = 0.30f * Rain * Pulse;
					AddDisc(FVector2f(Sx, 86.5f), Srx, 0.75f,
						Col(186, 230, 253, SA), Col(103, 232, 249, 0.f), 10);
					if (i < 2)
					{
						AddDisc(FVector2f(HX + (-34.f + 68.f * Rand01(i * 23 + 7)), 72.6f),
							Srx * 0.55f, 0.45f, Col(186, 230, 253, SA * 0.5f),
							Col(103, 232, 249, 0.f), 8);
					}
				}
			}
		}

		// ------------------------------------------------------------------ //
		// L4: fused fog / dust veil + drifting dust motes
		// ------------------------------------------------------------------ //
		{
			const float FogAmt = FMath::Clamp(Fog, 0.f, 1.f);
			const float DustAmt = FMath::Clamp(Dust, 0.f, 1.f);
			const float WeightSum = FogAmt + DustAmt;
			if (WeightSum > 0.015f)
			{
				// Fog and dust share one veil (never two stacked washes, which
				// would turn to grey mud when both sliders are high).
				const float Fuse = FMath::Clamp(
					FMath::Max(FogAmt, DustAmt) + 0.25f * FMath::Min(FogAmt, DustAmt), 0.f, 1.f);
				const float AtmPeak = 0.40f * Fuse;
				const float Wf = FogAmt / WeightSum;
				const float Wd = DustAmt / WeightSum;
				const int32 Rc = FMath::RoundToInt(FMath::Lerp(200.f, 140.f, Wf));
				const int32 Gc = FMath::RoundToInt(FMath::Lerp(130.f, 178.f, Wf));
				const int32 Bc = FMath::RoundToInt(FMath::Lerp(54.f, 201.f, Wf));
				const float TopY = HY - (18.f + 30.f * Fuse);
				const float BotY = FMath::Min(HY + 24.f * Fuse, 89.5f);
				const int32 Rows = 12;
				const int32 Cols = 8;
				TArray<FVector2f> Pos;
				TArray<float> Alphas;
				Pos.SetNumUninitialized((Rows + 1) * (Cols + 1));
				Alphas.SetNumUninitialized((Rows + 1) * (Cols + 1));
				for (int32 r = 0; r <= Rows; ++r)
				{
					const float V = float(r) / float(Rows);
					const float Y = TopY + (BotY - TopY) * V;
					const float Dy = Y - HY;
					const float HalfW = 88.f * FMath::Sqrt(
						FMath::Max(0.05f, 1.f - FMath::Square(Dy / 78.f)));
					const float Vert = (Y <= HY)
						? FMath::Pow(FMath::Clamp((Y - TopY) / FMath::Max(1.f, HY - TopY), 0.f, 1.f), 1.35f)
						: FMath::Pow(FMath::Clamp(1.f - (Y - HY) / FMath::Max(1.f, BotY - HY), 0.f, 1.f), 1.15f);
					for (int32 c = 0; c <= Cols; ++c)
					{
						const float U = float(c) / float(Cols);
						const float Lateral = FMath::Pow(
							FMath::Max(0.f, FMath::Sin(PI * U)), 0.85f);
						const float Breathe = 0.88f
							+ 0.12f * FMath::Sin(U * 2.f * PI + T * 0.35f + V * 2.1f);
						const float X = HX + (2.f * U - 1.f) * HalfW
							+ Dy * 0.18f * Wind * Wd;
						const int32 k = r * (Cols + 1) + c;
						Pos[k] = FVector2f(FMath::Clamp(X, 4.f, 208.f), Y);
						Alphas[k] = AtmPeak * Vert * Lateral * Breathe;
					}
				}
				for (int32 r = 0; r < Rows; ++r)
				{
					for (int32 c = 0; c < Cols; ++c)
					{
						const int32 I0 = r * (Cols + 1) + c;
						const int32 I1 = I0 + 1;
						const int32 I2 = I0 + (Cols + 1);
						const int32 I3 = I2 + 1;
						AddQuad(Pos[I0], Pos[I1], Pos[I3], Pos[I2],
							Col(Rc, Gc, Bc, Alphas[I0]), Col(Rc, Gc, Bc, Alphas[I1]),
							Col(Rc, Gc, Bc, Alphas[I3]), Col(Rc, Gc, Bc, Alphas[I2]));
					}
				}
				if (DustAmt > 0.02f)
				{
					const int32 MoteCount = 6 + FMath::RoundToInt(14.f * DustAmt);
					for (int32 i = 0; i < MoteCount; ++i)
					{
						const float R0 = Rand01(i * 29 + 2);
						const float R1 = Rand01(i * 29 + 4);
						const float R2 = Rand01(i * 29 + 6);
						const float Y = 22.f + 64.f * R0;
						const float DepthT = (Y - 22.f) / 64.f;
						const float Len = (1.5f + 2.5f * R1) * (0.55f + 0.9f * Wind)
							* (0.55f + 0.75f * DepthT);
						const float Speed = (18.f + 27.f * Wind) * (0.8f + 0.4f * R2)
							* (0.6f + 0.7f * DepthT);
						const float Travel = 200.f + Len + 8.f;
						const float X = 6.f - Len + FMath::Frac(R1 + T * Speed / Travel) * Travel;
						const float MA = (0.16f + 0.24f * DustAmt) * (0.65f + 0.35f * R2)
							* (0.55f + 0.45f * DepthT);
						const FVector2f P0(X, Y);
						const FVector2f P1(X + Len * 0.5f, Y);
						const FVector2f P2(X + Len, Y);
						const int32 McR = FMath::RoundToInt(FMath::Lerp(245.f, 252.f, R0));
						const int32 McG = FMath::RoundToInt(FMath::Lerp(158.f, 211.f, R0));
						const int32 McB = FMath::RoundToInt(FMath::Lerp(11.f, 77.f, R0));
						AddQuad(FVector2f(P0.X, P0.Y - 0.45f), FVector2f(P1.X, P1.Y - 0.45f),
							FVector2f(P1.X, P1.Y + 0.45f), FVector2f(P0.X, P0.Y + 0.45f),
							Col(McR, McG, McB, MA * 0.25f), Col(McR, McG, McB, MA),
							Col(McR, McG, McB, MA), Col(McR, McG, McB, MA * 0.25f));
						AddQuad(FVector2f(P1.X, P1.Y - 0.45f), FVector2f(P2.X, P2.Y - 0.45f),
							FVector2f(P2.X, P2.Y + 0.45f), FVector2f(P1.X, P1.Y + 0.45f),
							Col(McR, McG, McB, MA), Col(McR, McG, McB, MA * 0.25f),
							Col(McR, McG, McB, MA * 0.25f), Col(McR, McG, McB, MA));
					}
				}
			}
		}

		// ------------------------------------------------------------------ //
		// Foreground: travelled azimuth arc along the tilted orbit, from the
		// east endpoint (-180°, theta=pi) to the current sun position.
		// ------------------------------------------------------------------ //
		const float Sweep = PI - Theta;
		if (Sweep > 0.01f)
		{
			const int32 N = FMath::Clamp(FMath::CeilToInt(32.f * Sweep / PI), 2, 40);
			TArray<FVector2f> Pts;
			Pts.Reserve(N + 1);
			for (int32 k = 0; k <= N; ++k)
			{
				const float Th = PI - Sweep * (float(k) / float(N));
				Pts.Add(OrbitToScreen(Th));
			}
			auto ArcColor = [&Col](float V, float AlphaScale) -> FColor
			{
				const int32 Rc = FMath::RoundToInt(FMath::Lerp(34.f, 245.f, V));
				const int32 Gc = FMath::RoundToInt(FMath::Lerp(211.f, 158.f, V));
				const int32 Bc = FMath::RoundToInt(FMath::Lerp(238.f, 11.f, V));
				const float A = FMath::Lerp(0.30f, 0.90f, V) * AlphaScale;
				return Col(Rc, Gc, Bc, A);
			};
			// Soft outer glow first, then the crisp core over the top.
			for (int32 k = 0; k < N; ++k)
			{
				const float V0 = float(k) / float(N);
				const float V1 = float(k + 1) / float(N);
				AddSeg(Pts[k], Pts[k + 1], 2.2f, ArcColor(V0, 0.24f), ArcColor(V1, 0.24f));
			}
			for (int32 k = 0; k < N; ++k)
			{
				const float V0 = float(k) / float(N);
				const float V1 = float(k + 1) / float(N);
				AddSeg(Pts[k], Pts[k + 1], 1.0f, ArcColor(V0, 1.f), ArcColor(V1, 1.f));
			}
		}

		if (Verts.Num() > 0 && Indices.Num() > 0)
		{
			FSlateDrawElement::MakeCustomVerts(OutDrawElements, LayerId,
				WhiteHandle, Verts, Indices, nullptr, 0, 0);
		}

		return LayerId + 1;
	}

private:
	TWeakPtr<FTestPlatformHoloHost> Host;
	float DisplayAzimuth = 0.f;
	float TargetAzimuth = 0.f;
	float DisplayCloud = 0.1f;
	float TargetCloud = 0.1f;
	float DisplayRain = 0.f;
	float TargetRain = 0.f;
	float DisplayFog = 0.f;
	float TargetFog = 0.f;
	float DisplayWet = 0.f;
	float TargetWet = 0.f;
	float DisplayDeposit = 0.f;
	float TargetDeposit = 0.f;
	float DisplayDust = 0.f;
	float TargetDust = 0.f;
	float DisplayWind = 0.1f;
	float TargetWind = 0.1f;
	float AnimTime = 0.f;
	float AmbientAccum = 0.f;
	bool bHasAzimuth = false;
};

// ---------------------------------------------------------------------- //
// SHoloTabArt
//
// One header tab's own box: a wash plus four 1px edges. The artwork cannot
// know which tab is in force or under the pointer, and the colours change
// with both, so the box lives in the overlay. It is inset 2px inside the
// click rect by the layout, so two neighbours never share an edge and each
// one reads as a button with four sides of its own.
// ---------------------------------------------------------------------- //

class SHoloTabArt : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloTabArt) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
		SLATE_ARGUMENT(int32, Index)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		Index = InArgs._Index;
		Brush = MakeShared<FSlateBrush>(*FCoreStyle::Get().GetBrush("WhiteBrush"));
		Brush->DrawAs = ESlateBrushDrawType::Box;
		if (const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			const bool bActive = Pinned->IsTabActive(Index);
			WashAlpha = bActive ? 0.14f : 0.f;
			EdgeBlend = bActive ? 1.f : 0.f;
			UnderlineAlpha = bActive ? 1.f : 0.f;
		}
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(1.f, 1.f);
	}

	/**
	 * The tab's own animation: the wash, border emphasis and antialiased active
	 * bottom bar fade smoothly in and out.
	 */
	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bActive = Pinned.IsValid() && Pinned->IsTabActive(Index);
		const bool bHovered = Pinned.IsValid() && Pinned->IsTabHovered(Index);
		float TargetWash = 0.f;
		if (bActive && bHovered) { TargetWash = 0.22f; }
		else if (bHovered) { TargetWash = 0.16f; }
		else if (bActive) { TargetWash = 0.14f; }
		const float TargetEdge = (bActive || bHovered) ? 1.f : 0.f;
		const float TargetUnder = bActive ? 1.f : 0.f;
		const float NextWash = HoloFadeStep(WashAlpha, TargetWash, DeltaSeconds, 14.f);
		const float NextEdge = HoloFadeStep(EdgeBlend, TargetEdge, DeltaSeconds, 14.f);
		const float NextUnder = HoloFadeStep(UnderlineAlpha, TargetUnder, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(NextWash, WashAlpha, 0.002f)
			|| !FMath::IsNearlyEqual(NextEdge, EdgeBlend, 0.002f)
			|| !FMath::IsNearlyEqual(NextUnder, UnderlineAlpha, 0.002f))
		{
			WashAlpha = NextWash;
			EdgeBlend = NextEdge;
			UnderlineAlpha = NextUnder;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(AllottedGeometry.GetLocalSize());

		// Note: SHoloTabArt paints in the Slate overlay ABOVE WBP's T000..T002
		// text blocks. The opaque dark frosted-glass tab body is therefore baked
		// into T_HoloHeader underneath the text (4x supersampled), while this
		// widget only paints the light translucent cyan wash and antialiased
		// borders/accent bar on top so the white tab text stays 100% bright.
		const FVector2f InsetPos(0.75f, 0.75f);
		const FVector2f InsetSize(FMath::Max(1.f, Size.X - 1.5f), FMath::Max(1.f, Size.Y - 1.5f));

		// 1) Translucent cyan energy wash when active or hovered.
		if (WashAlpha > 0.001f)
		{
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(InsetSize, FSlateLayoutTransform(InsetPos)),
				Brush.Get(), ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, WashAlpha));
		}

		// 2) Soft outer cyan glow on active / hovered tabs (antialiased polyline).
		TArray<FVector2f> Outline;
		Outline.Reserve(5);
		Outline.Add(FVector2f(0.5f, 0.5f));
		Outline.Add(FVector2f(Size.X - 0.5f, 0.5f));
		Outline.Add(FVector2f(Size.X - 0.5f, Size.Y - 0.5f));
		Outline.Add(FVector2f(0.5f, Size.Y - 0.5f));
		Outline.Add(FVector2f(0.5f, 0.5f));

		if (EdgeBlend > 0.01f)
		{
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(), Outline,
				ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, 0.28f * EdgeBlend),
				true, 3.6f);
		}

		// 3) Crisp antialiased 4-side border: legible cyan-steel at idle, bright cyan active/hover.
		const FLinearColor IdleEdge = Srgb(0.320f, 0.640f, 0.780f);    // #52A3C7
		const FLinearColor BrightEdge = Srgb(0.310f, 0.910f, 0.990f);  // #4FE8FC
		const FLinearColor Edge(
			FMath::Lerp(IdleEdge.R, BrightEdge.R, EdgeBlend),
			FMath::Lerp(IdleEdge.G, BrightEdge.G, EdgeBlend),
			FMath::Lerp(IdleEdge.B, BrightEdge.B, EdgeBlend),
			FMath::Lerp(0.88f, 1.0f, EdgeBlend));
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 2,
			AllottedGeometry.ToPaintGeometry(), MoveTemp(Outline),
			ESlateDrawEffect::None, Edge, true, 1.4f);

		// 4) Silky antialiased active bottom accent bar (replaces the old SBorder
		// quad whose rotated triangle edges caused visible stair-step aliasing).
		if (UnderlineAlpha > 0.01f)
		{
			TArray<FVector2f> UnderPts;
			UnderPts.Add(FVector2f(1.5f, Size.Y - 1.1f));
			UnderPts.Add(FVector2f(Size.X - 1.5f, Size.Y - 1.1f));
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 3,
				AllottedGeometry.ToPaintGeometry(), UnderPts,
				ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, 0.42f * UnderlineAlpha),
				true, 5.0f);
			FLinearColor Core = Srgb(0.62f, 0.98f, 1.0f);
			Core.A = UnderlineAlpha;
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 4,
				AllottedGeometry.ToPaintGeometry(), MoveTemp(UnderPts),
				ESlateDrawEffect::None, Core, true, 2.2f);
		}
		return LayerId + 5;
	}

private:
	TWeakPtr<FTestPlatformHoloHost> Host;
	int32 Index = 0;
	TSharedPtr<FSlateBrush> Brush;
	/** The live opacity of the wash. */
	float WashAlpha = 0.f;
	/** How far the edges have moved from idle to the brighter tone. */
	float EdgeBlend = 0.f;
	/** Live opacity of the antialiased active bottom accent bar. */
	float UnderlineAlpha = 0.f;
};

// ---------------------------------------------------------------------- //
// SHoloCardGlow
//
// The soft light just inside a selected card's border. It is drawn by the
// overlay rather than baked into the frame texture: the screenshot sits on
// top of the frame, so a baked glow would be hidden under it.
// ---------------------------------------------------------------------- //

class SHoloCardGlow : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloCardGlow) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(1.f, 1.f);
	}

	/**
	 * Active card breathes continuously; hovered non-active card smoothly fades
	 * in a crisp, static cyan rim and soft halo so idle rest stays zero-cost.
	 */
	void SetCardState(bool bInActive, bool bInHovered)
	{
		const bool bChanged = (bActive != bInActive) || (bHovered != bInHovered);
		bActive = bInActive;
		bHovered = bInHovered;
		if (bActive || bHovered || HoverAlpha > 0.002f)
		{
			SetVisibility(EVisibility::HitTestInvisible);
		}
		else
		{
			SetVisibility(EVisibility::Collapsed);
		}
		if (bChanged)
		{
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const float HoverTarget = (!bActive && bHovered) ? 1.f : 0.f;
		const bool bHoverMoving = !FMath::IsNearlyEqual(HoverAlpha, HoverTarget, 0.002f);
		if (bHoverMoving)
		{
			HoverAlpha = HoloFadeStep(HoverAlpha, HoverTarget, DeltaSeconds, 16.f);
			if (!bActive && !bHovered && HoverAlpha <= 0.002f)
			{
				HoverAlpha = 0.f;
				SetVisibility(EVisibility::Collapsed);
			}
			Invalidate(EInvalidateWidgetReason::Paint);
			return;
		}
		if (!bActive)
		{
			return;
		}
		// 1.8 s sine breath looks identical at 20 Hz and saves 67% idle Slate paint.
		BreathAccum += DeltaSeconds;
		if (BreathAccum >= 0.05f)
		{
			BreathAccum = 0.f;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		if (!bActive && HoverAlpha <= 0.002f)
		{
			return LayerId;
		}
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const float Breath = (bActive && Pinned.IsValid()) ? Pinned->HoloBreath(BreathPeriod) : 0.5f;
		const float Brightness = bActive ? (0.72f + 0.28f * Breath) : HoverAlpha;
		const FLinearColor CyanBase = Srgb(0.133f, 0.827f, 0.933f);   // #22D3EE
		const FLinearColor IceCore  = Srgb(0.70f, 0.97f, 1.00f);

		// Shared sheared parallelogram: every card has vertical equal-height
		// sides and top/bottom edges rising 10px to the right (see gen_cards),
		// so adjacent cards stay parallel across the full width.
		constexpr float K = 10.f / 326.f;
		constexpr float Top0 = 10.f;
		const float Bot0 = Size.Y;
		const float InvLen = 1.f / FMath::Sqrt(1.f + K * K);
		const float Ux = InvLen;
		const float Uy = -K * InvLen;
		auto TopYAt = [Top0, K](float X) { return Top0 - K * X; };
		auto BotYAt = [Bot0, K](float X) { return Bot0 - K * X; };

		auto MakeChamferLoop = [&](float Pad)
		{
			const float X0 = -Pad;
			const float X1 = Size.X + Pad;
			const float YtL = TopYAt(X0) - Pad;
			const float YbL = BotYAt(X0) + Pad;
			const float YtR = TopYAt(X1) - Pad;
			const float YbR = BotYAt(X1) + Pad;
			const float C1 = FMath::Max(6.f, 12.f + Pad * 0.30f);
			const float C2 = FMath::Max(3.f, 5.f + Pad * 0.15f);
			TArray<FVector2f> Loop;
			Loop.Reserve(9);
			Loop.Add(FVector2f(X0 + Ux * C1, YtL + Uy * C1));
			Loop.Add(FVector2f(X1 - Ux * C2, YtR - Uy * C2));
			Loop.Add(FVector2f(X1, YtR + C2));
			Loop.Add(FVector2f(X1, YbR - C1));
			Loop.Add(FVector2f(X1 - Ux * C1, YbR - Uy * C1));
			Loop.Add(FVector2f(X0 + Ux * C2, YbL + Uy * C2));
			Loop.Add(FVector2f(X0, YbL - C2));
			Loop.Add(FVector2f(X0, YtL + C1));
			Loop.Add(FVector2f(X0 + Ux * C1, YtL + Uy * C1));
			return Loop;
		};

		if (bActive)
		{
			// 1) 向卡框外侧扩散的 6 层全息青色光晕（在 Slot 安全留白内完全不被裁切）
			for (int32 Ring = 0; Ring < 6; ++Ring)
			{
				const float Expand = 1.2f + Ring * 1.4f;
				const float Thickness = 2.4f + Ring * 0.45f;
				FLinearColor Color = CyanBase;
				Color.A = 0.36f * FMath::Pow(1.f - float(Ring) / 6.f, 1.35f) * Brightness;
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
					AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(Expand),
					ESlateDrawEffect::None, Color, true, Thickness);
			}

			// 2) 内侧 3 层柔和辉光带（同样沿透视梯形内缩）
			for (int32 Ring = 0; Ring < 3; ++Ring)
			{
				const float Inset = 2.0f + Ring * 2.0f;
				FLinearColor Color = CyanBase;
				Color.A = 0.16f * (1.f - float(Ring) / 3.f) * Brightness;
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
					AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(-Inset),
					ESlateDrawEffect::None, Color, true, 1.4f);
			}

			// 3) 卡片核心冰青发光边框 + 四角高光折角线
			FLinearColor CoreCol = IceCore;
			CoreCol.A = 0.95f * Brightness;
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(0.f),
				ESlateDrawEffect::None, CoreCol, true, 2.0f);

			const FLinearColor BracketCol(0.88f, 0.99f, 1.f, Brightness);
			constexpr float Leg = 14.f;
			constexpr float C1 = 12.f;
			const float XL = 3.f;
			const float XR = Size.X - 3.f;
			const float TLTop = TopYAt(XL);
			const float BRBot = BotYAt(XR);
			TArray<FVector2f> TL = {
				FVector2f(XL, TLTop + C1 + Leg), FVector2f(XL, TLTop + C1),
				FVector2f(XL + Ux * C1, TLTop + Uy * C1),
				FVector2f(XL + Ux * C1 + Leg, TopYAt(XL + Ux * C1 + Leg)) };
			TArray<FVector2f> BR = {
				FVector2f(XR, BRBot - C1 - Leg), FVector2f(XR, BRBot - C1),
				FVector2f(XR - Ux * C1, BRBot - Uy * C1),
				FVector2f(XR - Ux * C1 - Leg, BotYAt(XR - Ux * C1 - Leg)) };
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), MoveTemp(TL), ESlateDrawEffect::None, BracketCol, true, 2.6f);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), MoveTemp(BR), ESlateDrawEffect::None, BracketCol, true, 2.6f);
			return LayerId + 2;
		}

		// Hover-only state: crisp cyan rim + soft 3-ring halo + delicate brackets
		for (int32 Ring = 0; Ring < 3; ++Ring)
		{
			const float Expand = 1.0f + Ring * 1.4f;
			const float Thickness = 1.8f + Ring * 0.4f;
			FLinearColor Color = CyanBase;
			Color.A = 0.22f * FMath::Pow(1.f - float(Ring) / 3.f, 1.25f) * Brightness;
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(Expand),
				ESlateDrawEffect::None, Color, true, Thickness);
		}
		for (int32 Ring = 0; Ring < 2; ++Ring)
		{
			const float Inset = 2.0f + Ring * 2.0f;
			FLinearColor Color = CyanBase;
			Color.A = 0.12f * (1.f - float(Ring) / 2.f) * Brightness;
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(-Inset),
				ESlateDrawEffect::None, Color, true, 1.2f);
		}
		FLinearColor HoverCore = Srgb(0.40f, 0.91f, 0.98f);
		HoverCore.A = 0.85f * Brightness;
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
			AllottedGeometry.ToPaintGeometry(), MakeChamferLoop(0.f),
			ESlateDrawEffect::None, HoverCore, true, 1.8f);

		const FLinearColor HoverBracket(0.75f, 0.96f, 1.f, 0.78f * Brightness);
		constexpr float Leg = 12.f;
		constexpr float C1 = 12.f;
		const float XL = 3.f;
		const float XR = Size.X - 3.f;
		const float TLTop = TopYAt(XL);
		const float BRBot = BotYAt(XR);
		TArray<FVector2f> TL = {
			FVector2f(XL, TLTop + C1 + Leg), FVector2f(XL, TLTop + C1),
			FVector2f(XL + Ux * C1, TLTop + Uy * C1),
			FVector2f(XL + Ux * C1 + Leg, TopYAt(XL + Ux * C1 + Leg)) };
		TArray<FVector2f> BR = {
			FVector2f(XR, BRBot - C1 - Leg), FVector2f(XR, BRBot - C1),
			FVector2f(XR - Ux * C1, BRBot - Uy * C1),
			FVector2f(XR - Ux * C1 - Leg, BotYAt(XR - Ux * C1 - Leg)) };
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), MoveTemp(TL), ESlateDrawEffect::None, HoverBracket, true, 2.0f);
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), MoveTemp(BR), ESlateDrawEffect::None, HoverBracket, true, 2.0f);
		return LayerId + 2;
	}

private:
	/** Seconds of one breath of the glow. */
	static constexpr float BreathPeriod = 1.8f;
	bool bActive = false;
	bool bHovered = false;
	float HoverAlpha = 0.f;
	float BreathAccum = 0.f;
	TWeakPtr<FTestPlatformHoloHost> Host;
};

// ---------------------------------------------------------------------- //
// SHoloSelectionFrame
//
// The cyan frame that marks the chosen item of a group: four thin edges
// rather than a filled box, because a fill would cover the label underneath
// it.
//
// It is drawn by the overlay, because the artwork cannot know which item is
// chosen. And it fades in and out, so a choice reads as a change rather than
// a jump cut. Its size is the slot's size, so the click underneath it lands
// exactly where it did before.
// ---------------------------------------------------------------------- //

class SHoloSelectionFrame : public SLeafWidget, public IHoloAnimated
{
public:
	SLATE_BEGIN_ARGS(SHoloSelectionFrame) {}
		/** The frame starts lit or dark. */
		SLATE_ARGUMENT(bool, Chosen)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		bChosen = InArgs._Chosen;
		Alpha = bChosen ? 1.f : 0.f;
		// HitTestInvisible: the frame marks the item, it must never eat the
		// click that selects it.
		SetVisibility(EVisibility::HitTestInvisible);
	}

	/** Lights the frame, or puts it out. */
	void SetChosen(bool bInChosen)
	{
		if (bChosen != bInChosen)
		{
			bChosen = bInChosen;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(1.f, 1.f);
	}

	/** The frame fades in and out instead of blinking. */
	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const float Target = bChosen ? 1.f : 0.f;
		const float Next = HoloFadeStep(Alpha, Target, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(Next, Alpha, 0.002f))
		{
			Alpha = Next;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		if (Alpha <= 0.001f)
		{
			return LayerId;
		}
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		FLinearColor Cyan(0.133f, 0.827f, 0.933f, Alpha);
		const float Thickness = 1.5f;
		auto Edge = [&](const FVector2f& Offset, const FVector2f& Dim)
		{
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(Dim, FSlateLayoutTransform(Offset)),
				White, ESlateDrawEffect::None, Cyan);
		};
		Edge(FVector2f(0.f, 0.f), FVector2f(Size.X, Thickness));
		Edge(FVector2f(0.f, Size.Y - Thickness), FVector2f(Size.X, Thickness));
		Edge(FVector2f(0.f, 0.f), FVector2f(Thickness, Size.Y));
		Edge(FVector2f(Size.X - Thickness, 0.f), FVector2f(Thickness, Size.Y));
		return LayerId + 1;
	}

private:
	bool bChosen = false;
	float Alpha = 0.f;
};

namespace
{
	/** Picks the highest 16:9 fullscreen resolution supported by the current monitor (<= desktop bounds). */
	FIntPoint PickBest16x9FullscreenResolution()
	{
		FIntPoint Desktop(1920, 1080);
		if (GEngine != nullptr)
		{
			if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
			{
				const FIntPoint D = Settings->GetDesktopResolution();
				if (D.X >= 640 && D.Y >= 360)
				{
					Desktop = D;
				}
			}
		}
		TArray<FIntPoint> Supported;
		UKismetSystemLibrary::GetSupportedFullscreenResolutions(Supported);
		constexpr double TargetAspect = 16.0 / 9.0;
		FIntPoint Best(0, 0);
		for (const FIntPoint& Res : Supported)
		{
			if (Res.X < 1280 || Res.Y < 720)
			{
				continue;
			}
			if (Res.X > Desktop.X || Res.Y > Desktop.Y)
			{
				continue;
			}
			const double Aspect = double(Res.X) / double(Res.Y);
			if (FMath::Abs(Aspect - TargetAspect) < 0.015)
			{
				if (Res.X > Best.X || (Res.X == Best.X && Res.Y > Best.Y))
				{
					Best = Res;
				}
			}
		}
		if (Best.X <= 0 || Best.Y <= 0)
		{
			Best = FIntPoint(1920, 1080);
			if (Desktop.X < Best.X || Desktop.Y < Best.Y)
			{
				const int32 WFromH = FMath::RoundToInt(double(Desktop.Y) * TargetAspect);
				if (WFromH <= Desktop.X && WFromH >= 1280)
				{
					Best = FIntPoint(WFromH, Desktop.Y);
				}
				else
				{
					const int32 HFromW = FMath::RoundToInt(double(Desktop.X) / TargetAspect);
					if (HFromW <= Desktop.Y && HFromW >= 720)
					{
						Best = FIntPoint(Desktop.X, HFromW);
					}
				}
			}
		}
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("fullscreen 16:9: desktop=%dx%d, candidates=%d, chosen=%dx%d"),
			Desktop.X, Desktop.Y, Supported.Num(), Best.X, Best.Y);
		return Best;
	}
}

/**
 * Lightweight 16:9 outer letterbox/pillarbox matte.
 * Draws nothing on true 16:9 viewports (e.g. 1600x900 windowed, 1920x1080 or 2560x1440
 * exclusive fullscreen). When a driver/PIE fallback leaves a non-16:9 viewport (e.g. 16:10),
 * masks ONLY the two outer strips black so 3D world never leaks above the top bar or below the dock.
 */
class SHoloAspectMatte : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SHoloAspectMatte) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&)
	{
		SetVisibility(EVisibility::HitTestInvisible);
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		if (Size.X < 2.f || Size.Y < 2.f)
		{
			return LayerId;
		}
		constexpr float TargetAspect = 16.f / 9.f;
		const float ViewAspect = Size.X / Size.Y;
		float FitW = Size.X;
		float FitH = Size.Y;
		if (ViewAspect > TargetAspect)
		{
			FitW = Size.Y * TargetAspect;
		}
		else
		{
			FitH = Size.X / TargetAspect;
		}
		const float OffX = (Size.X - FitW) * 0.5f;
		const float OffY = (Size.Y - FitH) * 0.5f;
		if (OffX <= 0.5f && OffY <= 0.5f)
		{
			return LayerId;
		}
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		if (OffY > 0.5f)
		{
			const float BarH = OffY + 1.f;
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(Size.X, BarH), FSlateLayoutTransform(FVector2f(0.f, 0.f))),
				White, ESlateDrawEffect::None, FLinearColor::Black);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(Size.X, BarH), FSlateLayoutTransform(FVector2f(0.f, Size.Y - BarH))),
				White, ESlateDrawEffect::None, FLinearColor::Black);
		}
		if (OffX > 0.5f)
		{
			const float BarW = OffX + 1.f;
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(BarW, Size.Y), FSlateLayoutTransform(FVector2f(0.f, 0.f))),
				White, ESlateDrawEffect::None, FLinearColor::Black);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(BarW, Size.Y), FSlateLayoutTransform(FVector2f(Size.X - BarW, 0.f))),
				White, ESlateDrawEffect::None, FLinearColor::Black);
		}
		return LayerId + 1;
	}
};

// ---------------------------------------------------------------------- //
// STestPlatformHoloShell
// ---------------------------------------------------------------------- //

class STestPlatformHoloShell : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(STestPlatformHoloShell) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
		SLATE_ARGUMENT(TSharedPtr<SWidget>, Cockpit)
		SLATE_ARGUMENT(TSharedPtr<SWidget>, RuntimeHud)
		SLATE_ARGUMENT(TSharedPtr<SWidget>, EvalReport)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		const TSharedRef<SWidget> CockpitWidget = InArgs._Cockpit.IsValid()
			? InArgs._Cockpit.ToSharedRef()
			: SNullWidget::NullWidget;
		const TSharedPtr<SWidget> RuntimeHudSlate = InArgs._RuntimeHud;
		const TSharedRef<SWidget> EvalReportSlate = InArgs._EvalReport.IsValid()
			? InArgs._EvalReport.ToSharedRef()
			: SNullWidget::NullWidget;

		const TWeakPtr<FTestPlatformHoloHost> HostWeak = Host;
		ChildSlot
		[
			SNew(SOverlay)
			// Layer 0: Full 1920x1080 holographic configuration cockpit — collapses cleanly
			// once the user enters the live CARLA world so the 3D simulation gets 100% of the screen.
			+ SOverlay::Slot()
			[
				SNew(SBox)
				.Visibility_Lambda([HostWeak]()
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					return (H.IsValid() && H->IsConfigCockpitHidden())
						? EVisibility::Collapsed
						: EVisibility::SelfHitTestInvisible;
				})
				[
					SNew(SScaleBox)
					.Stretch(EStretch::ScaleToFit)
					.StretchDirection(EStretchDirection::Both)
					[
						SNew(SBox)
						.WidthOverride(FTestPlatformHoloHost::DesignWidth)
						.HeightOverride(FTestPlatformHoloHost::DesignHeight)
						[
							SNew(SOverlay)
							+ SOverlay::Slot()
							[
								BuildBackdropBlur()
							]
							+ SOverlay::Slot()
							[
								CockpitWidget
							]
							+ SOverlay::Slot()
							[
								BuildOverlay()
							]
							+ SOverlay::Slot()
							[
								BuildVehicleBadgesLayer()
							]
							+ SOverlay::Slot()
							[
								BuildVehicleCustomizerLayer()
							]
						]
					]
				]
			]
			// Layer 0.5: Read-only shield + floating return banner when inspecting
			// current configuration during an active run (blocks all edits cleanly).
			+ SOverlay::Slot()
			.HAlign(HAlign_Fill)
			.VAlign(VAlign_Fill)
			[
				BuildReadOnlyConfigOverlay(HostWeak)
			]
			// Layer 1: Full-screen C++ + UMG Runtime HUD (WBP_CarlaRuntimeHud) wrapped
			// in the same 1920x1080 ScaleToFit SScaleBox as the Config Cockpit so
			// 1600x900 and non-1080p viewports never clip side drawers or overlap docks.
			+ SOverlay::Slot()
			.HAlign(HAlign_Fill)
			.VAlign(VAlign_Fill)
			[
				RuntimeHudSlate.IsValid()
					? StaticCastSharedRef<SWidget>(SNew(SBox)
						.Visibility_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							return (H.IsValid() && H->IsRuntimeHudVisible())
								? EVisibility::SelfHitTestInvisible
								: EVisibility::Collapsed;
						})
						[
							SNew(SScaleBox)
							.Stretch(EStretch::ScaleToFit)
							.StretchDirection(EStretchDirection::Both)
							[
								SNew(SBox)
								.WidthOverride(FTestPlatformHoloHost::DesignWidth)
								.HeightOverride(FTestPlatformHoloHost::DesignHeight)
								[
									RuntimeHudSlate.ToSharedRef()
								]
							]
						])
					: StaticCastSharedRef<SWidget>(SNew(SBox)
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Top)
						.Padding(FMargin(0.f, 12.f, 0.f, 0.f))
						[
							BuildRunHudPill(HostWeak)
						])
			]
			// Layer 2: Transparent Scheme B Evaluation Report locked to 16:9 canvas.
			// Outer background stays completely clear so the live 3D map & Panel 01 route show through.
			+ SOverlay::Slot()
			.HAlign(HAlign_Fill)
			.VAlign(VAlign_Fill)
			[
				SNew(SBox)
				.Visibility_Lambda([HostWeak]()
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					return (H.IsValid() && H->IsEvaluationReportVisible())
						? EVisibility::SelfHitTestInvisible
						: EVisibility::Collapsed;
				})
				[
					SNew(SScaleBox)
					.Stretch(EStretch::ScaleToFit)
					.StretchDirection(EStretchDirection::Both)
					[
						SNew(SBox)
						.WidthOverride(FTestPlatformHoloHost::DesignWidth)
						.HeightOverride(FTestPlatformHoloHost::DesignHeight)
						[
							EvalReportSlate
						]
					]
				]
			]
			// Safety outer matte: invisible on true 16:9 viewports; masks only the outer strips
			// pure black if a driver or PIE fallback stays non-16:9 (zero 3D leak above/below UI).
			+ SOverlay::Slot()
			.HAlign(HAlign_Fill)
			.VAlign(VAlign_Fill)
			[
				SNew(SHoloAspectMatte)
			]
		];
	}

	// The cockpit's own catcher (the free 3D band) takes the drag, the wheel
	// and the double click it wants. Everything that reaches the shell came
	// from a card, and a card must not steer the map: swallowing the event
	// here keeps it from bubbling into the game viewport, whose camera the
	// operator would otherwise steer by scrolling over the weather sliders.
	virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->CloseWeatherMenu();
			Pinned->CloseEgoPresetMenu();
		}
		return FReply::Handled();
	}
	virtual FReply OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		return FReply::Handled();
	}
	virtual FReply OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		return FReply::Handled();
	}
	virtual FReply OnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		return FReply::Handled();
	}
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
	{
		if (Event.GetKey() == EKeys::F11)
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				Pinned->OnToggleFullscreen16x9();
				return FReply::Handled();
			}
		}
		if (Event.GetKey() == EKeys::Escape)
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				if (Pinned->HandleEscapeKey())
				{
					return FReply::Handled();
				}
			}
		}
		else if (Event.GetKey() == EKeys::SpaceBar)
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				if (Pinned->IsRuntimeHudVisible() && !Pinned->IsRuntimeModalOpen())
				{
					Pinned->OnTogglePauseFromHud();
					return FReply::Handled();
				}
			}
		}
		else
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
			{
				if (Pinned->IsRuntimeHudVisible() && !Pinned->IsRuntimeModalOpen())
				{
					const FKey Key = Event.GetKey();
					int32 CamIdx = INDEX_NONE;
					if (Key == EKeys::One || Key == EKeys::NumPadOne) { CamIdx = 0; }
					else if (Key == EKeys::Two || Key == EKeys::NumPadTwo) { CamIdx = 1; }
					else if (Key == EKeys::Three || Key == EKeys::NumPadThree) { CamIdx = 2; }
					else if (Key == EKeys::Four || Key == EKeys::NumPadFour) { CamIdx = 3; }
					else if (Key == EKeys::Five || Key == EKeys::NumPadFive) { CamIdx = 4; }
					else if (Key == EKeys::Six || Key == EKeys::NumPadSix) { CamIdx = 5; }
					if (CamIdx != INDEX_NONE)
					{
						Pinned->OnSelectRuntimeCamera(CamIdx);
						return FReply::Handled();
					}
				}
			}
		}
		return FReply::Unhandled();
	}

private:
	TSharedRef<SWidget> BuildReadOnlyConfigOverlay(const TWeakPtr<FTestPlatformHoloHost>& HostWeak)
	{
		static const TSharedRef<FSlateBrush> BannerBg = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::FromSRGBColor(FColor(6, 17, 31, 240)), 6.f,
			FLinearColor::FromSRGBColor(FColor(245, 158, 11, 210)), 1.2f);
		static const FButtonStyle ReturnLiveBtnStyle = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(10, 68, 92, 235)), 4.f,
				FLinearColor::FromSRGBColor(FColor(34, 211, 238, 225)), 1.1f));
			S.SetHovered(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(16, 94, 124, 245)), 4.f,
				FLinearColor::FromSRGBColor(FColor(103, 232, 249, 255)), 1.1f));
			S.SetPressed(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(8, 52, 72, 245)), 4.f,
				FLinearColor::FromSRGBColor(FColor(34, 211, 238, 225)), 1.1f));
			return S;
		}();

		return SNew(SOverlay)
			.Visibility_Lambda([HostWeak]()
			{
				const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
				return (H.IsValid() && H->IsConfigReadOnlyView())
					? EVisibility::SelfHitTestInvisible
					: EVisibility::Collapsed;
			})
			// Transparent full-screen hit-blocker: makes every control on the
			// underlying config cockpit strictly read-only without dimming visuals.
			+ SOverlay::Slot()
			.HAlign(HAlign_Fill)
			.VAlign(VAlign_Fill)
			[
				SNew(SBorder)
				.Visibility(EVisibility::Visible)
				.BorderImage(FCoreStyle::Get().GetBrush("NoBrush"))
				.Padding(FMargin(0.f))
			]
			// Floating top-center banner: tells operator this is read-only + 1-click return
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Top)
			.Padding(FMargin(0.f, 92.f, 0.f, 0.f))
			[
				SNew(SBorder)
				.BorderImage(&BannerBg.Get())
				.Padding(FMargin(16.f, 7.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 14.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("只读查看当前配置 · 仿真运行中（参数已锁定，按 Esc 或点击返回）")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 11.f))
						.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(251, 191, 36, 255)))
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&ReturnLiveBtnStyle)
						.ContentPadding(FMargin(14.f, 4.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->OnResumeRunView();
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("返回运行画面")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.5f))
							.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(240, 252, 255, 255)))
						]
					]
				]
			];
	}
	TSharedRef<SWidget> BuildRunHudPill(const TWeakPtr<FTestPlatformHoloHost>& HostWeak)
	{
		static const TSharedRef<FSlateBrush> PillBg = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::FromSRGBColor(FColor(5, 14, 28, 224)), 14.f,
			FLinearColor::FromSRGBColor(FColor(34, 211, 238, 175)), 1.1f);
		static const TSharedRef<FSlateBrush> DotBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::FromSRGBColor(FColor(52, 211, 153, 255)), 4.f,
			FLinearColor::FromSRGBColor(FColor(167, 243, 208, 255)), 0.8f);
		static const FButtonStyle ReturnBtnStyle = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(12, 34, 58, 220)), 4.f,
				FLinearColor::FromSRGBColor(FColor(34, 211, 238, 140)), 1.f));
			S.SetHovered(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(18, 54, 88, 240)), 4.f,
				FLinearColor::FromSRGBColor(FColor(56, 232, 255, 220)), 1.f));
			S.SetPressed(FSlateRoundedBoxBrush(
				FLinearColor::FromSRGBColor(FColor(8, 28, 48, 245)), 4.f,
				FLinearColor::FromSRGBColor(FColor(34, 211, 238, 220)), 1.f));
			return S;
		}();
		static const FButtonStyle StopBtnStyle = []()
		{
			// Unified Dark Amber stop semantic matching CARLA-HOLO-STYLE-GUIDE.md (#301E08 + #F59E0B)
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(HoloHex(48, 30, 8, 0.94f), 4.f, HoloHex(245, 158, 11, 0.95f), 1.2f));
			S.SetHovered(FSlateRoundedBoxBrush(HoloHex(72, 44, 10, 0.96f), 4.f, HoloHex(251, 191, 36, 1.0f), 1.4f));
			S.SetPressed(FSlateRoundedBoxBrush(HoloHex(38, 24, 6, 0.98f), 4.f, HoloHex(245, 158, 11, 0.90f), 1.2f));
			return S;
		}();

		return SNew(SBox)
			.Visibility_Lambda([HostWeak]()
			{
				const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
				return (H.IsValid() && H->IsConfigCockpitHidden())
					? EVisibility::SelfHitTestInvisible
					: EVisibility::Collapsed;
			})
			[
				SNew(SBorder)
				.BorderImage(&PillBg.Get())
				.Padding(FMargin(14.f, 6.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						SNew(SBox)
						.WidthOverride(8.f)
						.HeightOverride(8.f)
						[
							SNew(SImage)
							.Image(&DotBrush.Get())
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 14.f, 0.f))
					[
						SNew(STextBlock)
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.f))
						.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(224, 246, 255, 255)))
						.Text_Lambda([HostWeak]() -> FText
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								return FText::FromString(H->GetRunHudStatusLine());
							}
							return FText::FromString(TEXT("运行中"));
						})
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						SNew(SButton)
						.ButtonStyle(&ReturnBtnStyle)
						.ContentPadding(FMargin(10.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->OnReturnToConfigFromRun();
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("返回配置")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.5f))
							.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(210, 242, 255, 255)))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&StopBtnStyle)
						.ContentPadding(FMargin(10.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->OnStopRunFromHud();
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("停止运行")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 9.5f))
							.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(255, 224, 224, 255)))
						]
					]
				]
			];
	}

	TSharedRef<SWidget> BuildBackdropBlur()
	{
		TSharedRef<SCanvas> BlurCanvas = SNew(SCanvas)
			.Visibility(EVisibility::SelfHitTestInvisible);
		auto AddBlur = [&BlurCanvas](float X, float Y, float W, float H)
		{
			BlurCanvas->AddSlot()
				.Position(FVector2D(X, Y))
				.Size(FVector2D(W, H))
				[
					SNew(SBackgroundBlur)
					.Visibility(EVisibility::SelfHitTestInvisible)
					.Padding(FMargin(0.f))
					.BlurStrength(10.0f)
					.BlurRadius(10)
				];
		};
		// 性能优化版单层磨砂：BlurRadius=10 + Downsample=2（比无上限 Radius=48 快约 5 倍），
		// 且省略顶栏暗色带（72% Scrim 已足够压暗），仅保留左/右/下 3 块绕开中央主视口。
		AddBlur(0.f, 728.f, 1920.f, 352.f);
		AddBlur(0.f, 86.f, 428.f, 642.f);
		AddBlur(1440.f, 86.f, 480.f, 642.f);
		return BlurCanvas;
	}

	TSharedRef<SWidget> BuildOverlay()
	{
		TSharedRef<SCanvas> Canvas = SNew(SCanvas);
		const TWeakPtr<FTestPlatformHoloHost> HostWeak = Host;

		// The cyan frame that marks a chosen chip. Four thin edges rather than
		// a filled box: a fill would cover the label underneath it. The brush
		// is a process level static, because the border only keeps a raw
		// pointer to it.
		static const TSharedRef<FSlateBrush> CyanBrush = []
		{
			TSharedRef<FSlateBrush> Brush = MakeShared<FSlateBrush>(
				*FCoreStyle::Get().GetBrush("WhiteBrush"));
			Brush->TintColor = FSlateColor(FLinearColor(0.133f, 0.827f, 0.933f, 1.f));
			return Brush;
		}();

		auto AddHotspot = [&Canvas, HostWeak](const FHoloRect& Rect,
			TFunction<void(FTestPlatformHoloHost&)> Action,
			float AngleDeg = 0.f)
		{
			TSharedRef<SButton> Btn = SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(0.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, Action]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Action(*Pinned);
					}
					return FReply::Handled();
				})
				[
					SNullWidget::NullWidget
				];
			if (!FMath::IsNearlyZero(AngleDeg))
			{
				Btn->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
				Btn->SetRenderTransform(FSlateRenderTransform(FQuat2D(FMath::DegreesToRadians(AngleDeg))));
			}
			Canvas->AddSlot()
				.Position(FVector2D(Rect.X, Rect.Y))
				.Size(FVector2D(Rect.W, Rect.H))
				[
					Btn
				];
		};

		// ---- header ---------------------------------------------------------
		AddHotspot(HoloGeo::HeaderReload,
			[](FTestPlatformHoloHost& H) { H.ToggleGlobalPresetPanel(); },
			HoloGeo::HeaderButtonAngle);
		{
			const FHoloRect EnterRect = HoloGeo::HeaderEnterWorld;
			TSharedRef<SButton> EnterBtn = SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(0.f))
				.IsEnabled_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> P = HostWeak.Pin();
					return P.IsValid() && !P->IsEnterWorldBusy();
				})
				.Cursor_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> P = HostWeak.Pin();
					return (P.IsValid() && P->IsEnterWorldBusy()) ? EMouseCursor::Default : EMouseCursor::Hand;
				})
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> P = HostWeak.Pin())
					{
						P->OnEnterWorld();
					}
					return FReply::Handled();
				})
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.Padding(0.f)
					.BorderBackgroundColor_Lambda([HostWeak]()
					{
						TSharedPtr<FTestPlatformHoloHost> P = HostWeak.Pin();
						return (P.IsValid() && P->IsEnterWorldBusy())
							? FLinearColor(0.01f, 0.04f, 0.08f, 0.56f)
							: FLinearColor::Transparent;
					})
					[
						SNullWidget::NullWidget
					]
				];
			if (!FMath::IsNearlyZero(HoloGeo::HeaderButtonAngle))
			{
				EnterBtn->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
				EnterBtn->SetRenderTransform(FSlateRenderTransform(FQuat2D(FMath::DegreesToRadians(HoloGeo::HeaderButtonAngle))));
			}
			Canvas->AddSlot()
				.Position(FVector2D(EnterRect.X, EnterRect.Y))
				.Size(FVector2D(EnterRect.W, EnterRect.H))
				[
					EnterBtn
				];
		}

		// ---- the three header tabs --------------------------------------------
		// The page that exists and two reserved ones. The underline under the
		// tab in force is drawn here, because the artwork cannot know which
		// tab is in force. A reserved tab is a hotspot as well: it answers
		// with a note in the status line instead of switching.
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
			{
				const FSlateRenderTransform TabRot(FQuat2D(FMath::DegreesToRadians(HoloGeo::HeaderTabAngle)));
				const bool bTiltTabs = !FMath::IsNearlyZero(HoloGeo::HeaderTabAngle);
				for (int32 i = 0; i < 3; ++i)
				{
					const FHoloRect Rect = HoloGeo::HoloTab[i];
					const FHoloRect Box = HoloGeo::HoloTabFrame[i];
					const FHoloRect Under = HoloGeo::HoloTabUnderline[i];

					// The tab's own box: a wash and four 1px edges, inset 2px inside the
					// click rect so two neighbours leave a 4px gap and each one keeps four
					// sides of its own. Tilted symmetrically with the left header wing.
					TSharedRef<SHoloTabArt> Art = SNew(SHoloTabArt)
						.Host(HostWeak)
						.Index(i);
					if (bTiltTabs)
					{
						Art->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
						Art->SetRenderTransform(TabRot);
					}
					Canvas->AddSlot()
						.Position(FVector2D(Box.X, Box.Y))
						.Size(FVector2D(Box.W, Box.H))
						[
							Art
						];
					Pinned->SetTabArt(i, Art);

					// The active bottom accent bar is now painted directly inside
					// SHoloTabArt with MakeLines(bAntialias=true) so the +5 deg
					// tilted bar has zero stair-step aliasing (no SBorder quad).
					(void)Under;

					// The click rect keeps its geometry; the button is built here instead
					// of through AddHotspot because a tab also has to tell the host when
					// the pointer comes and goes.
					TSharedRef<SButton> TabBtn = SNew(SButton)
						.ButtonStyle(&HoloTabButtonStyle())
						.ContentPadding(FMargin(0.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak, i]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Host = HostWeak.Pin())
							{
								Host->OnSelectTab(i);
							}
							return FReply::Handled();
						})
						.OnHovered_Lambda([HostWeak, i]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Host = HostWeak.Pin())
							{
								Host->OnHoverTab(i);
							}
						})
						.OnUnhovered_Lambda([HostWeak, i]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Host = HostWeak.Pin())
							{
								Host->OnUnhoverTab(i);
							}
						})
						[
							SNullWidget::NullWidget
						];
					if (bTiltTabs)
					{
						TabBtn->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
						TabBtn->SetRenderTransform(TabRot);
					}
					Canvas->AddSlot()
						.Position(FVector2D(Rect.X, Rect.Y))
						.Size(FVector2D(Rect.W, Rect.H))
						[
							TabBtn
						];
				}
			}
		}

		// ---- map cards ------------------------------------------------------
		// The list is live Slate: a scroll box of cards, each with the level's
		// own screenshot. The artwork only draws the panel behind them, so the
		// old card hotspots are gone.
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
		{
			Pinned->BuildMapCardList(*Canvas);
		}

		// ---- route chips (viewport, first row) -------------------------------
		// The four chips share one deep background now, so the chosen one is
		// marked with a cyan frame that lives in this overlay: the artwork
		// cannot draw it, because which chip is chosen changes at runtime.
		// Exactly one frame is visible at a time, so the four options stay
		// exclusive. The frame is four thin edges rather than a filled box,
		// because a fill would cover the label underneath it.
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
			{
				for (int32 i = 0; i < 4; ++i)
				{
					const FHoloRect Rect = HoloGeo::RouteChips[i];
					TSharedRef<SHoloSelectionFrame> FrameWidget = SNew(SHoloSelectionFrame);
					Canvas->AddSlot()
						.Position(FVector2D(Rect.X, Rect.Y))
						.Size(FVector2D(Rect.W, Rect.H))
						[
							FrameWidget
						];
					Pinned->SetRouteChipFrame(i, FrameWidget);
				}
			}
		}
		for (int32 i = 0; i < 4; ++i)
		{
			AddHotspot(HoloGeo::RouteChips[i],
				[i](FTestPlatformHoloHost& H) { H.OnSelectRoutePreset(i); });
		}

		// ---- the renderer chip -----------------------------------------------
		// The renderer chip names the renderer that is in force, and the two
		// renderers are exclusive, so it carries the same chosen mark as a
		// selected route chip: a cyan frame plus a cyan bold label.
		{
			const FHoloRect Rect = HoloGeo::RouteRenderer;
			Canvas->AddSlot()
				.Position(FVector2D(Rect.X, Rect.Y))
				.Size(FVector2D(Rect.W, Rect.H))
				[
					SNew(SHoloSelectionFrame).Chosen(true)
				];
		}

		// ---- route switches (viewport, second row) ---------------------------
		// Only the route hint and the renderer chip are on this row now: the
		// racing width's value chip and the two width-mode chips are gone from
		// the artwork, so they have no hotspots either. Their console actions
		// (TestPlatform.HoloAction CycleRacingWidth / SetRacingWidthMode) and
		// the native panel's own chips still work.
		AddHotspot(HoloGeo::RouteHint,
			[](FTestPlatformHoloHost& H) { H.OnToggleRouteHint(); });
		AddHotspot(HoloGeo::RouteRenderer,
			[](FTestPlatformHoloHost& H) { H.OnCycleRouteRenderer(); });

		// ---- vehicle slots ---------------------------------------------------
		// The artwork no longer draws a "3D SLOT" pill: each slot shows the
		// vehicle itself, so the slot is a widget that paints the turntable
		// sheet, shows the mark that says which vehicle is in force, and
		// takes the click that selects it. The amber badge above the slot is
		// a widget of its own -- a badge is a box with a word in it.
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
		{
			for (int32 i = 0; i < 8; ++i)
			{
				const FHoloRect Rect = HoloGeo::VehicleSlots[i];
				const FHoloRect Picture = HoloGeo::HoloVehicleImage[i];
				TSharedRef<SHoloVehicleSlot> Slot = SNew(SHoloVehicleSlot)
					.Host(HostWeak)
					.Index(i)
					.PictureHeight(Picture.H);
				Canvas->AddSlot()
					.Position(FVector2D(Rect.X, Rect.Y))
					.Size(FVector2D(Rect.W, Rect.H))
					[
						Slot
					];
				Pinned->SetVehicleSlot(i, Slot);
			}
			Pinned->LoadVehicleAssets();

			// Frameless glowing dual-chevron ring rotation arrows (32x56 hit area, 35% idle -> 95% hover)
			auto AddRingArrow = [&Canvas, HostWeak, Pinned](float X, float Y, bool bLeft, int32 Delta)
			{
				TSharedRef<SButton> ButtonRef = SNew(SButton)
					.ButtonStyle(&HoloTabButtonStyle())
					.ContentPadding(FMargin(0.f))
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.Cursor(EMouseCursor::Hand)
					.OnClicked_Lambda([HostWeak, Delta]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> P = HostWeak.Pin())
						{
							P->RotateVehicleRing(Delta);
						}
						return FReply::Handled();
					});
				TWeakPtr<SButton> BtnWeak = ButtonRef;
				TSharedRef<SHoloSideArrow> ArrowFinal = SNew(SHoloSideArrow)
					.bLeft(bLeft)
					.IsHovered_Lambda([BtnWeak]() { TSharedPtr<SButton> B = BtnWeak.Pin(); return B.IsValid() && B->IsHovered(); });
				ButtonRef->SetContent(ArrowFinal);
				Pinned->RegisterAnimated(ArrowFinal);
				Canvas->AddSlot()
					.Position(FVector2D(X, Y))
					.Size(FVector2D(32.f, 56.f))
					[
						ButtonRef
					];
				Pinned->SetVehicleRingArrow(bLeft ? 0 : 1, ButtonRef);
			};
			AddRingArrow(398.f, 723.f, true, -1);
			AddRingArrow(1438.f, 723.f, false, 1);

		}

		// ---- weather ---------------------------------------------------------
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
		{
			Pinned->BuildWeatherControls(*Canvas);
		}
		for (int32 i = 0; i < 8; ++i)
		{
			const FHoloRect Rect = WeatherSliderRect(i);
			TSharedRef<SHoloSlider> Slider = SNew(SHoloSlider)
				.Host(HostWeak)
				.Index(i);
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
			{
				Pinned->RegisterAnimated(AsAnimated(Slider));
			}
			Canvas->AddSlot()
				.Position(FVector2D(Rect.X, Rect.Y))
				.Size(FVector2D(Rect.W, Rect.H))
				[
					Slider
				];
		}

		// ---- algorithm -------------------------------------------------------
		for (int32 i = 0; i < 2; ++i)
		{
			AddHotspot(HoloGeo::AlgoRows[i],
				[i](FTestPlatformHoloHost& H) { H.OnSelectAlgorithm(i); });
		}
		for (int32 i = 0; i < 3; ++i)
		{
			AddHotspot(HoloGeo::BehaviorSeg[i],
				[i](FTestPlatformHoloHost& H) { H.OnSelectBehavior(i); });
		}
		// The two numeric rows have no control drawn for them; the value text is
		// the whole affordance, so it is the hotspot and it cycles the schema step.
		AddHotspot(HoloGeo::NumberTargetSpeed,
			[](FTestPlatformHoloHost& H) { H.OnCycleNumberParam(TEXT("target_speed_kmh")); });
		AddHotspot(HoloGeo::NumberSampling,
			[](FTestPlatformHoloHost& H) { H.OnCycleNumberParam(TEXT("sampling_resolution")); });
		AddHotspot(HoloGeo::BoolTrafficLights,
			[](FTestPlatformHoloHost& H) { H.OnToggleBoolParam(TEXT("ignore_traffic_lights")); });
		AddHotspot(HoloGeo::BoolStopSigns,
			[](FTestPlatformHoloHost& H) { H.OnToggleBoolParam(TEXT("ignore_stop_signs")); });
		AddHotspot(HoloGeo::BoolVehicles,
			[](FTestPlatformHoloHost& H) { H.OnToggleBoolParam(TEXT("ignore_vehicles")); });

		// ---- background traffic ----------------------------------------------
		for (int32 i = 0; i < 4; ++i)
		{
			AddHotspot(HoloGeo::TrafficSeg[i],
				[i](FTestPlatformHoloHost& H) { H.OnSelectTraffic(i); });
		}

		// ---- the free 3D band -------------------------------------------------
		Canvas->AddSlot()
			.Position(FVector2D(HoloGeo::FreeView.X, HoloGeo::FreeView.Y))
			.Size(FVector2D(HoloGeo::FreeView.W, HoloGeo::FreeView.H))
			[
				SNew(SHoloViewportCatcher)
				.Host(HostWeak)
			];

		// ---- status line -----------------------------------------------------
		// There is no free strip in the artwork for a status line, so it sits on
		// the top of the 3D band: the one place a message can appear without
		// covering a control. It carries the panel's own status text, and the
		// backend gate's verdict while the catalog is not there.
		Canvas->AddSlot()
			.Position(FVector2D(HoloGeo::StatusLine.X, HoloGeo::StatusLine.Y))
			.Size(FVector2D(HoloGeo::StatusLine.W, HoloGeo::StatusLine.H))
			[
				SNew(STextBlock)
				.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 14.5f))
				.ShadowOffset(FVector2D(0.f, 1.5f))
				.ShadowColorAndOpacity(FLinearColor(0.008f, 0.031f, 0.071f, 0.85f))
				.Visibility(EVisibility::SelfHitTestInvisible)
				.Text_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						return FText::FromString(Pinned->GetStatusLine());
					}
					return FText::GetEmpty();
				})
				.ColorAndOpacity_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						return FSlateColor(Pinned->IsStatusWarning()
							? FLinearColor(0.98f, 0.75f, 0.14f, 1.f)
							: FLinearColor(0.56f, 0.70f, 0.80f, 1.f));
					}
					return FSlateColor(FLinearColor::White);
				})
			];

		if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
		{
			Pinned->BuildWeatherPopup(*Canvas);
		}

		return Canvas;
	}

	/** Dedicated SOverlay layer strictly above SHoloVehicleSlot so the clickable 「自定义」 buttons always win hit-testing. */
	TSharedRef<SWidget> BuildVehicleBadgesLayer()
	{
		TSharedRef<SCanvas> BadgeCanvas = SNew(SCanvas)
			.Visibility(EVisibility::SelfHitTestInvisible);
		const TWeakPtr<FTestPlatformHoloHost> HostWeak = Host;
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
		{
			auto BadgeHex = [](uint8 R, uint8 G, uint8 B, float A) -> FLinearColor
			{
				FLinearColor C = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
				C.A = A;
				return C;
			};
			static const TSharedRef<FSlateBrush> CustomBtnFill = MakeShared<FSlateRoundedBoxBrush>(
				BadgeHex(44, 27, 7, 0.94f), 2.5f,
				BadgeHex(251, 191, 36, 0.96f), 1.2f);
			static const TSharedRef<FSlateBrush> CustomBtnHover = MakeShared<FSlateRoundedBoxBrush>(
				BadgeHex(10, 56, 78, 0.96f), 2.5f,
				BadgeHex(56, 232, 255, 1.0f), 1.35f);
			static const FButtonStyle CustomBtnStyle = []()
			{
				FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
				S.SetNormal(*CustomBtnFill);
				S.SetHovered(*CustomBtnHover);
				S.SetPressed(*CustomBtnHover);
				S.SetNormalPadding(FMargin(0.f));
				S.SetPressedPadding(FMargin(0.f));
				return S;
			}();
			for (int32 i = 0; i < 8; ++i)
			{
				const HoloGeo::FHoloRect Badge = HoloGeo::HoloVehicleBadge[i];
				TSharedRef<SWidget> BadgeWidget = SNew(SButton)
					.ButtonStyle(&CustomBtnStyle)
					.ContentPadding(FMargin(4.f, 0.5f))
					.Cursor(EMouseCursor::Hand)
					.ToolTipText(FText::FromString(TEXT("点击进入主车深度自定义（涂装 / 灯光 / 车门 / 动力底盘）")))
					.OnClicked_Lambda([HostWeak]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->EnterVehicleCustomizer();
						}
						return FReply::Handled();
					})
					[
						SNew(SBox)
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("自定义")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.f))
							.Justification(ETextJustify::Center)
							.ColorAndOpacity(FLinearColor(0.996f, 0.945f, 0.80f, 1.f))
						]
					];
				BadgeWidget->SetVisibility(EVisibility::Collapsed);
				const float BtnW = FMath::Max(Badge.W, 74.f);
				const float BtnH = 20.f;
				const float BtnX = Badge.X + (Badge.W - BtnW) * 0.5f;
				const float BtnY = Badge.Y - (BtnH - Badge.H) * 0.5f - 1.f;
				BadgeCanvas->AddSlot()
					.Position(FVector2D(BtnX, BtnY))
					.Size(FVector2D(BtnW, BtnH))
					[
						BadgeWidget
					];
				Pinned->SetVehicleBadge(i, BadgeWidget);
			}
		}
		return BadgeCanvas;
	}

	/** Topmost SOverlay layer for the vehicle customizer workbench (guaranteed above all 02/03 widgets). */
	TSharedRef<SWidget> BuildVehicleCustomizerLayer()
	{
		TSharedRef<SCanvas> CustomCanvas = SNew(SCanvas)
			.Visibility(EVisibility::SelfHitTestInvisible);
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->BuildVehicleCustomizer(*CustomCanvas);
			Pinned->BuildGlobalPresetPanel(*CustomCanvas);
		}
		return CustomCanvas;
	}

	TWeakPtr<FTestPlatformHoloHost> Host;
};

// ---------------------------------------------------------------------- //
// FTestPlatformHoloHost
// ---------------------------------------------------------------------- //

FTestPlatformHoloHost::FTestPlatformHoloHost() = default;

FTestPlatformHoloHost::~FTestPlatformHoloHost() = default;

void FTestPlatformHoloHost::AttachPanel(TSharedPtr<STestPlatformUI> InPanel)
{
	Panel = InPanel;
}

TSharedRef<SWidget> FTestPlatformHoloHost::EnsureShell()
{
	if (!Shell.IsValid())
	{
		BuildWidget();
		BuildRuntimeHudWidget();
		TSharedPtr<SWidget> Cockpit;
		if (HoloWidget.IsValid())
		{
			Cockpit = HoloWidget->TakeWidget();
		}
		TSharedPtr<SWidget> RuntimeHud;
		if (RuntimeHudWidget.IsValid())
		{
			RuntimeHud = RuntimeHudWidget->TakeWidget();
		}
		TWeakPtr<FTestPlatformHoloHost> WeakSelf = SharedThis(this);
		EvalReportView = SNew(SEvaluationReportView)
			.OnReturnConfig_Lambda([WeakSelf]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
				{
					Self->CloseEvaluationReportAndReturnConfig();
				}
			})
			.OnRerun_Lambda([WeakSelf]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
				{
					Self->OnRerunFromEvaluationReport();
				}
			})
			.OnExportReport_Lambda([WeakSelf]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
				{
					Self->OnExportEvaluationReport();
				}
			})
			.OnToggleFullscreen_Lambda([WeakSelf]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
				{
					Self->OnToggleFullscreen16x9();
				}
			});
		SAssignNew(Shell, STestPlatformHoloShell)
			.Host(SharedThis(this))
			.Cockpit(Cockpit)
			.RuntimeHud(RuntimeHud)
			.EvalReport(EvalReportView);
	}
	return Shell.ToSharedRef();
}

void FTestPlatformHoloHost::Tick(float DeltaSeconds)
{
	// The cockpit's animation clock. It advances even when the panel is gone,
	// so a cockpit that comes back does not restart every breath at zero.
	HoloClockSeconds += DeltaSeconds;
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	// The panel is never painted, so its own active timer never runs (SWidget
	// executes active timers from Paint). Drive it here, at the cadence the timer
	// used, so /health polling, catalog adoption, the pending-load deadline and
	// the freeze witness all behave exactly as they do on screen.
	const double Now = FPlatformTime::Seconds();
	if (Now - LastPanelRefreshAt >= PanelRefreshSeconds)
	{
		LastPanelRefreshAt = Now;
		P->TickRefresh(Now, DeltaSeconds);
	}
	// Restore saved per-vehicle custom config as soon as the default vehicle
	// blueprint is known (before or right as preview attaches) so reopening UE
	// remembers every vehicle's paint, lights, and physics automatically.
	if (!bInitialVehicleConfigRestored && !P->Config.EgoBlueprint.IsEmpty())
	{
		LoadEgoCustomProfiles();
		bInitialVehicleConfigRestored = true;
		RestoreVehicleConfigForCurrentBlueprint();
		if (P->Session.State == TEXT("preview") && !P->SessionId.IsEmpty())
		{
			P->Api->SetEgo(P->SessionId, P->Config, nullptr);
		}
	}
	// The cockpit offers two renderers -- the racing line and the debug lines --
	// so the backend has to be one of them while the cockpit is up: a chip that
	// named a third one would be a lie about what is painted. The backend's own
	// default is the geometric band, which this cockpit does not offer, so it is
	// pulled back to the racing line here. Rate limited, so a backend that is
	// offline does not turn this into a request per frame.
	if (P->Api.IsValid())
	{
		const FString Current = P->RendererValue;
		if (Current != TEXT("racing") && Now - LastRendererPulledAt >= 1.0)
		{
			LastRendererPulledAt = Now;
			P->RendererValue = TEXT("racing");
			P->Api->SetRouteRenderer(P->RendererValue, nullptr);
			UE_LOG(LogTestPlatformHolo, Log,
				TEXT("cockpit: renderer '%s' normalized to 'racing'"), *Current);
		}
	}
	// The panel is headless, so its catcher never measures the free 3D area
	// and the backend never learns where the operator can see: it then frames
	// the overview for the whole road network, and a route inside a 2 km map
	// is a speck in it. The cockpit knows its own free band (it is a constant
	// of the design), so it reports that band instead -- and it reports it
	// again whenever the viewport size changes, because the backend's fit is a
	// pixel computation. A slow heartbeat covers the rest: the backend can
	// come up after the first report, and a report that failed is never
	// retried by the module.
	// Sync Shell hit-testing when entering/leaving the live CARLA world:
	// while driving (config cockpit hidden), Shell must be SelfHitTestInvisible
	// so mouse/camera input reaches the 3D viewport unobstructed.
	const bool bHiddenNow = IsConfigCockpitHidden();
	if (bHiddenNow != bLastConfigCockpitHidden)
	{
		bLastConfigCockpitHidden = bHiddenNow;
		if (Shell.IsValid() && Shell->GetVisibility() != EVisibility::Collapsed)
		{
			Shell->SetVisibility(bHiddenNow ? EVisibility::SelfHitTestInvisible : EVisibility::Visible);
		}
		if (!bHiddenNow)
		{
			// Returned from run -> force immediate FreeViewRect re-report for overview framing.
			LastViewRectReportAt = 0.0;
		}
	}
	RefreshRuntimeHud(Now);
	if (P->OnViewRectChanged && !bHiddenNow)
	{
		FIntPoint ViewportSize = FIntPoint::ZeroValue;
		if (GEngine != nullptr && GEngine->GameViewport != nullptr
			&& GEngine->GameViewport->Viewport != nullptr)
		{
			ViewportSize = GEngine->GameViewport->Viewport->GetSizeXY();
		}
		// The heartbeat is 30 s, not 2 s: a backend that still re-frames on
		// every report (one that has not been restarted since the "only a
		// changed rect re-frames" fix) would otherwise throw away a view the
		// operator panned by hand, every few seconds. On a current backend the
		// heartbeat costs one POST and changes nothing.
		const bool bSizeChanged = ViewportSize != LastReportedViewportSize;
		if (ViewportSize.X > 0 && ViewportSize.Y > 0
			&& (bSizeChanged || Now - LastViewRectReportAt >= 30.0))
		{
			LastReportedViewportSize = ViewportSize;
			LastViewRectReportAt = Now;
			const FVector4 Band = FreeViewRectForViewport(ViewportSize);
			P->OnViewRectChanged(Band, FVector2D(ViewportSize.X, ViewportSize.Y));
			UE_LOG(LogTestPlatformHolo, Log,
				TEXT("cockpit: reported the free 3D band (%.3f,%.3f,%.3f,%.3f) in %dx%d px"),
				Band.X, Band.Y, Band.Z, Band.W, ViewportSize.X, ViewportSize.Y);
		}
	}
	// The turntable of the slot under the pointer turns while the pointer
	// rests on it: a car that turns when you look at it is the difference
	// between a picture of a vehicle and a vehicle.
	if (HoveredVehicleSlot != INDEX_NONE)
	{
		VehicleFrameIndex += DeltaSeconds * VehicleFramesPerSecond / float(VehicleFrameCount);
		if (VehicleFrameIndex >= 1.f)
		{
			VehicleFrameIndex -= FMath::FloorToFloat(VehicleFrameIndex);
		}
		if (VehicleSlots[HoveredVehicleSlot].IsValid())
		{
			VehicleSlots[HoveredVehicleSlot]->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}
	if (bVehicleCustomizeMode)
	{
		const bool bLive3D = IsLiveVehicleInspectAvailable();
		if (VehicleOfflineShowcase.IsValid())
		{
			VehicleOfflineShowcase->SetVisibility(bLive3D ? EVisibility::Collapsed : EVisibility::HitTestInvisible);
		}
		if (!bLive3D)
		{
			// Smooth front-3/4 showcase sweep (frames 2..14) when idle, or full 360° when dragged
			const float Sweep = 0.5f + 0.5f * FMath::Sin(float(HoloClockSeconds) * 0.65f);
			const float BaseFrac = FMath::IsNearlyZero(OfflineShowcaseFrame, 1e-4f)
				? (2.f + Sweep * 12.f) / float(VehicleFrameCount)
				: OfflineShowcaseFrame;
			const int32 FrameIdx = FMath::Clamp(FMath::FloorToInt(BaseFrac * VehicleFrameCount), 0, VehicleFrameCount - 1);
			const float U0 = float(FrameIdx) / float(VehicleFrameCount);
			const float U1 = float(FrameIdx + 1) / float(VehicleFrameCount);
			OfflineShowcaseBrush.SetUVRegion(FBox2D(FVector2D(U0, 0.0), FVector2D(U1, 1.0)));
			if (OfflineShowcaseImage.IsValid())
			{
				OfflineShowcaseImage->Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
	}
	if (bHiddenNow)
	{
		// Skip refreshing/animating the hidden config cockpit during live driving.
		return;
	}
	RefreshTexts();
	// The animations run after the refresh: the refresh says what is selected,
	// the animations move the marks towards it. Everything here paints and
	// transforms -- nothing here changes a layout, so no hotspot can drift
	// away from the control it belongs to.
	AnimateMapCardScales(DeltaSeconds);
	AnimateOverlays(DeltaSeconds);
	// What the marks are actually doing. The cockpit is pictures, so the log
	// is the only way to tell that a mark moves instead of being painted once
	// and left there. While something is still moving the line is written ten
	// times a second, so a fade is visible step by step; otherwise it is a
	// once-a-second heartbeat.
	{
		const int32 Flight = AnimationInFlight();
		const double Interval = Flight != 0 ? 0.1 : 1.0;
		if (Now - LastAnimationLogAt >= Interval)
		{
			LastAnimationLogAt = Now;
			float Badge = 0.f;
			for (int32 i = 0; i < UE_ARRAY_COUNT(VehicleBadges); ++i)
			{
				if (IsVehicleSelected(i))
				{
					Badge = VehicleBadgeOpacity[i];
					break;
				}
			}
			float Wash = 0.f;
			if (HoveredVehicleSlot != INDEX_NONE
				&& VehicleSlots[HoveredVehicleSlot].IsValid())
			{
				Wash = VehicleSlots[HoveredVehicleSlot]->CurrentWash();
			}
			FString Scales;
			for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardScale); ++i)
			{
				if (i == 0)
				{
					Scales += FString::Printf(TEXT("%.3f"), MapCardScale[i]);
				}
				else
				{
					Scales += FString::Printf(TEXT("/%.3f"), MapCardScale[i]);
				}
			}
			UE_LOG(LogTestPlatformHolo, Log,
				TEXT("cockpit: anim t=%.2f breath=%.3f scale=%s target=%.2f underline=%.2f badge=%.2f wash=%.3f flight=%d"),
				HoloClockSeconds, HoloBreath(1.8f),
				*Scales,
				MapCardScaleTarget[0], TabUnderlineOpacity[ActiveTab], Badge, Wash, Flight);
		}
	}
}

TSharedPtr<SWidget> FTestPlatformHoloHost::BuiltShell() const
{
	// Read-only on purpose; see the declaration in the header.
	return Shell;
}

void FTestPlatformHoloHost::Detach()
{
	Panel.Reset();
	TextBlocks.Reset();
	TextCache.Reset();
	EmphasisCache.Reset();
	VisibilityCache.Reset();
	HoloWidget.Reset();
	RuntimeHudWidget.Reset();
	EvalReportView.Reset();
	bEvalReportOpen = false;
	bWasInRunMode = false;
	RuntimeCameraMode = 0;
	LastFetchedEventCount = INDEX_NONE;
	LastEventSessionId.Reset();
	Shell.Reset();
	VehicleCustomizeOverlay.Reset();
	VehicleInspectTopBar.Reset();
	VehicleOfflineShowcase.Reset();
	VehicleRingArrows[0].Reset();
	VehicleRingArrows[1].Reset();
	VehicleCustomizeBodyHost.Reset();
	VehicleCustomizeTitleText.Reset();
	OfflineShowcaseImage.Reset();
	for (TSharedPtr<SButton>& B : VehicleCustomizeTabBtns)
	{
		B.Reset();
	}
	for (TSharedPtr<SWidget>& Ind : VehicleCustomizeTabIndicators)
	{
		Ind.Reset();
	}
	VehicleCustomBgTex.Reset();
	VehicleInspectBarTex.Reset();
	bVehicleCustomizeMode = false;
	// The overlay widgets die with the shell, so they must not stay in the
	// animation list: the next shell registers its own.
	AnimatedOverlays.Reset();
}

FVector4 FTestPlatformHoloHost::FreeViewRect()
{
	// The band of the viewport region that no chip, legend or status line covers.
	constexpr HoloGeo::FHoloRect Band = HoloGeo::FreeView;
	return FVector4(Band.X / DesignWidth, Band.Y / DesignHeight,
		Band.W / DesignWidth, Band.H / DesignHeight);
}

FVector4 FTestPlatformHoloHost::FreeViewRectForViewport(const FIntPoint& ViewportSize)
{
	const FVector4 Base = FreeViewRect();
	if (ViewportSize.X <= 0 || ViewportSize.Y <= 0)
	{
		return Base;
	}
	const double Vw = double(ViewportSize.X);
	const double Vh = double(ViewportSize.Y);
	const double DesignAspect = double(DesignWidth) / double(DesignHeight);
	const double ViewAspect = Vw / Vh;
	if (FMath::Abs(ViewAspect - DesignAspect) < 0.005)
	{
		return Base;
	}
	double FitW = Vw;
	double FitH = Vh;
	if (ViewAspect > DesignAspect)
	{
		FitW = Vh * DesignAspect;
	}
	else
	{
		FitH = Vw / DesignAspect;
	}
	const double OffX = (Vw - FitW) * 0.5;
	const double OffY = (Vh - FitH) * 0.5;
	return FVector4(
		static_cast<float>((OffX + double(Base.X) * FitW) / Vw),
		static_cast<float>((OffY + double(Base.Y) * FitH) / Vh),
		static_cast<float>((double(Base.Z) * FitW) / Vw),
		static_cast<float>((double(Base.W) * FitH) / Vh));
}

void FTestPlatformHoloHost::BuildWidget()
{
	if (HoloWidget.IsValid())
	{
		return;
	}
	UClass* WidgetClass = LoadClass<UUserWidget>(nullptr,
		TEXT("/Game/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit.WBP_CarlaHoloCockpit_C"));
	if (WidgetClass == nullptr)
	{
		UE_LOG(LogTestPlatformHolo, Warning,
			TEXT("cockpit: WBP_CarlaHoloCockpit not found; the shell stays empty"));
		return;
	}
	// The game instance, not the world: a load_world destroys the world, and a
	// widget owned by it would die with the map the cockpit is meant to outlive.
	UGameInstance* GameInstance = nullptr;
	if (GEngine != nullptr)
	{
		if (UGameViewportClient* ViewportClient = GEngine->GameViewport)
		{
			GameInstance = ViewportClient->GetGameInstance();
		}
		if (GameInstance == nullptr)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				UWorld* World = Context.World();
				if (World != nullptr && World->IsGameWorld())
				{
					GameInstance = World->GetGameInstance();
					if (GameInstance != nullptr)
					{
						break;
					}
				}
			}
		}
	}
	if (GameInstance == nullptr)
	{
		UE_LOG(LogTestPlatformHolo, Warning,
			TEXT("cockpit: no game instance yet; the shell stays empty"));
		return;
	}
	UUserWidget* Widget = CreateWidget<UUserWidget>(GameInstance, WidgetClass);
	if (Widget == nullptr)
	{
		UE_LOG(LogTestPlatformHolo, Warning, TEXT("cockpit: could not create the widget"));
		return;
	}
	HoloWidget.Reset(Widget);
	CacheTextBlocks();

	// The left column is a live map list now (see BuildMapCardList): the
	// artwork's old search box caption and card captions would sit under it.
	// The 01 number (T009) and its Chinese title (T010) stay visible -- every
	// block in this cockpit is a numbered card, and the map column is no
	// exception. Only the English line under them (T011) and the captions
	// (T012..T029) go away.
	for (int32 Index = 11; Index <= 29; ++Index)
	{
		SetVisible(Index, false);
	}
	// Weather header old "恢复默认", param note, and 5 vertical preset labels are
	// replaced by Slate dropdown + custom name input + confirm controls.
	for (int32 Index = 66; Index <= 72; ++Index)
	{
		SetVisible(Index, false);
	}

	// The viewport's English title band is gone (the operator's call),
	// but the registration is not: T030 carries the region's name now
	// ("地图预览口", see gen_textures.py), so this block is visible again.
	// It stays where it is -- the 140 text blocks are an index contract.
	//
	// The header's wordmark is gone too, but its three text blocks (T000..
	// T002) did not disappear with it: they carry the three header tabs now
	// (see Text::Tab0), because a new registration would have to be
	// appended and the contract may not be stretched.
}

void FTestPlatformHoloHost::CacheTextBlocks()
{
	TextBlocks.Reset();
	TextCache.Reset();
	EmphasisCache.Reset();
	VisibilityCache.Reset();
	if (!HoloWidget.IsValid() || HoloWidget->WidgetTree == nullptr)
	{
		return;
	}
	int32 Found = 0;
	for (int32 Index = 0; Index < 140; ++Index)
	{
		// The WBP names its blocks T000..T139, one per layout.json entry, so the
		// widget for entry Index is T<Index>. Looking for T<Index + 1> found 139 of
		// 140 and wrote every live string into the block to its right.
		const FName Name(*FString::Printf(TEXT("T%03d"), Index));
		if (UTextBlock* Block = HoloWidget->WidgetTree->FindWidget<UTextBlock>(Name))
		{
			TextBlocks.Add(Index, Block);
			++Found;
		}
	}
	UE_LOG(LogTestPlatformHolo, Log,
		TEXT("cockpit: cached %d of 140 text blocks"), Found);
	for (int32 i = 0; i < 8; ++i)
	{
		if (UTextBlock* Block = FindText(Text::VehicleName0 + i * 2))
		{
			Block->SetRenderTransformPivot(FVector2D(0.5, 0.5));
			Block->SetRenderTransformAngle(HoloGeo::VehicleLabelAngles[i]);
		}
	}
	for (int32 i = 0; i < 3; ++i)
	{
		if (UTextBlock* Block = FindText(Text::Tab0 + i))
		{
			Block->SetRenderTransformPivot(FVector2D(0.5, 0.5));
			Block->SetRenderTransformAngle(HoloGeo::HeaderTabAngle);
		}
	}
	for (int32 Idx : { Text::HeaderReload, Text::HeaderEnterWorld })
	{
		if (UTextBlock* Block = FindText(Idx))
		{
			Block->SetRenderTransformPivot(FVector2D(0.5, 0.5));
			Block->SetRenderTransformAngle(HoloGeo::HeaderButtonAngle);
			if (Idx == Text::HeaderEnterWorld)
			{
				FSlateFontInfo Font = Block->GetFont();
				Font.TypefaceFontName = FName("Bold");
				Font.Size = FMath::Max(Font.Size, 13.f);
				Font.OutlineSettings.OutlineSize = 1;
				Font.OutlineSettings.OutlineColor = FLinearColor(0.008f, 0.035f, 0.08f, 0.90f);
				Block->SetFont(Font);
				Block->SetShadowOffset(FVector2D(0.f, 1.5f));
				Block->SetShadowColorAndOpacity(FLinearColor(0.005f, 0.02f, 0.05f, 0.95f));
			}
		}
	}
}

UTextBlock* FTestPlatformHoloHost::FindText(int32 Index) const
{
	if (const TWeakObjectPtr<UTextBlock>* Found = TextBlocks.Find(Index))
	{
		return Found->Get();
	}
	return nullptr;
}

void FTestPlatformHoloHost::SetText(int32 Index, const FString& Text)
{
	if (const FString* Cached = TextCache.Find(Index))
	{
		if (*Cached == Text)
		{
			return;
		}
	}
	UTextBlock* Block = FindText(Index);
	if (Block == nullptr)
	{
		return;
	}
	Block->SetText(FText::FromString(Text));
	TextCache.Add(Index, Text);
}

void FTestPlatformHoloHost::SetEmphasis(int32 Index, EEmphasis Emphasis)
{
	const int32 Code = static_cast<int32>(Emphasis);
	if (const int32* Cached = EmphasisCache.Find(Index))
	{
		if (*Cached == Code)
		{
			return;
		}
	}
	UTextBlock* Block = FindText(Index);
	if (Block == nullptr)
	{
		return;
	}
	EmphasisCache.Add(Index, Code);
	// The active state of a chip is baked into the region texture, so the only
	// feedback a click can give without re-baking the art is the label itself.
	FSlateFontInfo Font = Block->GetFont();
	FLinearColor Color;
	switch (Emphasis)
	{
	case EEmphasis::Active:
		Font.TypefaceFontName = FName("Bold");
		Color = FLinearColor::White;
		break;
	case EEmphasis::Chosen:
		// The chosen route chip sits on a deep background, so a bright cyan
		// bold label reads at a glance and cannot be confused with the
		// regular white labels of the other three chips.
		Font.TypefaceFontName = FName("Bold");
		Color = FLinearColor(0.133f, 0.827f, 0.933f, 1.f);
		break;
	case EEmphasis::ActiveRegular:
		Font.TypefaceFontName = FName("Regular");
		Color = FLinearColor::White;
		break;
	case EEmphasis::Teal:
		Font.TypefaceFontName = FName("Regular");
		Color = FLinearColor(0.176f, 0.831f, 0.749f, 1.f);
		break;
	case EEmphasis::Muted:
		// Lifted a little: the chips carry a deep background now, and the
		// old muted grey was too close to it to read.
		Font.TypefaceFontName = FName("Regular");
		Color = FLinearColor(0.451f, 0.573f, 0.686f, 1.f);
		break;
	case EEmphasis::Warn:
		// Amber: the state an operator must not scroll past.
		Font.TypefaceFontName = FName("Regular");
		Color = FLinearColor(0.961f, 0.620f, 0.043f, 1.f);
		break;
	case EEmphasis::TabIdle:
		// A header tab that is neither in force nor hovered — bright enough
		// to read clearly over the deep frosted-glass tab body.
		Font.TypefaceFontName = FName("Regular");
		Color = Srgb(0.761f, 0.863f, 0.941f);   // #C2DCF0
		break;
	case EEmphasis::TabHover:
		// A header tab under the pointer.
		Font.TypefaceFontName = FName("Bold");
		Color = Srgb(0.925f, 0.973f, 1.0f);     // #ECF8FF
		break;
	case EEmphasis::Idle:
	default:
		Font.TypefaceFontName = FName("Regular");
		Color = FLinearColor(0.561f, 0.698f, 0.800f, 1.f);
		break;
	}
	Block->SetFont(Font);
	Block->SetColorAndOpacity(FSlateColor(Color));
}

void FTestPlatformHoloHost::SetVisible(int32 Index, bool bVisible)
{
	if (const bool* Cached = VisibilityCache.Find(Index))
	{
		if (*Cached == bVisible)
		{
			return;
		}
	}
	UTextBlock* Block = FindText(Index);
	if (Block == nullptr)
	{
		return;
	}
	VisibilityCache.Add(Index, bVisible);
	// UWidget takes the UMG mirror of EVisibility, not Slate's own enum.
	Block->SetVisibility(bVisible
		? ESlateVisibility::SelfHitTestInvisible
		: ESlateVisibility::Collapsed);
}

const FWeatherParam* FTestPlatformHoloHost::FindWeatherParam(const TCHAR* Key) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid())
	{
		return nullptr;
	}
	for (const FWeatherParam& Param : P->Api->WeatherCustom().Params)
	{
		if (Param.Key == Key)
		{
			return &Param;
		}
	}
	return nullptr;
}

const FAlgoParam* FTestPlatformHoloHost::FindAlgoParam(const FString& Key) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid())
	{
		return nullptr;
	}
	const FAlgoInfo* Algo = P->Api->SelectedAlgorithm(P->Config.AlgoId);
	if (Algo == nullptr)
	{
		return nullptr;
	}
	for (const FAlgoParam& Param : Algo->Params)
	{
		if (Param.Key == Key)
		{
			return &Param;
		}
	}
	return nullptr;
}

float FTestPlatformHoloHost::ResolvedNumber(const FAlgoParam& Param) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	return P.IsValid() ? P->ResolvedParam(Param).Number : Param.NumberDefault;
}

bool FTestPlatformHoloHost::ResolvedBool(const FAlgoParam& Param) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	return P.IsValid() ? P->ResolvedParam(Param).bBool : Param.bBoolDefault;
}

FString FTestPlatformHoloHost::ResolvedString(const FAlgoParam& Param) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	return P.IsValid() ? P->ResolvedParam(Param).StringValue : Param.StringDefault;
}

FString FTestPlatformHoloHost::RendererLabel(const FString& Renderer) const
{
	// Two renderers, two names. The backend's third one -- the geometric band --
	// is not offered by this cockpit, and Tick switches the backend to the
	// racing line when it reports one, so the chip never names a renderer the
	// cockpit does not have.
	if (Renderer == TEXT("debug"))
	{
		return TEXT("渲染：线条");
	}
	return TEXT("渲染：赛车线");
}

FString FTestPlatformHoloHost::VehicleName(const FString& VehicleId) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (P.IsValid() && P->Api.IsValid())
	{
		for (const FVehicleInfo& Vehicle : P->Api->Vehicles())
		{
			if (Vehicle.Id == VehicleId)
			{
				return Vehicle.Name;
			}
		}
	}
	return VehicleId.IsEmpty() ? FString(TEXT("—")) : VehicleId;
}

FString FTestPlatformHoloHost::WeatherName(const FString& WeatherId) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return WeatherId;
	}
	if (WeatherId == P->CustomWeatherId())
	{
		return P->CustomWeatherName();
	}
	if (P->Api.IsValid())
	{
		for (const FWeatherInfo& Weather : P->Api->Weather())
		{
			if (Weather.Id == WeatherId)
			{
				return Weather.Name;
			}
		}
	}
	return WeatherId.IsEmpty() ? FString(TEXT("—")) : WeatherId;
}

// ---------------------------------------------------------------------- //
// the map list
//
// The cards are Slate widgets in the cockpit's overlay canvas, not pictures:
// each one shows the level's own screenshot, and the selected one is the one
// whose frame is bright. The canvas slot is the panel's inner area, so the
// list sits exactly where the old cards were.
// ---------------------------------------------------------------------- //
// The map cards' brushes.
//
// A brush's ResourceObject is a TObjectPtr but not a GC reference: nothing
// reports it to the collector, so a texture held only by a brush gets
// collected and the next paint of that brush asserts on a freed object. The
// strong pointers in MapCardTextures are what keep the six textures alive.
// ---------------------------------------------------------------------- //
void FTestPlatformHoloHost::SetMapCardBrush(FSlateBrush& Brush,
	TStrongObjectPtr<UTexture2D>& KeepAlive, const TCHAR* ObjectPath,
	const FVector2D& DrawSize)
{
	UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, ObjectPath);
	if (Texture == nullptr)
	{
		UE_LOG(LogTestPlatformHolo, Warning,
			TEXT("map list: texture not found: %s"), ObjectPath);
		return;
	}
	KeepAlive.Reset(Texture);
	Brush.SetResourceObject(Texture);
	Brush.DrawAs = ESlateBrushDrawType::Image;
	Brush.ImageSize = DrawSize;
}

void FTestPlatformHoloHost::LoadMapCardAssets()
{
	if (bMapCardAssetsLoaded)
	{
		return;
	}
	bMapCardAssetsLoaded = true;
	SetMapCardBrush(MapCardFrameIdle, MapCardTextures[0],
		TEXT("/Game/TestPlatform/UI/Holo/Cards/T_MapCardIdle.T_MapCardIdle"),
		FVector2D(MapList::CardW, MapList::CardH));
	SetMapCardBrush(MapCardFrameActive, MapCardTextures[1],
		TEXT("/Game/TestPlatform/UI/Holo/Cards/T_MapCardActive.T_MapCardActive"),
		FVector2D(MapList::CardW, MapList::CardH));
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
	{
		const FString Path = FString::Printf(
			TEXT("/Game/TestPlatform/UI/Holo/Shots/T_Map_%s.T_Map_%s"), MapCardIds[i], MapCardIds[i]);
		SetMapCardBrush(MapCardShotBrush[i], MapCardTextures[2 + i], *Path,
			FVector2D(MapList::CardW, MapList::CardH));
	}
}

// ---------------------------------------------------------------------- //
void FTestPlatformHoloHost::BuildMapCardList(SCanvas& Canvas)
{
	LoadMapCardAssets();

	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
	{
		const FString MapId(MapCardIds[i]);
		const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

		static const TSharedRef<FSlateBrush> ActiveBadgeBrush = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(10, 71, 102, 0.88f), 4.f, HoloHex(71, 230, 252, 0.96f), 1.2f);
		static const TSharedRef<FSlateBrush> ActiveDotBrush = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(140, 247, 255, 1.f), 3.f, HoloHex(34, 211, 238, 0.80f), 0.6f);
		static const TSharedRef<FSlateBrush> AccentActiveBrush = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(71, 235, 255, 0.98f), 2.f, HoloHex(191, 250, 255, 0.65f), 0.6f);
		static const TSharedRef<FSlateBrush> AccentIdleBrush = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(34, 211, 238, 0.28f), 2.f, FLinearColor::Transparent, 0.f);
		// Exact shear slope of the irregular card bottom edge: atan(-20 / 652) ≈ -1.757 deg
		const FSlateRenderTransform CardSlopeRot(FQuat2D(FMath::Atan2(-20.f, 652.f)));

		TSharedRef<SImage> Frame = SNew(SImage).Image(&MapCardFrameIdle);
		TSharedRef<SImage> Shot = SNew(SImage).Image(&MapCardShotBrush[i]);
		TSharedRef<STextBlock> Name = SNew(STextBlock)
			.Text(FText::FromString(MapId))
			.Font(MakeHoloFont(EHoloFontRole::Display, FName("Bold"), 15.5f, true))
			.ShadowOffset(FVector2D(0.f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.008f, 0.031f, 0.071f, 0.92f))
			.ColorAndOpacity(FLinearColor(0.86f, 0.95f, 1.0f, 1.f));
		TSharedRef<STextBlock> Subtitle = SNew(STextBlock)
			.Text(FText::FromString(MapCardDesc[i]))
			.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.5f))
			.ShadowOffset(FVector2D(0.f, 1.f))
			.ShadowColorAndOpacity(FLinearColor(0.008f, 0.031f, 0.071f, 0.90f))
			.ColorAndOpacity(FLinearColor(0.56f, 0.85f, 0.96f, 0.85f));
		TSharedRef<SVerticalBox> TitleStack = SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				Name
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 1.f, 0.f, 0.f))
			[
				Subtitle
			];
		TitleStack->SetRenderTransformPivot(FVector2D(0.f, 1.f));
		TitleStack->SetRenderTransform(CardSlopeRot);

		TSharedRef<SBorder> AccentBar = SNew(SBorder)
			.BorderImage(&AccentIdleBrush.Get())
			.Padding(0.f);
		AccentBar->SetRenderTransformPivot(FVector2D(1.f, 0.5f));
		AccentBar->SetRenderTransform(CardSlopeRot);

		TSharedRef<SWidget> Badge = SNew(SBorder)
			.Padding(FMargin(8.f, 2.5f))
			.BorderImage(&ActiveBadgeBrush.Get())
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(0.f, 0.f, 5.f, 0.f))
				[
					SNew(SBox)
					.WidthOverride(6.f)
					.HeightOverride(6.f)
					[
						SNew(SBorder)
						.BorderImage(&ActiveDotBrush.Get())
						.Padding(0.f)
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("ACTIVE")))
					.Font(MakeHoloFont(EHoloFontRole::Display, FName("Bold"), 10.f))
					.ColorAndOpacity(FLinearColor(0.92f, 0.99f, 1.f, 1.f))
				]
			];
		Badge->SetRenderTransformPivot(FVector2D(1.f, 0.f));
		Badge->SetRenderTransform(CardSlopeRot);

		MapCardFrames[i] = Frame;
		MapCardShots[i] = Shot;
		MapCardNames[i] = Name;
		MapCardSubtitles[i] = Subtitle;
		MapCardAccents[i] = AccentBar;
		MapCardBadges[i] = Badge;
		Badge->SetVisibility(EVisibility::Collapsed);

		TSharedRef<SHoloCardGlow> Glow = SNew(SHoloCardGlow)
			.Host(SharedThis(this));
		Glow->SetVisibility(EVisibility::Collapsed);
		MapCardGlows[i] = Glow;
		RegisterAnimated(AsAnimated(Glow));

		// 卡片本体放进 CardBody 并在槽内留出 (10, 10) 上左外边距：选中态仅缩放 CardBody，
		// 外发光晕与放大体量都在 Slot 安全区域内展开，不会被 ScrollBox 裁掉也不会顶撞下张卡。
		TSharedRef<SBox> CardBody = SNew(SBox)
			.WidthOverride(MapList::CardW)
			.HeightOverride(MapList::CardH)
			[
				SNew(SButton)
				.ButtonStyle(&HoloTabButtonStyle())
				.ContentPadding(FMargin(0.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, MapId]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Pinned->OnSelectMap(MapId);
					}
					return FReply::Handled();
				})
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						Frame
					]
					+ SOverlay::Slot()
					[
						Shot
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Left)
					.VAlign(VAlign_Bottom)
					.Padding(FMargin(MapList::NameX, 0.f, 0.f, 10.f))
					[
						TitleStack
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Right)
					.VAlign(VAlign_Bottom)
					.Padding(FMargin(0.f, 0.f, 22.f, 21.f))
					[
						SNew(SBox)
						.WidthOverride(38.f)
						.HeightOverride(3.5f)
						[
							AccentBar
						]
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Right)
					.VAlign(VAlign_Top)
					.Padding(FMargin(0.f, 11.f, 16.f, 0.f))
					[
						Badge
					]
					+ SOverlay::Slot()
					[
						Glow
					]
				]
			];
		TSharedRef<SBox> Slot = SNew(SBox)
			.WidthOverride(MapList::SlotW)
			.HeightOverride(MapList::SlotH)
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(FMargin(10.f, 10.f, 0.f, 0.f))
			[
				CardBody
			];
		MapCardBodies[i] = CardBody;

		List->AddSlot()
			.HAlign(HAlign_Left)
			.Padding(FMargin(0.f,
				i == 0 ? 0.f : MapList::CardGap * 0.5f,
				0.f,
				i == UE_ARRAY_COUNT(MapCardIds) - 1 ? 0.f : MapList::CardGap * 0.5f))
			[
				Slot
			];
	}

	Canvas.AddSlot()
		.Position(FVector2D(MapList::ListX, MapList::ListY))
		.Size(FVector2D(MapList::ListW, MapList::ListH))
		[
			SAssignNew(MapScrollBox, SScrollBox)
			.Orientation(Orient_Vertical)
			// UE 5.8 drives the scroll bar with a plain visibility plus an
			// "always visible" switch; false means it appears only when the
			// list is longer than the panel.
			.ScrollBarVisibility(EVisibility::Visible)
			.ScrollBarAlwaysVisible(false)
			.ScrollBarStyle(&HoloMapScrollBarStyle())
			.ScrollBarThickness(FVector2f(6.f, 6.f))
			.ScrollBarPadding(FMargin(2.f, 8.f, 1.f, 8.f))
			+ SScrollBox::Slot()
			[
				List
			]
		];

	// Drag-scroll layer above the cards (stops before the scrollbar on the
	// right so the bar itself stays draggable). A press without movement
	// selects the card under the pointer.
	Canvas.AddSlot()
		.Position(FVector2D(MapList::ListX, MapList::ListY))
		.Size(FVector2D(MapList::ListW - 26.f, MapList::ListH))
		[
			SNew(SHoloMapDragCatcher).Host(SharedThis(this))
		];
}

float FTestPlatformHoloHost::GetMapListScrollOffset() const
{
	return MapScrollBox.IsValid() ? MapScrollBox->GetScrollOffset() : 0.f;
}

void FTestPlatformHoloHost::SetMapListScrollOffset(float Offset)
{
	if (!MapScrollBox.IsValid())
	{
		return;
	}
	const float End = FMath::Max(0.f, MapScrollBox->GetScrollOffsetOfEnd());
	MapScrollBox->SetScrollOffset(FMath::Clamp(Offset, 0.f, End));
}

void FTestPlatformHoloHost::OnMapListClickAt(const FVector2D& ScreenPosition)
{
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
	{
		if (MapCardBodies[i].IsValid()
			&& MapCardBodies[i]->GetCachedGeometry().IsUnderLocation(ScreenPosition))
		{
			OnSelectMap(FString(MapCardIds[i]));
			return;
		}
	}
}

void FTestPlatformHoloHost::OnMapListHoverAt(const FVector2D& ScreenPosition)
{
	LastMapHoverScreenPos = ScreenPosition;
	int32 Found = INDEX_NONE;
	if (!MapScrollBox.IsValid()
		|| MapScrollBox->GetCachedGeometry().IsUnderLocation(ScreenPosition))
	{
		for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
		{
			if (MapCardBodies[i].IsValid()
				&& MapCardBodies[i]->GetCachedGeometry().IsUnderLocation(ScreenPosition))
			{
				Found = i;
				break;
			}
		}
	}
	if (Found != HoveredMapCard)
	{
		HoveredMapCard = Found;
		UpdateMapCards();
	}
}

void FTestPlatformHoloHost::ClearMapListHover()
{
	MapHoverRefreshFrames = 0;
	if (HoveredMapCard != INDEX_NONE)
	{
		HoveredMapCard = INDEX_NONE;
		UpdateMapCards();
	}
}

void FTestPlatformHoloHost::RequestMapListHoverRefresh(const FVector2D& ScreenPosition)
{
	LastMapHoverScreenPos = ScreenPosition;
	MapHoverRefreshFrames = 2;
}

void FTestPlatformHoloHost::SetRouteChipFrame(int32 Index, TSharedPtr<SHoloSelectionFrame> Frame)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(RouteChipFrames))
	{
		RouteChipFrames[Index] = Frame;
	}
	if (Frame.IsValid())
	{
		RegisterAnimated(AsAnimated(Frame));
	}
}

void FTestPlatformHoloHost::UpdateRouteChipFrames(int32 ChosenIndex)
{
	for (int32 i = 0; i < UE_ARRAY_COUNT(RouteChipFrames); ++i)
	{
		if (!RouteChipFrames[i].IsValid())
		{
			continue;
		}
		// The frame fades in and out. It is never hit-testable: it marks the
		// chip and must not eat the click that selects it.
		RouteChipFrames[i]->SetChosen(i == ChosenIndex);
	}
}

int32 FTestPlatformHoloHost::AddSelectionFrame(int32 Group, int32 Index, TSharedRef<SHoloSelectionFrame> Widget)
{
	FSelectionFrame Frame;
	Frame.Group = Group;
	Frame.Index = Index;
	Frame.Widget = Widget;
	// A frame starts dark: the group shows one of them at a time, and until
	// the first refresh says which one, none of them may be lit.
	Widget->SetChosen(false);
	RegisterAnimated(AsAnimated(Widget));
	SelectionFrames.Add(Frame);
	return SelectionFrames.Num() - 1;
}

void FTestPlatformHoloHost::UpdateSelectionFrame(int32 Group, int32 Index)
{
	// One frame per group is visible: a group is exclusive by construction,
	// whatever the artwork baked into it.
	for (const FSelectionFrame& Frame : SelectionFrames)
	{
		if (!Frame.Widget.IsValid())
		{
			continue;
		}
		// The frame fades in and out. It is never hit-testable: it marks the
		// item and must not eat the click that selects it.
		Frame.Widget->SetChosen(Frame.Group == Group && Frame.Index == Index);
	}
}

void FTestPlatformHoloHost::OnHoverVehicle(int32 Slot)
{
	if (HoveredVehicleSlot != Slot)
	{
		VehicleFrameIndex = 0.f;
	}
	HoveredVehicleSlot = Slot;
}

void FTestPlatformHoloHost::OnUnhoverVehicle(int32 Slot)
{
	if (HoveredVehicleSlot == Slot)
	{
		HoveredVehicleSlot = INDEX_NONE;
		VehicleFrameIndex = 0.f;
	}
}

float FTestPlatformHoloHost::VehicleFrame() const
{
	return VehicleFrameIndex;
}

bool FTestPlatformHoloHost::IsVehicleHovered(int32 Slot) const
{
	return HoveredVehicleSlot == Slot;
}

int32 FTestPlatformHoloHost::MappedVehicleIndex(int32 Slot) const
{
	const int32 Count = VehicleCatalog.Num() > 0 ? VehicleCatalog.Num() : 8;
	return (((Slot + VehicleRingOffset) % Count) + Count) % Count;
}

void FTestPlatformHoloHost::RebuildVehicleCatalog()
{
	struct FStaticVehicle { const TCHAR* Id; const TCHAR* Name; int32 TexIndex; };
	static const FStaticVehicle StaticVehicles[] = {
		{ TEXT("vehicle.tesla.model3"), TEXT("Tesla Model 3"), 0 },
		{ TEXT("vehicle.lincoln.mkz"), TEXT("Lincoln MKZ"), 1 },
		{ TEXT("vehicle.ue4.audi.tt"), TEXT("Audi TT"), 2 },
		{ TEXT("vehicle.ue4.mercedes.ccc"), TEXT("Mercedes Coupé"), 3 },
		{ TEXT("vehicle.nissan.patrol"), TEXT("Nissan Patrol"), 4 },
		{ TEXT("vehicle.dodge.charger"), TEXT("Dodge Charger"), 5 },
		{ TEXT("vehicle.mini.cooper"), TEXT("MINI Cooper"), 6 },
		{ TEXT("vehicle.kia.niro"), TEXT("Kia Niro"), 7 },
		{ TEXT("vehicle.fuso.mitsubishi"), TEXT("Fuso Mitsubishi"), 8 },
		{ TEXT("vehicle.taxi.ford"), TEXT("Ford Taxi"), 9 },
		{ TEXT("vehicle.ue4.ford.mustang"), TEXT("Ford Mustang"), 10 },
		{ TEXT("vehicle.ue4.chevrolet.impala"), TEXT("Chevrolet Impala"), 11 },
		{ TEXT("vehicle.ue4.ford.crown"), TEXT("Ford Crown Victoria"), 12 },
		{ TEXT("vehicle.sprinter.mercedes"), TEXT("Mercedes Sprinter"), 13 },
		{ TEXT("vehicle.ambulance.ford"), TEXT("Ford Ambulance"), 14 },
		{ TEXT("vehicle.dodgecop.charger"), TEXT("Dodge Charger 警车"), 15 },
		{ TEXT("vehicle.carlacola.actors"), TEXT("Carla Cola 卡车"), 16 },
		{ TEXT("vehicle.firetruck.actors"), TEXT("消防车"), 17 },
	};
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	const bool bHaveApi = P.IsValid() && P->Api.IsValid() && P->Api->Vehicles().Num() > 0;
	auto ApiHasId = [&P, bHaveApi](const FString& Id)
	{
		if (!bHaveApi)
		{
			return true;
		}
		return P->Api->Vehicles().ContainsByPredicate(
			[&Id](const FVehicleInfo& Vehicle) { return Vehicle.Id == Id; });
	};

	TArray<FVehicleCatalogEntry> NewCatalog;
	for (const FStaticVehicle& Entry : StaticVehicles)
	{
		const FString Id(Entry.Id);
		if (ApiHasId(Id))
		{
			FVehicleCatalogEntry Item;
			Item.Id = Id;
			Item.Name = Entry.Name;
			Item.TexIndex = Entry.TexIndex;
			NewCatalog.Add(MoveTemp(Item));
		}
	}
	// The catalogue is the eighteen turntable vehicles: live blueprint
	// libraries also list two-wheelers this cockpit has no sheets for.
	// Keeping the list to the known four-wheelers means every slot that
	// rotates into view has a real car render instead of a wireframe.
	if (NewCatalog.Num() == 0)
	{
		for (const FStaticVehicle& Entry : StaticVehicles)
		{
			FVehicleCatalogEntry Item;
			Item.Id = Entry.Id;
			Item.Name = Entry.Name;
			Item.TexIndex = Entry.TexIndex;
			NewCatalog.Add(MoveTemp(Item));
		}
	}
	FString Signature;
	for (const FVehicleCatalogEntry& Item : NewCatalog)
	{
		Signature += Item.Id;
		Signature += TEXT("|");
	}
	const bool bChanged = Signature != VehicleCatalogSignature;
	VehicleCatalog = MoveTemp(NewCatalog);
	VehicleCatalogSignature = Signature;
	if (VehicleCatalog.Num() > 0)
	{
		VehicleRingOffset = ((VehicleRingOffset % VehicleCatalog.Num()) + VehicleCatalog.Num()) % VehicleCatalog.Num();
	}
	if (bChanged)
	{
		RefreshVehicleSlots();
	}
}

void FTestPlatformHoloHost::RefreshVehicleSlots()
{
	for (int32 i = 0; i < 8; ++i)
	{
		if (!VehicleSlots[i].IsValid())
		{
			continue;
		}
		UTexture2D* Tex = nullptr;
		const int32 Mapped = MappedVehicleIndex(i);
		if (VehicleCatalog.IsValidIndex(Mapped))
		{
			const int32 TexIdx = VehicleCatalog[Mapped].TexIndex;
			if (TexIdx >= 0 && TexIdx < UE_ARRAY_COUNT(VehicleTextures) && VehicleTextures[TexIdx].IsValid())
			{
				Tex = VehicleTextures[TexIdx].Get();
			}
		}
		VehicleSlots[i]->SetSheet(Tex);
	}
}

void FTestPlatformHoloHost::RotateVehicleRing(int32 Delta)
{
	RebuildVehicleCatalog();
	const int32 Count = VehicleCatalog.Num() > 0 ? VehicleCatalog.Num() : 8;
	VehicleRingOffset = (((VehicleRingOffset + Delta) % Count) + Count) % Count;
	RefreshVehicleSlots();
	for (int32 i = 0; i < 8; ++i)
	{
		if (VehicleSlots[i].IsValid())
		{
			VehicleSlots[i]->TriggerRotateTransition(Delta, i);
		}
	}
	RefreshTexts();
}

bool FTestPlatformHoloHost::IsVehicleSelected(int32 Slot) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || Slot < 0 || Slot >= 8)
	{
		return false;
	}
	const int32 Mapped = MappedVehicleIndex(Slot);
	if (!VehicleCatalog.IsValidIndex(Mapped))
	{
		return false;
	}
	return P->Config.EgoBlueprint == VehicleCatalog[Mapped].Id;
}

void FTestPlatformHoloHost::SetVehicleSlot(int32 Index, TSharedRef<SHoloVehicleSlot> Slot)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(VehicleSlots))
	{
		VehicleSlots[Index] = Slot;
	}
	RegisterAnimated(AsAnimated(Slot));
}

void FTestPlatformHoloHost::SetVehicleBadge(int32 Index, TSharedPtr<SWidget> Badge)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(VehicleBadges))
	{
		VehicleBadges[Index] = Badge;
	}
	if (Badge.IsValid())
	{
		// FSlateRoundedBoxBrush 带描边时在 RenderOpacity==0 下仍会渲染一圈细线，
		// 因此透明度归零时直接设为 Collapsed，避免未选中车位上方残留空框。
		Badge->SetRenderOpacity(VehicleBadgeOpacity[Index]);
		Badge->SetVisibility((!bVehicleCustomizeMode && VehicleBadgeOpacity[Index] > 0.002f)
			? EVisibility::Visible
			: EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::SetTabUnderline(int32 Index, TSharedPtr<SWidget> Underline)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TabUnderlines))
	{
		TabUnderlines[Index] = Underline;
	}
	if (Underline.IsValid())
	{
		// Same as the badge: the widget starts at the opacity the animation
		// thinks it has, so a bar that is not in force is not painted at all.
		Underline->SetRenderOpacity(TabUnderlineOpacity[Index]);
	}
}

void FTestPlatformHoloHost::SetTabArt(int32 Index, TSharedRef<SHoloTabArt> Art)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TabArts))
	{
		TabArts[Index] = Art;
	}
	RegisterAnimated(AsAnimated(Art));
}

bool FTestPlatformHoloHost::IsTabActive(int32 Index) const
{
	return Index == ActiveTab;
}

bool FTestPlatformHoloHost::IsTabHovered(int32 Index) const
{
	return Index == HoveredTab;
}

void FTestPlatformHoloHost::OnHoverTab(int32 Index)
{
	if (HoveredTab != Index)
	{
		HoveredTab = Index;
		UpdateTabs();
	}
}

void FTestPlatformHoloHost::OnUnhoverTab(int32 Index)
{
	if (HoveredTab == Index)
	{
		HoveredTab = INDEX_NONE;
		UpdateTabs();
	}
}

void FTestPlatformHoloHost::UpdateTabs()
{
	for (int32 i = 0; i < 3; ++i)
	{
		const bool bActive = (i == ActiveTab);
		const bool bHovered = (i == HoveredTab);
		SetEmphasis(Text::Tab0 + i,
			bActive ? EEmphasis::Active : (bHovered ? EEmphasis::TabHover : EEmphasis::TabIdle));
		if (TabUnderlines[i].IsValid())
		{
			// The underline stays in the tree and fades in and out: the bar under
			// the tab in force should arrive, not blink.
			TabUnderlines[i]->SetVisibility(EVisibility::HitTestInvisible);
		}
		if (TabArts[i].IsValid())
		{
			TabArts[i]->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}
}

void FTestPlatformHoloHost::OnSelectTab(int32 Index)
{
	if (Index < 0 || Index >= UE_ARRAY_COUNT(TabNames))
	{
		return;
	}
	if (Index == ActiveTab)
	{
		SetStatusMessage(FString::Printf(TEXT("「%s」是当前页"), TabNames[Index]));
		return;
	}
	// The other two pages are reserved: they do not switch, they say so.
	SetStatusMessage(FString::Printf(TEXT("「%s」尚未实现（预留页签）"), TabNames[Index]));
}

void FTestPlatformHoloHost::LoadVehicleAssets()
{
	// The turntable sheets were rendered offline (tools/holo/render_vehicle_shots.py)
	// and imported as textures: one sheet per vehicle, the frames of one
	// turn side by side. Vehicles without a sheet fall back to a vector
	// holographic wireframe drawn by SHoloVehicleSlot.
	for (int32 i = 0; i < UE_ARRAY_COUNT(VehicleTexIds); ++i)
	{
		if (!VehicleTextures[i].IsValid())
		{
			const FString Path = FString::Printf(
				TEXT("/Game/TestPlatform/UI/Holo/Vehicles/%s.%s"), VehicleTexIds[i], VehicleTexIds[i]);
			UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *Path);
			if (Texture == nullptr)
			{
				UE_LOG(LogTestPlatformHolo, Warning,
					TEXT("cockpit: the turntable sheet %s is not there; its slot stays empty"),
					VehicleTexIds[i]);
				continue;
			}
			VehicleTextures[i].Reset(Texture);
		}
	}
	RebuildVehicleCatalog();
	RefreshVehicleSlots();
}

void FTestPlatformHoloHost::SetStatusMessage(const FString& Text)
{
	StatusMessage = Text;
	StatusMessageUntil = FPlatformTime::Seconds() + 4.0;
}

void FTestPlatformHoloHost::UpdateMapCards()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	const FString Current = P.IsValid() ? P->Config.MapId : FString();
	static const TSharedRef<FSlateBrush> AccentActiveBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(71, 235, 255, 0.98f), 2.f, HoloHex(191, 250, 255, 0.65f), 0.6f);
	static const TSharedRef<FSlateBrush> AccentHoverBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(56, 224, 248, 0.72f), 2.f, HoloHex(140, 242, 255, 0.38f), 0.4f);
	static const TSharedRef<FSlateBrush> AccentIdleBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(34, 211, 238, 0.28f), 2.f, FLinearColor::Transparent, 0.f);
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
	{
		const bool bActive = (FString(MapCardIds[i]) == Current);
		const bool bHovered = (!bActive && i == HoveredMapCard);
		if (MapCardFrames[i].IsValid())
		{
			MapCardFrames[i]->SetImage(bActive ? &MapCardFrameActive : &MapCardFrameIdle);
		}
		if (MapCardShots[i].IsValid())
		{
			MapCardShots[i]->SetColorAndOpacity(
				bActive ? FSlateColor(FLinearColor::White)
					: (bHovered ? FSlateColor(FLinearColor(0.95f, 0.98f, 1.0f, 1.f))
						: FSlateColor(FLinearColor(0.84f, 0.90f, 0.96f, 1.f))));
		}
		if (MapCardBadges[i].IsValid())
		{
			MapCardBadges[i]->SetVisibility(
				bActive ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
		}
		if (MapCardNames[i].IsValid())
		{
			MapCardNames[i]->SetColorAndOpacity(
				bActive ? FSlateColor(FLinearColor::White)
					: (bHovered ? FSlateColor(FLinearColor(0.95f, 0.99f, 1.0f, 1.f))
						: FSlateColor(FLinearColor(0.80f, 0.91f, 0.98f, 1.f))));
		}
		if (MapCardSubtitles[i].IsValid())
		{
			MapCardSubtitles[i]->SetColorAndOpacity(
				bActive ? FSlateColor(FLinearColor(0.68f, 0.94f, 1.0f, 0.95f))
					: (bHovered ? FSlateColor(FLinearColor(0.64f, 0.90f, 0.99f, 0.92f))
						: FSlateColor(FLinearColor(0.50f, 0.74f, 0.86f, 0.75f))));
		}
		if (MapCardAccents[i].IsValid())
		{
			MapCardAccents[i]->SetBorderImage(
				bActive ? &AccentActiveBrush.Get()
					: (bHovered ? &AccentHoverBrush.Get() : &AccentIdleBrush.Get()));
		}
		if (MapCardBodies[i].IsValid())
		{
			// The selected card grows from its own top-left corner, into the room its
			// slot keeps on the right and the bottom. The layout size does not change,
			// so the card below it does not move at all. The scale itself is
			// animated: this is only the target, and Tick() moves the card towards
			// it.
			MapCardScaleTarget[i] = bActive ? MapList::ActiveScale
				: (bHovered ? MapList::HoverScale : 1.f);
		}
		if (MapCardGlows[i].IsValid())
		{
			MapCardGlows[i]->SetCardState(bActive, bHovered);
		}
	}
}

void FTestPlatformHoloHost::ApplyMapCardScale(int32 Index)
{
	if (Index < 0 || Index >= UE_ARRAY_COUNT(MapCardBodies) || !MapCardBodies[Index].IsValid())
	{
		return;
	}
	// The scale is a render transform, not a layout change: the card grows out
	// of its slot and the card below it stays exactly where it is.
	TOptional<FSlateRenderTransform> Transform;
	if (!FMath::IsNearlyEqual(MapCardScale[Index], 1.f, 0.0001f))
	{
		Transform = FSlateRenderTransform(FScale2D(MapCardScale[Index]), FVector2D::ZeroVector);
	}
	MapCardBodies[Index]->SetRenderTransform(TAttribute<TOptional<FSlateRenderTransform>>(Transform));
	MapCardBodies[Index]->SetRenderTransformPivot(TAttribute<FVector2D>(FVector2D::ZeroVector));
}

void FTestPlatformHoloHost::AnimateMapCardScales(float DeltaSeconds)
{
	if (MapHoverRefreshFrames > 0)
	{
		--MapHoverRefreshFrames;
		if (MapHoverRefreshFrames == 0)
		{
			OnMapListHoverAt(LastMapHoverScreenPos);
		}
	}
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardScale); ++i)
	{
		const float Target = MapCardScaleTarget[i];
		if (FMath::IsNearlyEqual(MapCardScale[i], Target, 0.0005f))
		{
			continue;
		}
		// Speed 12: the card is there in about a quarter of a second, which
		// reads as a movement rather than as a cut.
		MapCardScale[i] = HoloFadeStep(MapCardScale[i], Target, DeltaSeconds, 12.f);
		ApplyMapCardScale(i);
	}
}

void FTestPlatformHoloHost::RegisterAnimated(const TSharedPtr<IHoloAnimated>& Widget)
{
	if (Widget.IsValid())
	{
		AnimatedOverlays.AddUnique(Widget);
	}
}

void FTestPlatformHoloHost::AnimateOverlays(float DeltaSeconds)
{
	for (const TSharedPtr<IHoloAnimated>& Widget : AnimatedOverlays)
	{
		if (Widget.IsValid())
		{
			Widget->AnimateHolo(DeltaSeconds);
		}
	}
	// The underline under the tab in force, and the badge over the vehicle in
	// force: both fade in and out instead of blinking.
	for (int32 i = 0; i < UE_ARRAY_COUNT(TabUnderlines); ++i)
	{
		const float Target = (i == ActiveTab) ? 1.f : 0.f;
		float Next = HoloFadeStep(TabUnderlineOpacity[i], Target, DeltaSeconds, 14.f);
		if (FMath::Abs(Next - Target) < 0.01f)
		{
			Next = Target;
		}
		if (!FMath::IsNearlyEqual(Next, TabUnderlineOpacity[i], 0.0001f))
		{
			TabUnderlineOpacity[i] = Next;
			if (TabUnderlines[i].IsValid())
			{
				TabUnderlines[i]->SetRenderOpacity(Next);
			}
		}
	}
	for (int32 i = 0; i < UE_ARRAY_COUNT(VehicleBadges); ++i)
	{
		const float Target = (!bVehicleCustomizeMode && IsVehicleSelected(i)) ? 1.f : 0.f;
		float Next = HoloFadeStep(VehicleBadgeOpacity[i], Target, DeltaSeconds, 14.f);
		if (FMath::Abs(Next - Target) < 0.01f)
		{
			Next = Target;
		}
		if (!FMath::IsNearlyEqual(Next, VehicleBadgeOpacity[i], 0.0001f))
		{
			VehicleBadgeOpacity[i] = Next;
			if (VehicleBadges[i].IsValid())
			{
				VehicleBadges[i]->SetRenderOpacity(Next);
				VehicleBadges[i]->SetVisibility(Next > 0.002f
					? EVisibility::Visible
					: EVisibility::Collapsed);
			}
		}
	}
}

int32 FTestPlatformHoloHost::AnimationInFlight() const
{
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardScale); ++i)
	{
		if (!FMath::IsNearlyEqual(MapCardScale[i], MapCardScaleTarget[i], 0.001f))
		{
			return 1;
		}
	}
	for (int32 i = 0; i < UE_ARRAY_COUNT(TabUnderlines); ++i)
	{
		const float Target = (i == ActiveTab) ? 1.f : 0.f;
		if (!FMath::IsNearlyEqual(TabUnderlineOpacity[i], Target, 0.002f))
		{
			return 2;
		}
	}
	for (int32 i = 0; i < UE_ARRAY_COUNT(VehicleBadges); ++i)
	{
		const float Target = IsVehicleSelected(i) ? 1.f : 0.f;
		if (!FMath::IsNearlyEqual(VehicleBadgeOpacity[i], Target, 0.002f))
		{
			return 3;
		}
	}
	return 0;
}

float FTestPlatformHoloHost::HoloBreath(float PeriodSeconds) const
{
	if (PeriodSeconds <= 0.f)
	{
		return 0.5f;
	}
	const double Phase = (HoloClockSeconds / double(PeriodSeconds)) * 2.0 * PI;
	return 0.5f + 0.5f * float(FMath::Sin(Phase));
}

void FTestPlatformHoloHost::RefreshTexts()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	const bool bReady = P->IsBackendReady();
	static const TArray<FMapPreset> NoPresets;
	const TArray<FMapPreset>& Presets = (bReady && P->Api.IsValid())
		? P->Api->PresetsFor(P->Config.MapId)
		: NoPresets;

	// ---- header ------------------------------------------------------------
	// The artwork used to bake "SERVER: 127.0.0.1:2000 | REAL-TIME SYNC" into
	// the header. That is a static claim: it names an endpoint the panel does
	// not assume (the backend reports the one it probes) and it keeps claiming
	// a real-time sync while the simulator is gone -- the same class of lie as
	// the fake FPS line this cockpit replaced. Say what is true instead: the
	// endpoint the backend reported, and the state it is in now.
	{
		// The header names no endpoint any more. It says what is true right
		// now: is the backend there, what is the session doing, and how fast
		// is the clock running. The old line baked "127.0.0.1:2000 | REAL-TIME
		// SYNC" into the artwork, which is a claim about a simulator that is
		// usually not there -- the same class of lie as the fake FPS line.
		const bool bBackendUp = P->IsBackendReachable();
		const FString BackendWord = bBackendUp ? TEXT("在线") : TEXT("未连接");
		FString SessionWord = bBackendUp
			? P->StateText(P->Session.State)
			: TEXT("未知");
		if (P->bPreloadingMap && !P->PreloadingMapId.IsEmpty())
		{
			const int32 Pct = P->GetMapPreloadProgress
				? FMath::Clamp(FMath::RoundToInt(P->GetMapPreloadProgress() * 100.f), 1, 99)
				: 1;
			SessionWord = FString::Printf(TEXT("预加载 %s %d%%"), *P->PreloadingMapId, Pct);
		}
		FString State;
		EEmphasis Tone = EEmphasis::Muted;
		if (!bBackendUp)
		{
			State = TEXT("同步模式 —");
		}
		else if (P->Session.bSyncMode)
		{
			// The rate the loop really ran at, not the rate the step implies.
			// 1/FixedDelta is what the simulator was *asked* to step at (30 Hz
			// for a 0.03333 s step); the wall clock said 21.5 Hz on the same
			// run. Printing the step here would be the same lie the fake FPS
			// line was: a number that is true in the model and false in the
			// room. The backend reports both (tick_hz / target_tick_hz), so the
			// header shows the measured rate and names the target only when
			// the two differ -- the same rule the native panel's sync chip
			// uses (see STestPlatformUI::UpdateChrome).
			const float StepHz = P->Session.FixedDelta > 0.f ? 1.f / P->Session.FixedDelta : 0.f;
			const float TargetHz = P->Session.TargetTickHz > 0.f ? P->Session.TargetTickHz : 0.f;
			if (P->Session.TickRate == ETestPlatformTickRate::Measuring)
			{
				// The backend is still counting; it sends its target in
				// tick_hz until the first window closes, so that number is
				// not an observation yet.
				State = TargetHz > 0.f
					? FString::Printf(TEXT("同步模式 · 测量中（目标 %s）"), *FormatHz(TargetHz))
					: FString(TEXT("同步模式 · 测量中"));
			}
			else
			{
				const float RateHz = P->Session.TickHz > 0.f ? P->Session.TickHz : StepHz;
				// "Noticeably different" = more than 5%, and never less than
				// 0.15 Hz (a 0.5 Hz preview would otherwise flash two numbers
				// over a rounding wobble). Within that, one number is the
				// honest, uncluttered answer.
				const bool bTargetDiffers = TargetHz > 0.f
					&& !FMath::IsNearlyEqual(RateHz, TargetHz, FMath::Max(0.15f, TargetHz * 0.05f));
				State = bTargetDiffers
					? FString::Printf(TEXT("同步模式 · %s Hz（目标 %s）"), *FormatHz(RateHz), *FormatHz(TargetHz))
					: FString::Printf(TEXT("同步模式 · %s Hz"), *FormatHz(RateHz));
				// A shortfall is the thing an operator must not miss, so the
				// line stops looking calm when the host cannot hold the pace
				// it asked for.
				Tone = bTargetDiffers ? EEmphasis::Idle : EEmphasis::Teal;
			}
		}
		else
		{
			State = TEXT("异步模式");
			Tone = EEmphasis::Idle;
		}
		SetText(Text::ServerLine, FString::Printf(TEXT("● 后端 · %s · 会话 · %s · %s"),
			*BackendWord, *SessionWord, *State));
		SetEmphasis(Text::ServerLine, bBackendUp ? Tone : EEmphasis::Muted);
	}

	// ---- header tabs -------------------------------------------------------
	// The first tab is the page that exists; the other two are reserved and
	// say so when they are clicked. The underline under the tab in force is
	// drawn by the overlay: the artwork cannot know which one it is.
	for (int32 i = 0; i < 3; ++i)
	{
		SetText(Text::Tab0 + i, TabNames[i]);
	}
	if (IsEnterWorldBusy())
	{
		SetText(Text::HeaderEnterWorld, TEXT("正在进入…"));
		SetEmphasis(Text::HeaderEnterWorld, EEmphasis::Warn);
	}
	else if (P->IsRunMode())
	{
		SetText(Text::HeaderEnterWorld, TEXT("返回运行界面 →"));
		SetEmphasis(Text::HeaderEnterWorld, EEmphasis::Active);
	}
	else
	{
		SetText(Text::HeaderEnterWorld, TEXT("进入 CARLA 世界 →"));
		SetEmphasis(Text::HeaderEnterWorld, EEmphasis::Active);
	}
	// Label tone, wash, edges and the 2px bar all come from the same two
	// comparisons, so a tab can never show one state in its box and another
	// in its label.
	UpdateTabs();

	// ---- map cards --------------------------------------------------------
	// The cards are live widgets, so the selection is painted on them: the
	// selected card gets the bright frame and the ACTIVE tag.
	UpdateMapCards();

	// ---- route chips -------------------------------------------------------
	// One chip at a time: the chosen one gets the cyan label and the cyan
	// frame, the other three stay regular. Both marks come from the same
	// comparison, so the frame can never sit on a chip that is not the
	// chosen one.
	int32 ChosenRoute = INDEX_NONE;
	for (int32 i = 0; i < 4; ++i)
	{
		if (Presets.IsValidIndex(i))
		{
			SetText(Text::RouteChip0 + i, P->PresetLabel(Presets[i]));
			const bool bChosen = Presets[i].Id == P->Config.RoutePresetId;
			SetEmphasis(Text::RouteChip0 + i,
				bChosen ? EEmphasis::Chosen : EEmphasis::Idle);
			if (bChosen)
			{
				ChosenRoute = i;
			}
		}
		else
		{
			SetText(Text::RouteChip0 + i, FString());
			SetEmphasis(Text::RouteChip0 + i, EEmphasis::Idle);
		}
	}
	UpdateRouteChipFrames(ChosenRoute);
	SetText(Text::RouteHint, P->bShowRoute
		? TEXT("◉ 路径提示 · 显示中")
		: TEXT("◉ 路径提示 · 已隐藏"));
	SetEmphasis(Text::RouteHint, P->bShowRoute ? EEmphasis::Teal : EEmphasis::Muted);
	SetText(Text::RacingWidth, FString::Printf(TEXT("%.1f"), P->RacingWidthM));
	SetText(Text::Renderer, RendererLabel(P->RendererValue));
	// The renderer chip is the one that is in force, so it wears the chosen
	// mark: a cyan bold label on the deep chip background, with the cyan
	// frame drawn over it by the overlay.
	SetEmphasis(Text::Renderer, EEmphasis::Chosen);
	const bool bWorldWidth = P->RacingWidthMode != TEXT("lane_ratio");
	SetEmphasis(Text::WidthWorld, bWorldWidth ? EEmphasis::ActiveRegular : EEmphasis::Idle);
	SetEmphasis(Text::WidthLane, bWorldWidth ? EEmphasis::Idle : EEmphasis::ActiveRegular);

	// ---- vehicle slots -----------------------------------------------------
	// The name is a text block, so the vehicle in force is marked twice: the
	// name wears the active colour and the slot wears the cyan frame and the
	// amber badge the overlay draws.
	RebuildVehicleCatalog();
	for (int32 i = 0; i < 8; ++i)
	{
		const int32 Index = Text::VehicleName0 + i * 2;
		const int32 Mapped = MappedVehicleIndex(i);
		const FString Name = VehicleCatalog.IsValidIndex(Mapped)
			? VehicleCatalog[Mapped].Name
			: FString(VehicleDisplayNames[Mapped % 8]);
		SetText(Index, Name);
		const bool bChosen = IsVehicleSelected(i);
		SetEmphasis(Index, bChosen ? EEmphasis::Active : EEmphasis::Idle);
		if (VehicleBadges[i].IsValid())
		{
			VehicleBadges[i]->SetVisibility((!bVehicleCustomizeMode && VehicleBadgeOpacity[i] > 0.002f)
				? EVisibility::Visible
				: EVisibility::Collapsed);
		}
	}
	// ---- weather -----------------------------------------------------------
	// Preset selection lives in the Slate dropdown menu; keep summary synced
	// (using saved custom preset name when active).
	for (int32 i = 0; i < 8; ++i)
	{
		const int32 Index = Text::WeatherValue0 + i * 2;
		const FWeatherParam* Param = FindWeatherParam(WeatherSliderKeys[i]);
		if (Param == nullptr)
		{
			SetText(Index, TEXT("—"));
			continue;
		}
		const float Value = GetDisplayWeatherValue(*Param);
		SetText(Index, i == 0
			? FString::Printf(TEXT("%.0f°"), Value)
			: FString::Printf(TEXT("%.0f%%"), Value));
	}

	// ---- algorithm ---------------------------------------------------------
	for (int32 i = 0; i < 2; ++i)
	{
		const int32 Index = (i == 0) ? Text::AlgoBehavior : Text::AlgoBasic;
		SetEmphasis(Index, P->Config.AlgoId == AlgorithmIds[i]
			? EEmphasis::ActiveRegular
			: EEmphasis::Idle);
	}
	SetVisible(Text::AlgoActive, P->Config.AlgoId == AlgorithmIds[0]);

	if (const FAlgoParam* Speed = FindAlgoParam(TEXT("target_speed_kmh")))
	{
		SetText(Text::TargetSpeed,
			FString::Printf(TEXT("%.0f km/h"), ResolvedNumber(*Speed)));
	}
	else
	{
		SetText(Text::TargetSpeed, TEXT("—"));
	}
	if (const FAlgoParam* Sampling = FindAlgoParam(TEXT("sampling_resolution")))
	{
		SetText(Text::Sampling,
			FString::Printf(TEXT("%.1f m"), ResolvedNumber(*Sampling)));
	}
	else
	{
		SetText(Text::Sampling, TEXT("—"));
	}

	if (const FAlgoParam* Behavior = FindAlgoParam(TEXT("behavior")))
	{
		const FString Current = ResolvedString(*Behavior);
		for (int32 i = 0; i < Behavior->Options.Num() && i < 3; ++i)
		{
			SetEmphasis(Text::BehaviorSeg0 + i,
				Behavior->Options[i].Value == Current ? EEmphasis::Active : EEmphasis::Idle);
		}
	}

	// ---- run settings ------------------------------------------------------
	if (P->Session.IsActive() && P->Session.bSyncMode && P->Session.FixedDelta > 0.f)
	{
		// The step is the configuration; the rate beside it must be the
		// rate the host really ran at. 1/FixedDelta is what the simulator
		// was asked to step at, and printing that here would contradict the
		// header, which reports the measured rate (see the header block
		// above). A number that is true in the model and false in the room
		// is still a lie.
		const float StepHz = 1.f / P->Session.FixedDelta;
		const bool bMeasured = P->Session.TickHz > 0.f;
		const float RateHz = bMeasured ? P->Session.TickHz : StepHz;
		SetText(Text::Timestep, FString::Printf(TEXT("%.2f s · %s Hz%s"),
			P->Session.FixedDelta,
			*FormatHz(RateHz),
			bMeasured ? TEXT("（实测）") : TEXT("")));
	}
	else if (P->Session.IsActive() && !P->Session.bSyncMode)
	{
		SetText(Text::Timestep, TEXT("异步 · 运行 20 Hz"));
	}
	else
	{
		SetText(Text::Timestep, TEXT("—"));
	}
	for (int32 i = 0; i < 4; ++i)
	{
		SetEmphasis(Text::TrafficSeg0 + i, P->Config.TrafficId == TrafficIds[i]
			? EEmphasis::Active
			: EEmphasis::Idle);
	}

	// ---- summary -----------------------------------------------------------
	SetText(Text::SummaryMap, P->Config.MapId.IsEmpty() ? FString(TEXT("—")) : P->Config.MapId);
	SetText(Text::SummaryEgo, VehicleName(P->Config.EgoBlueprint));
	const FMapPreset* SelectedPreset = Presets.FindByPredicate(
		[&P](const FMapPreset& Candidate) { return Candidate.Id == P->Config.RoutePresetId; });
	SetText(Text::SummaryRoute, SelectedPreset != nullptr
		? P->PresetLabel(*SelectedPreset)
		: FString(TEXT("—")));
	SetText(Text::SummaryWeather, GetCurrentWeatherLabel().ToString());
	SetText(Text::SummaryAlgo, P->Config.AlgoId.IsEmpty() ? FString(TEXT("—")) : P->Config.AlgoId);
}

float FTestPlatformHoloHost::GetDisplayWeatherValue(const FWeatherParam& Param) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return Param.Default;
	}
	if (!P->IsCustomWeatherSelected())
	{
		if (const FWeatherPresetDisplay* Preset = FindWeatherPresetDisplay(P->Config.WeatherId))
		{
			float PresetValue = 0.f;
			if (FindWeatherPresetParamValue(*Preset, Param.Key, PresetValue))
			{
				return FMath::Clamp(PresetValue, Param.Min, Param.Max);
			}
		}
	}
	return P->CustomWeatherValue(Param);
}

float FTestPlatformHoloHost::GetWeatherSliderFraction(int32 Slider) const
{
	if (Slider < 0 || Slider >= UE_ARRAY_COUNT(WeatherSliderKeys))
	{
		return 0.f;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	const FWeatherParam* Param = FindWeatherParam(WeatherSliderKeys[Slider]);
	if (!P.IsValid() || Param == nullptr)
	{
		return 0.f;
	}
	const float Range = Param->Max - Param->Min;
	if (Range <= 0.f)
	{
		return 0.f;
	}
	return FMath::Clamp((GetDisplayWeatherValue(*Param) - Param->Min) / Range, 0.f, 1.f);
}

float FTestPlatformHoloHost::GetWeatherParamValue(const TCHAR* Key, float DefaultValue) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || Key == nullptr)
	{
		return DefaultValue;
	}
	const FWeatherParam* Param = FindWeatherParam(Key);
	return Param != nullptr ? GetDisplayWeatherValue(*Param) : DefaultValue;
}

float FTestPlatformHoloHost::GetSunAzimuthDeg() const
{
	return FMath::Clamp(GetWeatherParamValue(TEXT("sun_azimuth_angle"), 0.f), -180.f, 180.f);
}

void FTestPlatformHoloHost::SetSunAngleReadout(float Azimuth)
{
	if (!SolarAngleText.IsValid())
	{
		return;
	}
	const FString Str = FString::Printf(TEXT("%d°"), FMath::RoundToInt(Azimuth));
	if (SolarAngleText->GetText().ToString() != Str)
	{
		SolarAngleText->SetText(FText::FromString(Str));
	}
}

FString FTestPlatformHoloHost::GetStatusLine() const
{
	// A short message the cockpit put there itself (a reserved page's
	// answer) wins over the panel's own status, but only for a few seconds.
	if (!StatusMessage.IsEmpty() && FPlatformTime::Seconds() < StatusMessageUntil)
	{
		return StatusMessage;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return FString();
	}
	if (!P->IsBackendReady())
	{
		// No catalog yet: the native panel hides its config page behind a gate.
		// The cockpit has no gate to show, so its verdict becomes the status line.
		return FString::Printf(TEXT("%s · %s"),
			*P->GateTitle().ToString(), *P->GateProgress().ToString());
	}
	return P->StatusDetail;
}

bool FTestPlatformHoloHost::IsStatusWarning() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return false;
	}
	if (!P->IsBackendReady())
	{
		return P->bGateFailed;
	}
	return P->bWarnStatus;
}

// ---------------------------------------------------------------------- //
// hotspot actions
// ---------------------------------------------------------------------- //

void FTestPlatformHoloHost::OnReloadCatalog()
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->ReloadCatalog();
	}
}

bool FTestPlatformHoloHost::IsEnterWorldBusy() const
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		return P->bBusy || P->bLoadingMap
			|| P->Session.State == TEXT("starting")
			|| P->Session.State == TEXT("loading");
	}
	return false;
}

void FTestPlatformHoloHost::OnEnterWorld()
{
	if (IsEnterWorldBusy())
	{
		return;
	}
	ExitVehicleCustomizer();
	CloseWeatherMenu();
	CloseEgoPresetMenu();
	CloseGlobalPresetPanel();
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->OnPrimaryClicked();
	}
}

bool FTestPlatformHoloHost::IsConfigCockpitHidden() const
{
	if (bEvalReportOpen)
	{
		return true;
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		return P->IsRunMode() && !P->IsRunExpanded();
	}
	return false;
}

bool FTestPlatformHoloHost::IsConfigReadOnlyView() const
{
	if (bEvalReportOpen)
	{
		return false;
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		return P->IsRunMode() && P->IsRunExpanded();
	}
	return false;
}

bool FTestPlatformHoloHost::IsRuntimeHudVisible() const
{
	if (bEvalReportOpen)
	{
		return false;
	}
	if (IsConfigCockpitHidden())
	{
		return true;
	}
	return RuntimeHudWidget.IsValid() && RuntimeHudWidget->IsFinishedModalVisible();
}

bool FTestPlatformHoloHost::IsRuntimeModalOpen() const
{
	return bEvalReportOpen || (RuntimeHudWidget.IsValid()
		&& (RuntimeHudWidget->IsStopConfirmVisible() || RuntimeHudWidget->IsFinishedModalVisible()));
}

bool FTestPlatformHoloHost::HandleEscapeKey()
{
	if (bEvalReportOpen)
	{
		if (EvalReportView.IsValid() && EvalReportView->HandleEscape())
		{
			return true;
		}
		CloseEvaluationReportAndReturnConfig();
		return true;
	}
	if (RuntimeHudWidget.IsValid())
	{
		if (RuntimeHudWidget->IsStopConfirmVisible())
		{
			RuntimeHudWidget->HideStopConfirmModal();
			return true;
		}
		if (RuntimeHudWidget->IsFinishedModalVisible())
		{
			RuntimeHudWidget->HideFinishedModal();
			return true;
		}
	}
	if (bGlobalPresetPanelOpen)
	{
		CloseGlobalPresetPanel();
		return true;
	}
	if (bWeatherMenuOpen)
	{
		CloseWeatherMenu();
		return true;
	}
	if (bEgoPresetMenuOpen)
	{
		CloseEgoPresetMenu();
		return true;
	}
	if (IsConfigReadOnlyView())
	{
		OnResumeRunView();
		return true;
	}
	if (IsVehicleCustomizerOpen())
	{
		ExitVehicleCustomizer();
		return true;
	}
	if (IsConfigCockpitHidden())
	{
		OnReturnToConfigFromRun();
		return true;
	}
	return false;
}

FString FTestPlatformHoloHost::GetRunHudStatusLine() const
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		return P->RunStatusLine();
	}
	return TEXT("运行中");
}

void FTestPlatformHoloHost::OpenEvaluationReport(const FSessionStatus& Status)
{
	if (!EvalReportView.IsValid())
	{
		return;
	}
	bEvalReportOpen = true;
	LastEvalOutputDir = Status.OutputDir;
	FString AlgoName;
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (P.IsValid() && P->Api.IsValid())
	{
		if (const FAlgoInfo* Algo = P->Api->SelectedAlgorithm(P->Config.AlgoId))
		{
			AlgoName = Algo->Name.IsEmpty() ? Algo->Id : Algo->Name;
		}
	}
	EvalReportView->SetLoading(Status, AlgoName);
	EvalReportView->SetFullscreenActive(bFullscreen16x9Active);

	if (!P.IsValid() || !P->Api.IsValid() || Status.Id.IsEmpty())
	{
		FEvalReportData Fallback;
		Fallback.SessionId = Status.Id;
		Fallback.MapId = Status.MapId;
		Fallback.AlgoName = AlgoName;
		Fallback.State = Status.State;
		Fallback.DurationS = Status.SimTime;
		Fallback.OutputDir = Status.OutputDir;
		EvalReportCompute::PopulateFromArtifacts(Fallback, TEXT(""), TEXT(""), TEXT(""), TEXT(""));
		EvalReportView->SetData(Fallback);
		return;
	}

	// Fetch summary.json, metrics.csv, events.json, plan.json in parallel.
	struct FArtifactBundle
	{
		int32 Pending = 4;
		FString Summary;
		FString Metrics;
		FString Events;
		FString Plan;
		FSessionStatus BaseStatus;
		FString Algo;
	};
	TSharedRef<FArtifactBundle> Bundle = MakeShared<FArtifactBundle>();
	Bundle->BaseStatus = Status;
	Bundle->Algo = AlgoName;

	TWeakPtr<FTestPlatformHoloHost> WeakSelf = AsShared();
	auto BytesToString = [](const TArray<uint8>& Bytes) -> FString
	{
		if (Bytes.Num() == 0) return FString();
		FUTF8ToTCHAR Conv(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
		return FString(Conv.Length(), Conv.Get());
	};
	auto FinishOne = [WeakSelf, Bundle]()
	{
		--Bundle->Pending;
		if (Bundle->Pending > 0) return;
		TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin();
		if (!Self.IsValid() || !Self->EvalReportView.IsValid()) return;
		FEvalReportData Report;
		Report.SessionId = Bundle->BaseStatus.Id;
		Report.MapId = Bundle->BaseStatus.MapId;
		Report.AlgoName = Bundle->Algo;
		Report.State = Bundle->BaseStatus.State;
		Report.StopReason = Bundle->BaseStatus.StopReason;
		Report.OutputDir = Bundle->BaseStatus.OutputDir;
		Report.DurationS = Bundle->BaseStatus.SimTime;
		Report.PlanLengthM = Bundle->BaseStatus.PlanLengthM;
		EvalReportCompute::PopulateFromArtifacts(Report, Bundle->Summary, Bundle->Metrics, Bundle->Events, Bundle->Plan);
		Self->EvalReportView->SetData(Report);
	};

	const FString Sid = Status.Id;
	P->Api->FetchBytes(FString::Printf(TEXT("/sessions/%s/summary"), *Sid),
		[Bundle, BytesToString, FinishOne](bool bOk, const TArray<uint8>& Bytes)
		{ if (bOk) Bundle->Summary = BytesToString(Bytes); FinishOne(); });
	P->Api->FetchBytes(FString::Printf(TEXT("/sessions/%s/metrics.csv"), *Sid),
		[Bundle, BytesToString, FinishOne](bool bOk, const TArray<uint8>& Bytes)
		{ if (bOk) Bundle->Metrics = BytesToString(Bytes); FinishOne(); });
	P->Api->FetchBytes(FString::Printf(TEXT("/sessions/%s/events.json"), *Sid),
		[Bundle, BytesToString, FinishOne](bool bOk, const TArray<uint8>& Bytes)
		{ if (bOk) Bundle->Events = BytesToString(Bytes); FinishOne(); });
	P->Api->FetchBytes(FString::Printf(TEXT("/sessions/%s/plan.json"), *Sid),
		[Bundle, BytesToString, FinishOne](bool bOk, const TArray<uint8>& Bytes)
		{ if (bOk) Bundle->Plan = BytesToString(Bytes); FinishOne(); });
}

void FTestPlatformHoloHost::CloseEvaluationReportAndReturnConfig()
{
	bEvalReportOpen = false;
	OnReturnToConfigFromRun();
}

void FTestPlatformHoloHost::OnRerunFromEvaluationReport()
{
	bEvalReportOpen = false;
	if (RuntimeHudWidget.IsValid())
	{
		RuntimeHudWidget->HideFinishedModal();
		RuntimeHudWidget->HideStopConfirmModal();
	}
	OnEnterWorld();
}

void FTestPlatformHoloHost::OnExportEvaluationReport()
{
	FString Dir = LastEvalOutputDir;
	if (Dir.IsEmpty())
	{
		Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Source/TestPlatform/Platform/runs"));
	}
	if (FPaths::DirectoryExists(Dir))
	{
		FPlatformProcess::ExploreFolder(*Dir);
		if (EvalReportView.IsValid())
		{
			EvalReportView->ShowToast(FString::Printf(TEXT("已打开归档目录：%s"), *Dir));
		}
	}
	else if (EvalReportView.IsValid())
	{
		EvalReportView->ShowToast(TEXT("未找到本地归档目录，请确认后端运行于本机"));
	}
}

void FTestPlatformHoloHost::OnToggleFullscreen16x9()
{
	bFullscreen16x9Active = !bFullscreen16x9Active;
	TSharedPtr<SWindow> Win = (GEngine != nullptr && GEngine->GameViewport != nullptr)
		? GEngine->GameViewport->GetWindow()
		: nullptr;

	if (bFullscreen16x9Active)
	{
		if (GEngine != nullptr && GEngine->GameViewport != nullptr && GEngine->GameViewport->Viewport != nullptr)
		{
			const FIntPoint CurSize = GEngine->GameViewport->Viewport->GetSizeXY();
			if (CurSize.X >= 640 && CurSize.Y >= 360)
			{
				SavedWindowedSize = CurSize;
			}
		}
		if (Win.IsValid())
		{
			// Release pinned min==max limits so WM_GETMINMAXINFO never blocks fullscreen switching.
			Win->SetSizeLimits(FWindowSizeLimits());
		}
		const FIntPoint TargetRes = PickBest16x9FullscreenResolution();
		LastFullscreen16x9Res = TargetRes;
		LastFullscreenEnforceAt = FPlatformTime::Seconds();

		if (!GIsEditor)
		{
			if (GEngine != nullptr)
			{
				if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
				{
					Settings->SetScreenResolution(TargetRes);
					Settings->SetFullscreenMode(EWindowMode::Fullscreen);
					Settings->ApplyResolutionSettings(false);
				}
			}
			FSystemResolution::RequestResolutionChange(TargetRes.X, TargetRes.Y, EWindowMode::Fullscreen);
		}
		else if (Win.IsValid())
		{
			Win->SetWindowMode(EWindowMode::WindowedFullscreen);
		}
	}
	else
	{
		const FIntPoint RestoreSize = (SavedWindowedSize.X >= 640 && SavedWindowedSize.Y >= 360)
			? SavedWindowedSize
			: FIntPoint(1600, 900);
		if (!GIsEditor)
		{
			if (GEngine != nullptr)
			{
				if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
				{
					Settings->SetScreenResolution(RestoreSize);
					Settings->SetFullscreenMode(EWindowMode::Windowed);
					Settings->ApplyResolutionSettings(false);
				}
			}
			FSystemResolution::RequestResolutionChange(RestoreSize.X, RestoreSize.Y, EWindowMode::Windowed);
		}
		else if (Win.IsValid())
		{
			Win->SetWindowMode(EWindowMode::Windowed);
		}
	}

	// Force re-reporting the free 3D band for the new aspect/resolution.
	LastReportedViewportSize = FIntPoint::ZeroValue;
	LastViewRectReportAt = 0.0;

	if (EvalReportView.IsValid())
	{
		EvalReportView->SetFullscreenActive(bFullscreen16x9Active);
		EvalReportView->ShowToast(bFullscreen16x9Active
			? FString::Printf(TEXT("已切换 16:9 全屏（%dx%d，按 F11 退出）"), LastFullscreen16x9Res.X, LastFullscreen16x9Res.Y)
			: TEXT("已退出全屏模式"));
	}
}

void FTestPlatformHoloHost::EnsureFullscreen16x9()
{
	if (GIsEditor)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - LastFullscreenEnforceAt < 1.0)
	{
		return;
	}
	LastFullscreenEnforceAt = Now;
	bFullscreen16x9Active = true;
	if (GEngine != nullptr && GEngine->GameViewport != nullptr)
	{
		if (TSharedPtr<SWindow> Win = GEngine->GameViewport->GetWindow())
		{
			Win->SetSizeLimits(FWindowSizeLimits());
		}
	}
	const FIntPoint TargetRes = PickBest16x9FullscreenResolution();
	LastFullscreen16x9Res = TargetRes;
	if (GEngine != nullptr)
	{
		if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
		{
			Settings->SetScreenResolution(TargetRes);
			Settings->SetFullscreenMode(EWindowMode::Fullscreen);
			Settings->ApplyResolutionSettings(false);
		}
	}
	FSystemResolution::RequestResolutionChange(TargetRes.X, TargetRes.Y, EWindowMode::Fullscreen);
	LastReportedViewportSize = FIntPoint::ZeroValue;
	LastViewRectReportAt = 0.0;
	if (EvalReportView.IsValid())
	{
		EvalReportView->SetFullscreenActive(true);
		EvalReportView->ShowToast(FString::Printf(TEXT("已切换 16:9 全屏（%dx%d，按 F11 退出）"), TargetRes.X, TargetRes.Y));
	}
}

void FTestPlatformHoloHost::SyncFullscreenState(bool bIsFullscreen)
{
	if (bFullscreen16x9Active != bIsFullscreen)
	{
		bFullscreen16x9Active = bIsFullscreen;
		if (EvalReportView.IsValid())
		{
			EvalReportView->SetFullscreenActive(bFullscreen16x9Active);
		}
	}
}

bool FTestPlatformHoloHost::GetEvalPlotViewportRect(FVector4& OutNormRect, FIntPoint& OutViewportPx) const
{
	if (!bEvalReportOpen || !Shell.IsValid() || !EvalReportView.IsValid())
	{
		return false;
	}
	if (GEngine != nullptr && GEngine->GameViewport != nullptr && GEngine->GameViewport->Viewport != nullptr)
	{
		OutViewportPx = GEngine->GameViewport->Viewport->GetSizeXY();
	}
	if (OutViewportPx.X < 10 || OutViewportPx.Y < 10)
	{
		return false;
	}
	return EvalReportView->GetTrajectoryPlotNormRect(Shell->GetCachedGeometry(), OutNormRect);
}

void FTestPlatformHoloHost::SetEvalMapCameraProjection(const FEvalMapCameraProjection& Proj)
{
	if (EvalReportView.IsValid())
	{
		EvalReportView->SetMapCameraProjection(Proj);
	}
}

void FTestPlatformHoloHost::OnReturnToConfigFromRun()
{
	if (RuntimeHudWidget.IsValid())
	{
		RuntimeHudWidget->HideFinishedModal();
		RuntimeHudWidget->HideStopConfirmModal();
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->SetRunExpanded(true);
	}
}

void FTestPlatformHoloHost::OnResumeRunView()
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->SetRunExpanded(false);
	}
}

void FTestPlatformHoloHost::OnTogglePauseFromHud()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid() || P->SessionId.IsEmpty())
	{
		return;
	}
	const bool bIsPaused = P->Session.IsPaused();
	TWeakPtr<FTestPlatformHoloHost> WeakSelf = AsShared();
	auto OnDone = [WeakSelf](bool bOk, const FSessionStatus& Status, const FString& Error)
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
		{
			if (TSharedPtr<STestPlatformUI> Pn = Self->Panel.Pin())
			{
				if (bOk && Status.bValid)
				{
					Pn->Session = Status;
				}
				else if (!Error.IsEmpty())
				{
					Pn->SetStatus(FString::Printf(TEXT("暂停/继续失败：%s"), *Error), true);
				}
			}
		}
	};
	if (bIsPaused)
	{
		P->Api->ResumeSession(P->SessionId, OnDone);
	}
	else if (P->Session.State == TEXT("running"))
	{
		P->Api->PauseSession(P->SessionId, OnDone);
	}
}

void FTestPlatformHoloHost::OnStopRunFromHud()
{
	bSkipFinishedModalOnStop = false;
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->StopSessionNow();
	}
}

void FTestPlatformHoloHost::OnStopAndReturnConfigFromHud()
{
	bSkipFinishedModalOnStop = true;
	if (RuntimeHudWidget.IsValid())
	{
		RuntimeHudWidget->HideFinishedModal();
		RuntimeHudWidget->HideStopConfirmModal();
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->StopSessionNow();
	}
}

void FTestPlatformHoloHost::OnCycleRuntimeCamera()
{
	OnSelectRuntimeCamera((RuntimeCameraMode + 1) % 6);
}

void FTestPlatformHoloHost::OnSelectRuntimeCamera(int32 CameraMode)
{
	RuntimeCameraMode = FMath::Clamp(CameraMode, 0, 5);
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnRuntimeCameraMode)
		{
			P->OnRuntimeCameraMode(RuntimeCameraMode);
		}
	}
}

void FTestPlatformHoloHost::OnSelectBevOrient(int32 OrientIndex)
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnBevOrientChanged)
		{
			P->OnBevOrientChanged(FMath::Clamp(OrientIndex, 0, 3));
		}
	}
}

void FTestPlatformHoloHost::SetRuntimeSensorFeeds(UTexture* CamFront, UTexture* CamRear,
	UTexture* CamLeft, UTexture* CamRight, UTexture* SegTex, int32 LidarPoints, int32 LidarTotalPoints)
{
	if (RuntimeHudWidget.IsValid())
	{
		RuntimeHudWidget->SetRuntimeSensorFeeds(CamFront, CamRear, CamLeft, CamRight, SegTex, LidarPoints, LidarTotalPoints);
	}
}

void FTestPlatformHoloHost::OnSelectRuntimeWeather(const FString& WeatherId)
{
	if (WeatherId.IsEmpty())
	{
		return;
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->SelectWeather(WeatherId);
	}
}

void FTestPlatformHoloHost::BuildRuntimeHudWidget()
{
	if (RuntimeHudWidget.IsValid())
	{
		return;
	}
	UGameInstance* GameInstance = nullptr;
	if (GEngine != nullptr)
	{
		if (UGameViewportClient* ViewportClient = GEngine->GameViewport)
		{
			GameInstance = ViewportClient->GetGameInstance();
		}
		if (GameInstance == nullptr)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				UWorld* World = Context.World();
				if (World != nullptr && World->IsGameWorld())
				{
					GameInstance = World->GetGameInstance();
					if (GameInstance != nullptr) { break; }
				}
			}
		}
	}
	if (GameInstance == nullptr)
	{
		return;
	}
	UClass* HudClass = LoadClass<URuntimeHudWidget>(nullptr,
		TEXT("/Game/TestPlatform/UI/Holo/WBP_CarlaRuntimeHud.WBP_CarlaRuntimeHud_C"));
	if (HudClass == nullptr)
	{
		HudClass = URuntimeHudWidget::StaticClass();
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("runtime hud: WBP_CarlaRuntimeHud not found yet; using URuntimeHudWidget C++ default layout"));
	}
	URuntimeHudWidget* Hud = CreateWidget<URuntimeHudWidget>(GameInstance, HudClass);
	if (Hud == nullptr)
	{
		UE_LOG(LogTestPlatformHolo, Warning, TEXT("runtime hud: could not create URuntimeHudWidget"));
		return;
	}
	TWeakPtr<FTestPlatformHoloHost> WeakSelf = AsShared();
	Hud->OnTogglePause.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnTogglePauseFromHud(); }
	});
	Hud->OnReturnToConfig.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnReturnToConfigFromRun(); }
	});
	Hud->OnStopRun.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnStopRunFromHud(); }
	});
	Hud->OnStopAndReturnConfig.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnStopAndReturnConfigFromHud(); }
	});
	Hud->OnToggleRouteHint.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnToggleRouteHint(); }
	});
	Hud->OnCycleRenderer.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnCycleRouteRenderer(); }
	});
	Hud->OnCycleCamera.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnCycleRuntimeCamera(); }
	});
	Hud->OnSelectCameraMode.BindLambda([WeakSelf](int32 CameraMode)
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnSelectRuntimeCamera(CameraMode); }
	});
	Hud->OnSelectBevOrient.BindLambda([WeakSelf](int32 OrientIndex)
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnSelectBevOrient(OrientIndex); }
	});
	Hud->OnSelectWeather.BindLambda([WeakSelf](const FString& WeatherId)
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnSelectRuntimeWeather(WeatherId); }
	});
	Hud->OnFinishedReturnConfig.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnReturnToConfigFromRun(); }
	});
	Hud->OnFinishedDismiss.BindLambda([WeakSelf]()
	{
		if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin()) { Self->OnReturnToConfigFromRun(); }
	});
	RuntimeHudWidget.Reset(Hud);
}

void FTestPlatformHoloHost::RefreshRuntimeHud(double Now)
{
	if (!RuntimeHudWidget.IsValid())
	{
		return;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}

	const bool bNowInRun = P->IsRunMode();
	if (bNowInRun && !bWasInRunMode)
	{
		// Fresh run started: reset camera to Follow, clear finished modal and stale events.
		RuntimeCameraMode = 0;
		LastFetchedEventCount = INDEX_NONE;
		LastEventSessionId = P->SessionId;
		bSkipFinishedModalOnStop = false;
		RuntimeHudWidget->HideFinishedModal();
		RuntimeHudWidget->HideStopConfirmModal();
		RuntimeHudWidget->UpdateEvents(TArray<FSessionEventItem>());
	}
	else if (!bNowInRun && bWasInRunMode)
	{
		// Run transitioned to stopped / finished / error -> open Scheme B Evaluation Report
		// (auto 16:9 fullscreen-capable) unless the operator explicitly chose "停止并返回配置".
		const bool bSkipModal = bSkipFinishedModalOnStop;
		bSkipFinishedModalOnStop = false;
		RuntimeHudWidget->HideStopConfirmModal();
		RuntimeHudWidget->HideFinishedModal();
		if (!bSkipModal && (P->Session.State == TEXT("stopped") || P->Session.State == TEXT("finished") || P->Session.State == TEXT("error")))
		{
			OpenEvaluationReport(P->Session);
		}
	}
	bWasInRunMode = bNowInRun;

	if (!IsRuntimeHudVisible())
	{
		return;
	}

	const FString StateKey = FString::Printf(TEXT("%s|%s|%d|%s|%d|%d"),
		*P->Session.State, *P->Config.WeatherId, P->IsRouteHintVisible() ? 1 : 0,
		*P->GetRouteRenderer(), RuntimeCameraMode, P->Session.Events);
	const bool bStateChanged = (StateKey != LastHudStateKey);
	if (bStateChanged || (Now - LastHudLiveUpdateAt >= 0.10))
	{
		LastHudLiveUpdateAt = Now;
		LastHudStateKey = StateKey;

		FRuntimeHudSnapshot Snap;
		Snap.Status = P->Session;
		Snap.ActiveWeatherId = P->Config.WeatherId;
		Snap.bShowRoute = P->IsRouteHintVisible();
		Snap.RendererId = P->GetRouteRenderer();
		Snap.CameraMode = RuntimeCameraMode;
		Snap.bStopping = (P->Session.State == TEXT("stopping"));
		if (P->Api.IsValid())
		{
			if (const FAlgoInfo* Algo = P->Api->SelectedAlgorithm(P->Config.AlgoId))
			{
				Snap.AlgoName = Algo->Name.IsEmpty() ? Algo->Id : Algo->Name;
			}
			const FString CatalogKey = FString::Printf(TEXT("%d|%s"),
				P->Api->Weather().Num(), *P->Config.WeatherId);
			if (CatalogKey != LastHudWeatherCatalogKey)
			{
				LastHudWeatherCatalogKey = CatalogKey;
				RuntimeHudWidget->SetWeatherCatalog(P->Api->Weather(), P->Config.WeatherId);
			}
		}
		RuntimeHudWidget->UpdateLiveState(Snap);
	}

	// Poll live event details from /sessions/{id}/events.json whenever count changes.
	if (P->Api.IsValid() && !P->SessionId.IsEmpty())
	{
		const bool bSessionChanged = (P->SessionId != LastEventSessionId);
		const bool bCountChanged = (P->Session.Events != LastFetchedEventCount);
		if ((bSessionChanged || bCountChanged) && (Now - LastEventsPollAt >= 0.6))
		{
			LastEventsPollAt = Now;
			LastEventSessionId = P->SessionId;
			LastFetchedEventCount = P->Session.Events;
			TWeakPtr<FTestPlatformHoloHost> WeakSelf = AsShared();
			P->Api->FetchEvents(P->SessionId,
				[WeakSelf](bool bOk, const TArray<FSessionEventItem>& Events, const FString&)
				{
					if (!bOk) { return; }
					if (TSharedPtr<FTestPlatformHoloHost> Self = WeakSelf.Pin())
					{
						if (Self->RuntimeHudWidget.IsValid())
						{
							Self->RuntimeHudWidget->UpdateEvents(Events);
						}
					}
				});
		}
	}
}

void FTestPlatformHoloHost::OnSelectMap(const FString& MapId)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	// The artwork offers four towns; the backend's catalog is the authority on
	// which of them exist. A town the catalog does not have is reported, never
	// posted: POST /sessions/preview_map would answer 400 and the operator would
	// read that as "the map is broken" rather than "this card has no map".
	if (P->Api->FindMap(MapId) == nullptr)
	{
		P->SetStatus(FString::Printf(TEXT("后端目录里没有地图 %s，无法载入"), *MapId), true);
		return;
	}
	P->OnSelectMap(MapId);
}

void FTestPlatformHoloHost::OnSelectRoutePreset(int32 Index)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	const TArray<FMapPreset>& Presets = P->Api->PresetsFor(P->Config.MapId);
	if (!Presets.IsValidIndex(Index))
	{
		return;
	}
	const FString Id = Presets[Index].Id;
	P->Config.RoutePresetId = Id;
	if (!P->SessionId.IsEmpty())
	{
		P->Api->SetRoute(P->SessionId, true, false, Id, nullptr);
	}
	P->RebuildRouteChips();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnToggleRouteHint()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid())
	{
		return;
	}
	P->bShowRoute = !P->bShowRoute;
	P->MarkRouteHintLocalChange(1.5);
	if (!P->SessionId.IsEmpty())
	{
		P->Api->SetRoute(P->SessionId, P->bShowRoute, true, FString(), nullptr);
	}
	P->RebuildRouteChips();
}

void FTestPlatformHoloHost::OnCycleRacingWidth()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	// The artwork has a chip where the native panel has an editable metres
	// field, so the value cycles instead of being typed. The step list is the
	// cockpit's own; the backend still owns the range (0.5 .. 20 m).
	float Next = RacingWidthSteps[0];
	for (const float Candidate : RacingWidthSteps)
	{
		if (Candidate > P->RacingWidthM + 0.01f)
		{
			Next = Candidate;
			break;
		}
	}
	P->RacingWidthM = Next;
	P->ApplyRacingWidth();
}

void FTestPlatformHoloHost::OnCycleRouteRenderer()
{
	// Only the racing line renderer is kept; clicking toggles racing-line visibility.
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (P.IsValid() && P->Api.IsValid() && P->RendererValue != TEXT("racing"))
	{
		P->RendererValue = TEXT("racing");
		P->MarkRouteRendererLocalChange(1.5);
		P->Api->SetRouteRenderer(P->RendererValue, nullptr);
	}
	OnToggleRouteHint();
}

void FTestPlatformHoloHost::OnSetRacingWidthMode(bool bWorldWidth)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	P->RacingWidthMode = bWorldWidth ? TEXT("racing_width") : TEXT("lane_ratio");
	P->ApplyRacingWidth();
}

void FTestPlatformHoloHost::OnSelectVehicle(int32 Slot)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Slot < 0 || Slot >= 8)
	{
		return;
	}
	RebuildVehicleCatalog();
	const int32 Mapped = MappedVehicleIndex(Slot);
	if (!VehicleCatalog.IsValidIndex(Mapped))
	{
		return;
	}
	const FString Id = VehicleCatalog[Mapped].Id;
	const bool bInCatalog = P->Api->Vehicles().ContainsByPredicate(
		[&Id](const FVehicleInfo& Vehicle) { return Vehicle.Id == Id; });
	if (!bInCatalog)
	{
		P->SetStatus(FString::Printf(TEXT("后端目录里没有车型 %s"), *Id), true);
		return;
	}
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		PerVehicleEgoConfigs.Add(P->Config.EgoBlueprint, P->Config.EgoCustom);
	}
	P->Config.EgoBlueprint = Id;
	RestoreVehicleConfigForCurrentBlueprint();
	P->RebuildVehicles();
	P->RebuildSummary();
	PostEgoCustomization();
	if (bVehicleCustomizeMode)
	{
		RebuildVehicleCustomizerContent();
	}
}

namespace
{
	const TCHAR* const BuiltInWeatherLabels[4] = {
		TEXT("晴 · 正午"), TEXT("多云 · 正午"), TEXT("暴雨 · 正午"), TEXT("晴 · 黄昏") };

	/** Crisp vector chevron avoiding Unicode glyph fallback gaps across fonts. */
	class SHoloChevron final : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SHoloChevron) {}
			SLATE_ATTRIBUTE(bool, IsUp)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			IsUp = InArgs._IsUp;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(10.f, 6.f);
		}

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
			const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
			int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
		{
			const FVector2f S(AllottedGeometry.GetLocalSize());
			const bool bUp = IsUp.Get(false);
			const float YTop = bUp ? (S.Y * 0.78f) : (S.Y * 0.22f);
			const float YMid = bUp ? (S.Y * 0.22f) : (S.Y * 0.78f);
			TArray<FVector2f> Pts;
			Pts.Add(FVector2f(S.X * 0.12f, YTop));
			Pts.Add(FVector2f(S.X * 0.50f, YMid));
			Pts.Add(FVector2f(S.X * 0.88f, YTop));
			FSlateDrawElement::MakeLines(
				OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(),
				Pts, ESlateDrawEffect::None,
				FLinearColor(0.56f, 0.78f, 0.90f, 1.f), true, 1.5f);
			return LayerId + 1;
		}

	private:
		TAttribute<bool> IsUp;
	};
}

void FTestPlatformHoloHost::BuildWeatherControls(SCanvas& Canvas)
{
	LoadCustomWeatherPresets();
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

	// 1) 预设下拉触发按钮（位于 03 标题右侧）
	static const TSharedRef<FSlateBrush> DropdownBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.02f, 0.11f, 0.19f, 0.90f), 3.f,
		FLinearColor(0.133f, 0.827f, 0.933f, 0.90f), 1.1f);
	Canvas.AddSlot()
		.Position(FVector2D(HoloGeo::WeatherPresetDropdown.X, HoloGeo::WeatherPresetDropdown.Y))
		.Size(FVector2D(HoloGeo::WeatherPresetDropdown.W, HoloGeo::WeatherPresetDropdown.H))
		[
			SNew(SBorder)
			.BorderImage(&DropdownBrush.Get())
			.Padding(0.f)
			[
				SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(10.f, 0.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Pinned->ToggleWeatherMenu();
					}
					return FReply::Handled();
				})
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 12.f))
						.ColorAndOpacity_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
							{
								return FSlateColor(Pinned->IsCustomWeatherEditable()
									? FLinearColor(0.984f, 0.749f, 0.141f, 1.f)
									: FLinearColor(0.133f, 0.827f, 0.933f, 1.f));
							}
							return FSlateColor(FLinearColor::White);
						})
						.Text_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
							{
								return Pinned->GetCurrentWeatherLabel();
							}
							return FText::FromString(TEXT("晴 · 正午"));
						})
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SHoloChevron)
						.IsUp_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
							{
								return Pinned->IsWeatherMenuOpen();
							}
							return false;
						})
					]
				]
			]
		];

	// 2) 自定义名称输入框（仅在「自定义」且未保存时启用）
	static const TSharedRef<FSlateBrush> InputEnabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.02f, 0.10f, 0.18f, 0.92f), 3.f,
		FLinearColor(0.133f, 0.827f, 0.933f, 0.95f), 1.15f);
	static const TSharedRef<FSlateBrush> InputDisabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.02f, 0.06f, 0.11f, 0.60f), 3.f,
		FLinearColor(0.24f, 0.34f, 0.44f, 0.55f), 1.0f);
	static const FEditableTextBoxStyle InputStyle = []()
	{
		FSlateBrush Clear;
		Clear.DrawAs = ESlateBrushDrawType::NoDrawType;
		FTextBlockStyle Txt = FCoreStyle::Get().GetWidgetStyle<FTextBlockStyle>("NormalText");
		Txt.SetFont(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 11.5f));
		return FEditableTextBoxStyle()
			.SetBackgroundImageNormal(Clear)
			.SetBackgroundImageHovered(Clear)
			.SetBackgroundImageFocused(Clear)
			.SetBackgroundImageReadOnly(Clear)
			.SetBackgroundColor(FLinearColor::Transparent)
			.SetPadding(FMargin(8.f, 2.f))
			.SetTextStyle(Txt)
			.SetForegroundColor(FSlateColor(FLinearColor(0.92f, 0.97f, 1.f, 1.f)))
			.SetFocusedForegroundColor(FSlateColor(FLinearColor::White))
			.SetReadOnlyForegroundColor(FSlateColor(FLinearColor(0.42f, 0.52f, 0.62f, 0.70f)));
	}();

	Canvas.AddSlot()
		.Position(FVector2D(HoloGeo::WeatherCustomName.X, HoloGeo::WeatherCustomName.Y))
		.Size(FVector2D(HoloGeo::WeatherCustomName.W, HoloGeo::WeatherCustomName.H))
		[
			SNew(SBorder)
			.BorderImage_Lambda([HostWeak]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
				{
					return Pinned->IsCustomWeatherEditable()
						? &InputEnabledBrush.Get()
						: &InputDisabledBrush.Get();
				}
				return &InputDisabledBrush.Get();
			})
			.VAlign(VAlign_Center)
			.Padding(0.f)
			[
				SAssignNew(WeatherNameInput, SEditableTextBox)
				.Style(&InputStyle)
				.HintText(FText::FromString(TEXT("自定义状态可命名...")))
				.IsEnabled_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
					return Pinned.IsValid() && Pinned->IsCustomWeatherEditable();
				})
				.IsReadOnly_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
					return !Pinned.IsValid() || !Pinned->IsCustomWeatherEditable();
				})
				.OnTextChanged_Lambda([HostWeak](const FText& NewText)
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Pinned->OnCustomWeatherNameChanged(NewText);
					}
				})
				.OnTextCommitted_Lambda([HostWeak](const FText&, ETextCommit::Type CommitType)
				{
					if (CommitType == ETextCommit::OnEnter)
					{
						if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
						{
							Pinned->OnConfirmCustomWeather();
						}
					}
				})
			]
		];

	// 3) 确认保存按钮（仅在「自定义」状态时亮起并可点击）
	static const TSharedRef<FSlateBrush> ConfirmEnabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.08f, 0.34f, 0.44f, 0.92f), 3.f,
		FLinearColor(0.22f, 0.90f, 1.f, 0.98f), 1.2f);
	static const TSharedRef<FSlateBrush> ConfirmDisabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.03f, 0.08f, 0.14f, 0.55f), 3.f,
		FLinearColor(0.24f, 0.34f, 0.44f, 0.50f), 1.0f);

	Canvas.AddSlot()
		.Position(FVector2D(HoloGeo::WeatherCustomConfirm.X, HoloGeo::WeatherCustomConfirm.Y))
		.Size(FVector2D(HoloGeo::WeatherCustomConfirm.W, HoloGeo::WeatherCustomConfirm.H))
		[
			SNew(SBorder)
			.BorderImage_Lambda([HostWeak]()
			{
				TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
				return (Pinned.IsValid() && Pinned->IsCustomWeatherEditable())
					? &ConfirmEnabledBrush.Get()
					: &ConfirmDisabledBrush.Get();
			})
			.Padding(0.f)
			[
				SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(0.f))
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				.IsEnabled_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
					return Pinned.IsValid() && Pinned->IsCustomWeatherEditable();
				})
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Pinned->OnConfirmCustomWeather();
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("确认")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 12.f))
					.Justification(ETextJustify::Center)
					.ColorAndOpacity_Lambda([HostWeak]()
					{
						TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
						return FSlateColor((Pinned.IsValid() && Pinned->IsCustomWeatherEditable())
							? FLinearColor(0.95f, 0.99f, 1.f, 1.f)
							: FLinearColor(0.40f, 0.50f, 0.60f, 0.65f));
					})
				]
			]
		];

	// 3b) 删除已保存自定义预设按钮（仅在选中已保存的自定义预设时亮玫红可点，内置预设不可删）
	static const TSharedRef<FSlateBrush> DeleteEnabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.36f, 0.08f, 0.14f, 0.92f), 3.f,
		FLinearColor(0.96f, 0.30f, 0.42f, 0.98f), 1.2f);
	static const TSharedRef<FSlateBrush> DeleteDisabledBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.03f, 0.08f, 0.14f, 0.55f), 3.f,
		FLinearColor(0.24f, 0.34f, 0.44f, 0.50f), 1.0f);

	Canvas.AddSlot()
		.Position(FVector2D(HoloGeo::WeatherCustomDelete.X, HoloGeo::WeatherCustomDelete.Y))
		.Size(FVector2D(HoloGeo::WeatherCustomDelete.W, HoloGeo::WeatherCustomDelete.H))
		[
			SNew(SBorder)
			.BorderImage_Lambda([HostWeak]()
			{
				TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
				return (Pinned.IsValid() && Pinned->IsCustomWeatherDeletable())
					? &DeleteEnabledBrush.Get()
					: &DeleteDisabledBrush.Get();
			})
			.Padding(0.f)
			[
				SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(0.f))
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				.Cursor_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
					return (Pinned.IsValid() && Pinned->IsCustomWeatherDeletable())
						? EMouseCursor::Hand
						: EMouseCursor::Default;
				})
				.IsEnabled_Lambda([HostWeak]()
				{
					TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
					return Pinned.IsValid() && Pinned->IsCustomWeatherDeletable();
				})
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Pinned->OnDeleteCustomWeather();
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("删除")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 12.f))
					.Justification(ETextJustify::Center)
					.ColorAndOpacity_Lambda([HostWeak]()
					{
						TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin();
						return FSlateColor((Pinned.IsValid() && Pinned->IsCustomWeatherDeletable())
							? FLinearColor(1.0f, 0.89f, 0.91f, 1.f)
							: FLinearColor(0.40f, 0.50f, 0.60f, 0.65f));
					})
				]
			]
		];

	// 4) 实时天气球叠加层（静态底座烤在 T_HoloWeather 贴图里，这里画动态进度弧/太阳/云雨雾沙与角度读数）
	{
		const FHoloRect DomeRect = HoloGeo::WeatherSolarDome;
		TSharedRef<SHoloSolarDome> SolarDome = SNew(SHoloSolarDome).Host(HostWeak);
		RegisterAnimated(SolarDome);
		Canvas.AddSlot()
			.Position(FVector2D(DomeRect.X, DomeRect.Y))
			.Size(FVector2D(DomeRect.W, DomeRect.H))
			[
				SolarDome
			];
		TSharedRef<STextBlock> AngleText = SNew(STextBlock)
			.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 12.5f))
			.Justification(ETextJustify::Center)
			.Visibility(EVisibility::HitTestInvisible)
			.ColorAndOpacity(FLinearColor(0.984f, 0.749f, 0.141f, 1.f))
			.ShadowOffset(FVector2D(0.f, 1.f))
			.ShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.85f))
			.Text(FText::FromString(TEXT("0°")));
		SetSolarAngleText(AngleText);
		static const TSharedRef<FSlateBrush> AnglePlateBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor(0.02f, 0.055f, 0.11f, 0.68f), 3.f,
			FLinearColor(0.f, 0.f, 0.f, 0.f), 0.f);
		Canvas.AddSlot()
			.Position(FVector2D(DomeRect.X + 81.f, DomeRect.Y + 91.f))
			.Size(FVector2D(50.f, 17.f))
			[
				SNew(SBorder)
				.BorderImage(&AnglePlateBrush.Get())
				.Padding(FMargin(0.f))
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					AngleText
				]
			];
	}
}

void FTestPlatformHoloHost::BuildWeatherPopup(SCanvas& Canvas)
{
	static const TSharedRef<FSlateBrush> PopupBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.02f, 0.08f, 0.15f, 0.97f), 4.f,
		FLinearColor(0.133f, 0.827f, 0.933f, 0.95f), 1.3f);

	constexpr float PopupRegionH = 440.f;
	const float PopupX = HoloGeo::WeatherPresetDropdown.X;
	const float PopupTop = HoloGeo::WeatherPresetDropdown.Y - 4.f - PopupRegionH;
	const float PopupW = FMath::Max(164.f, HoloGeo::WeatherPresetDropdown.W);

	SAssignNew(WeatherMenuList, SVerticalBox);
	SAssignNew(WeatherMenuPopup, SBox)
		.WidthOverride(PopupW)
		.HeightOverride(PopupRegionH)
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Visibility(EVisibility::Collapsed)
		[
			SNew(SBox)
			.WidthOverride(PopupW)
			[
				SNew(SBorder)
				.BorderImage(&PopupBrush.Get())
				.Padding(FMargin(4.f, 5.f))
				[
					WeatherMenuList.ToSharedRef()
				]
			]
		];

	Canvas.AddSlot()
		.Position(FVector2D(PopupX, PopupTop))
		.Size(FVector2D(PopupW, PopupRegionH))
		[
			WeatherMenuPopup.ToSharedRef()
		];
	RebuildWeatherMenuItems();
}

void FTestPlatformHoloHost::RebuildWeatherMenuItems()
{
	if (!WeatherMenuList.IsValid())
	{
		return;
	}
	WeatherMenuList->ClearChildren();
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

	static const TSharedRef<FSlateBrush> DotActiveBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.133f, 0.827f, 0.933f, 1.f), 4.f,
		FLinearColor(0.65f, 0.96f, 1.f, 0.9f), 0.8f);
	static const TSharedRef<FSlateBrush> DotIdleBrush = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor(0.02f, 0.08f, 0.14f, 0.4f), 4.f,
		FLinearColor(0.35f, 0.48f, 0.60f, 0.7f), 1.0f);

	auto AddMenuRow = [this, HostWeak](const FString& Label, bool bActive,
		TFunction<void(FTestPlatformHoloHost&)> Action, int32 DeletableSavedIndex = INDEX_NONE)
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			[
				SNew(SButton)
				.ButtonStyle(&HoloHotspotStyle())
				.ContentPadding(FMargin(8.f, 4.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, Action]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
					{
						Action(*Pinned);
					}
					return FReply::Handled();
				})
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 7.f, 0.f))
					[
						SNew(SBox)
						.WidthOverride(7.f)
						.HeightOverride(7.f)
						[
							SNew(SBorder)
							.BorderImage(bActive ? &DotActiveBrush.Get() : &DotIdleBrush.Get())
							.Padding(0.f)
						]
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(Label))
						.Font(MakeHoloFont(EHoloFontRole::Sans, bActive ? FName("Bold") : FName("Regular"), 12.f))
						.ColorAndOpacity(bActive
							? FLinearColor(0.133f, 0.827f, 0.933f, 1.f)
							: FLinearColor(0.82f, 0.91f, 0.98f, 1.f))
					]
				]
			];

		if (DeletableSavedIndex != INDEX_NONE)
		{
			Row->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(2.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton)
					.ButtonStyle(&HoloHotspotStyle())
					.ContentPadding(FMargin(5.f, 2.f))
					.Cursor(EMouseCursor::Hand)
					.ToolTipText(FText::FromString(TEXT("删除该自定义气象预设")))
					.OnClicked_Lambda([HostWeak, DeletableSavedIndex]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
						{
							Pinned->OnDeleteSavedWeatherPreset(DeletableSavedIndex);
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("×")))
						.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Bold"), 12.f))
						.ColorAndOpacity(FLinearColor(0.98f, 0.56f, 0.64f, 0.92f))
					]
				];
		}

		WeatherMenuList->AddSlot()
			.AutoHeight()
			.Padding(FMargin(0.f, 1.f))
			[
				Row
			];
	};

	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	const FString CurrentId = P.IsValid() ? P->Config.WeatherId : FString();
	const bool bCustomSel = P.IsValid() && P->IsCustomWeatherSelected();

	for (int32 i = 0; i < 4; ++i)
	{
		const bool bAct = !bCustomSel && (CurrentId == WeatherPresetIds[i]);
		AddMenuRow(BuiltInWeatherLabels[i], bAct, [i](FTestPlatformHoloHost& H) { H.OnSelectBuiltInWeather(i); });
	}
	for (int32 s = 0; s < CustomWeatherPresets.Num(); ++s)
	{
		const bool bAct = bCustomSel && ActiveCustomPresetName == CustomWeatherPresets[s].Name;
		AddMenuRow(CustomWeatherPresets[s].Name, bAct, [s](FTestPlatformHoloHost& H) { H.OnSelectSavedWeatherPreset(s); }, s);
	}
	const bool bRawCustom = bCustomSel && ActiveCustomPresetName.IsEmpty();
	AddMenuRow(TEXT("自定义"), bRawCustom, [](FTestPlatformHoloHost& H) { H.OnSelectCustomWeatherMode(); });
}

FText FTestPlatformHoloHost::GetCurrentWeatherLabel() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return FText::FromString(TEXT("晴 · 正午"));
	}
	if (P->IsCustomWeatherSelected())
	{
		if (!ActiveCustomPresetName.IsEmpty())
		{
			return FText::FromString(ActiveCustomPresetName);
		}
		return FText::FromString(TEXT("自定义"));
	}
	for (int32 i = 0; i < UE_ARRAY_COUNT(WeatherPresetIds); ++i)
	{
		if (P->Config.WeatherId == WeatherPresetIds[i])
		{
			return FText::FromString(BuiltInWeatherLabels[i]);
		}
	}
	const FString LiveName = WeatherName(P->Config.WeatherId);
	return FText::FromString(LiveName.IsEmpty() || LiveName == TEXT("—") ? TEXT("晴 · 正午") : LiveName);
}

bool FTestPlatformHoloHost::IsCustomWeatherEditable() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	return P.IsValid() && P->IsCustomWeatherSelected() && ActiveCustomPresetName.IsEmpty();
}

bool FTestPlatformHoloHost::IsCustomWeatherDeletable() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	return P.IsValid() && P->IsCustomWeatherSelected() && !ActiveCustomPresetName.IsEmpty();
}

void FTestPlatformHoloHost::ToggleWeatherMenu()
{
	bWeatherMenuOpen = !bWeatherMenuOpen;
	if (bWeatherMenuOpen)
	{
		RebuildWeatherMenuItems();
	}
	if (WeatherMenuPopup.IsValid())
	{
		WeatherMenuPopup->SetVisibility(bWeatherMenuOpen ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::CloseWeatherMenu()
{
	if (!bWeatherMenuOpen)
	{
		return;
	}
	bWeatherMenuOpen = false;
	if (WeatherMenuPopup.IsValid())
	{
		WeatherMenuPopup->SetVisibility(EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::OnSelectWeatherPreset(int32 Index)
{
	if (Index >= 0 && Index < UE_ARRAY_COUNT(WeatherPresetIds))
	{
		OnSelectBuiltInWeather(Index);
	}
	else if (Index == UE_ARRAY_COUNT(WeatherPresetIds))
	{
		OnSelectCustomWeatherMode();
	}
}

void FTestPlatformHoloHost::OnSelectBuiltInWeather(int32 Index)
{
	CloseWeatherMenu();
	ActiveCustomPresetName.Reset();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Index >= 0 && Index < UE_ARRAY_COUNT(WeatherPresetIds))
	{
		P->SelectWeather(FString(WeatherPresetIds[Index]));
	}
}

void FTestPlatformHoloHost::OnSelectCustomWeatherMode()
{
	CloseWeatherMenu();
	ActiveCustomPresetName.Reset();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	P->SelectWeather(P->CustomWeatherId());
}

void FTestPlatformHoloHost::OnSelectSavedWeatherPreset(int32 SavedIndex)
{
	CloseWeatherMenu();
	if (!CustomWeatherPresets.IsValidIndex(SavedIndex))
	{
		return;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	const FCustomWeatherPreset& Preset = CustomWeatherPresets[SavedIndex];
	ActiveCustomPresetName = Preset.Name;
	P->SelectWeather(P->CustomWeatherId());
	for (const auto& KV : Preset.Values)
	{
		if (const FWeatherParam* Param = FindWeatherParam(*KV.Key))
		{
			P->SetCustomWeatherValue(*Param, KV.Value);
		}
	}
	P->CommitCustomWeather();
}

void FTestPlatformHoloHost::OnCustomWeatherNameChanged(const FText& NewText)
{
	PendingCustomWeatherName = NewText.ToString();
}

void FTestPlatformHoloHost::OnConfirmCustomWeather()
{
	if (!IsCustomWeatherEditable())
	{
		return;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	const FString Trimmed = PendingCustomWeatherName.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		StatusMessage = TEXT("请先输入自定义气象名称");
		StatusMessageUntil = FPlatformTime::Seconds() + 4.0;
		return;
	}
	FCustomWeatherPreset Entry;
	Entry.Name = Trimmed;
	for (int32 i = 0; i < UE_ARRAY_COUNT(WeatherSliderKeys); ++i)
	{
		if (const FWeatherParam* Param = FindWeatherParam(WeatherSliderKeys[i]))
		{
			Entry.Values.Add(FString(WeatherSliderKeys[i]), P->CustomWeatherValue(*Param));
		}
	}
	int32 ExistingIdx = INDEX_NONE;
	for (int32 i = 0; i < CustomWeatherPresets.Num(); ++i)
	{
		if (CustomWeatherPresets[i].Name == Trimmed)
		{
			ExistingIdx = i;
			break;
		}
	}
	if (ExistingIdx != INDEX_NONE)
	{
		CustomWeatherPresets[ExistingIdx] = MoveTemp(Entry);
	}
	else
	{
		CustomWeatherPresets.Add(MoveTemp(Entry));
	}
	SaveCustomWeatherPresets();
	ActiveCustomPresetName = Trimmed;
	PendingCustomWeatherName.Reset();
	if (WeatherNameInput.IsValid())
	{
		WeatherNameInput->SetText(FText::GetEmpty());
	}
	P->CommitCustomWeather();
	RebuildWeatherMenuItems();
	StatusMessage = FString::Printf(TEXT("已保存自定义气象预设：%s"), *Trimmed);
	StatusMessageUntil = FPlatformTime::Seconds() + 4.0;
}

void FTestPlatformHoloHost::OnDeleteCustomWeather()
{
	if (!IsCustomWeatherDeletable())
	{
		return;
	}
	for (int32 i = 0; i < CustomWeatherPresets.Num(); ++i)
	{
		if (CustomWeatherPresets[i].Name == ActiveCustomPresetName)
		{
			OnDeleteSavedWeatherPreset(i);
			return;
		}
	}
}

void FTestPlatformHoloHost::OnDeleteSavedWeatherPreset(int32 SavedIndex)
{
	if (!CustomWeatherPresets.IsValidIndex(SavedIndex))
	{
		return;
	}
	const FString RemovedName = CustomWeatherPresets[SavedIndex].Name;
	const bool bWasActive = (ActiveCustomPresetName == RemovedName);
	CustomWeatherPresets.RemoveAt(SavedIndex);
	SaveCustomWeatherPresets();
	if (bWasActive)
	{
		ActiveCustomPresetName.Reset();
		if (TSharedPtr<STestPlatformUI> P = Panel.Pin(); P.IsValid() && P->IsBackendReady())
		{
			P->SelectWeather(FString(WeatherPresetIds[0]));
		}
	}
	RebuildWeatherMenuItems();
	StatusMessage = FString::Printf(TEXT("已删除自定义气象预设：%s"), *RemovedName);
	StatusMessageUntil = FPlatformTime::Seconds() + 4.0;
}

void FTestPlatformHoloHost::LoadCustomWeatherPresets()
{
	if (bCustomWeatherPresetsLoaded)
	{
		return;
	}
	bCustomWeatherPresetsLoaded = true;
	const FString FilePath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("custom_weather_presets.json"));
	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *FilePath))
	{
		return;
	}
	TArray<TSharedPtr<FJsonValue>> Arr;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (!FJsonSerializer::Deserialize(Reader, Arr))
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& Val : Arr)
	{
		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (!Val.IsValid() || !Val->TryGetObject(ObjPtr) || !ObjPtr || !(*ObjPtr).IsValid())
		{
			continue;
		}
		FCustomWeatherPreset Item;
		if (!(*ObjPtr)->TryGetStringField(TEXT("name"), Item.Name) || Item.Name.IsEmpty())
		{
			continue;
		}
		const TSharedPtr<FJsonObject>* ValsPtr = nullptr;
		if ((*ObjPtr)->TryGetObjectField(TEXT("values"), ValsPtr) && ValsPtr && (*ValsPtr).IsValid())
		{
			for (const auto& Pair : (*ValsPtr)->Values)
			{
				double Num = 0.0;
				if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(Num))
				{
					Item.Values.Add(FString(Pair.Key), static_cast<float>(Num));
				}
			}
		}
		CustomWeatherPresets.Add(MoveTemp(Item));
	}
}

void FTestPlatformHoloHost::SaveCustomWeatherPresets() const
{
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FCustomWeatherPreset& Item : CustomWeatherPresets)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), Item.Name);
		TSharedRef<FJsonObject> Vals = MakeShared<FJsonObject>();
		for (const auto& Pair : Item.Values)
		{
			Vals->SetNumberField(Pair.Key, Pair.Value);
		}
		Obj->SetObjectField(TEXT("values"), Vals);
		Arr.Add(MakeShared<FJsonValueObject>(Obj));
	}
	FString OutStr;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
	if (FJsonSerializer::Serialize(Arr, Writer))
	{
		const FString FilePath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("custom_weather_presets.json"));
		FFileHelper::SaveStringToFile(OutStr, *FilePath);
	}
}

void FTestPlatformHoloHost::OnResetWeather()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	ActiveCustomPresetName.Reset();
	P->SelectWeather(P->CustomWeatherId());
	P->ResetCustomWeatherParams();
}

void FTestPlatformHoloHost::OnWeatherSliderMoved(int32 Slider, float Fraction)
{
	CloseWeatherMenu();
	ActiveCustomPresetName.Reset();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Slider < 0 || Slider >= UE_ARRAY_COUNT(WeatherSliderKeys))
	{
		return;
	}
	const FWeatherParam* Param = FindWeatherParam(WeatherSliderKeys[Slider]);
	if (Param == nullptr)
	{
		return;
	}
	if (!P->IsCustomWeatherSelected())
	{
		// Tweaking a slider while a built-in preset is active promotes the
		// panel to custom, seeded with the preset's own values so untouched
		// sliders keep showing what the preset applied.
		const FString PresetId = P->Config.WeatherId;
		P->SelectWeather(P->CustomWeatherId());
		if (const FWeatherPresetDisplay* Preset = FindWeatherPresetDisplay(PresetId))
		{
			for (int32 j = 0; j < UE_ARRAY_COUNT(WeatherSliderKeys); ++j)
			{
				if (const FWeatherParam* ParamJ = FindWeatherParam(WeatherSliderKeys[j]))
				{
					float PresetValue = 0.f;
					if (FindWeatherPresetParamValue(*Preset, ParamJ->Key, PresetValue))
					{
						P->SetCustomWeatherValue(*ParamJ, PresetValue);
					}
				}
			}
			if (const FWeatherParam* AltParam = FindWeatherParam(TEXT("sun_altitude_angle")))
			{
				float AltValue = 0.f;
				if (FindWeatherPresetParamValue(*Preset, AltParam->Key, AltValue))
				{
					P->SetCustomWeatherValue(*AltParam, AltValue);
				}
			}
		}
	}
	const float Value = FMath::Lerp(Param->Min, Param->Max, FMath::Clamp(Fraction, 0.f, 1.f));
	P->SetCustomWeatherValue(*Param, Value);
}

void FTestPlatformHoloHost::OnWeatherSliderReleased(int32 Slider)
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->CommitCustomWeather();
	}
}

void FTestPlatformHoloHost::OnSelectAlgorithm(int32 Row)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Row < 0 || Row >= UE_ARRAY_COUNT(AlgorithmIds))
	{
		return;
	}
	P->Config.AlgoId = AlgorithmIds[Row];
	P->SyncAlgoParamsToSchema();
	P->RebuildAgent();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnSelectBehavior(int32 Index)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	const FAlgoParam* Param = FindAlgoParam(TEXT("behavior"));
	if (Param == nullptr || Param->Type != TEXT("enum"))
	{
		return;
	}
	if (!Param->Options.IsValidIndex(Index))
	{
		return;
	}
	// The option comes from the schema, never from a hard-coded value: a backend
	// that renames or reorders the enum still lands on the right one.
	P->SetParamString(*Param, Param->Options[Index].Value);
	P->RebuildAgent();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnCycleNumberParam(const FString& Key)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	const FAlgoParam* Param = FindAlgoParam(Key);
	if (Param == nullptr || Param->Type != TEXT("number"))
	{
		return;
	}
	const float Current = ResolvedNumber(*Param);
	const float Step = Param->Step > 0.f ? Param->Step : 1.f;
	float Next = Current + Step;
	if (Param->bHasRange && Next > Param->Max + KINDA_SMALL_NUMBER)
	{
		Next = Param->Min;
	}
	P->SetParamNumber(*Param, Next);
	P->RebuildAgent();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnToggleBoolParam(const FString& Key)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	const FAlgoParam* Param = FindAlgoParam(Key);
	if (Param == nullptr || Param->Type != TEXT("bool"))
	{
		return;
	}
	P->SetParamBool(*Param, !ResolvedBool(*Param));
	P->RebuildAgent();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnSelectTraffic(int32 Index)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Index < 0 || Index >= UE_ARRAY_COUNT(TrafficIds))
	{
		return;
	}
	P->Config.TrafficId = TrafficIds[Index];
	P->RebuildRunSettings();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnViewportPan(const FVector2D& CursorDelta)
{
	if (IsConfigCockpitHidden())
	{
		return;
	}
	if (bVehicleCustomizeMode && !IsLiveVehicleInspectAvailable())
	{
		OfflineShowcaseFrame = FMath::Fmod(OfflineShowcaseFrame + CursorDelta.X * 0.0025f + 1.f, 1.f);
		return;
	}
	// Only the free 3D band reaches this: the shell swallows the drag that
	// starts on a card, so the map is steered by the band and by nothing
	// else. The log line is the evidence of that.
	UE_LOG(LogTestPlatformHolo, Log,
		TEXT("cockpit: pan (%.1f,%.1f) from the free 3D band"), CursorDelta.X, CursorDelta.Y);
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnPan)
		{
			P->OnPan(CursorDelta);
		}
	}
}

void FTestPlatformHoloHost::OnViewportZoom(float WheelDelta)
{
	if (IsConfigCockpitHidden())
	{
		return;
	}
	// Same boundary as the pan: the wheel only steers the map from inside
	// the free 3D band.
	UE_LOG(LogTestPlatformHolo, Log,
		TEXT("cockpit: zoom (%.1f) from the free 3D band"), WheelDelta);
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnZoom)
		{
			P->OnZoom(WheelDelta);
		}
	}
}

void FTestPlatformHoloHost::OnViewportReset()
{
	if (IsConfigCockpitHidden())
	{
		return;
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnResetView)
		{
			P->OnResetView();
		}
	}
}

// ---------------------------------------------------------------------- //
// automation
// ---------------------------------------------------------------------- //

void FTestPlatformHoloHost::DumpStateToLog()
{
	// Refresh first: the caller has usually just invoked an action and wants the
	// state that action produced, not the state of the previous frame.
	RefreshTexts();

	UE_LOG(LogTestPlatformHolo, Log,
		TEXT("cockpit dump: shell=%s widget=%s textblocks=%d panel=%s"),
		Shell.IsValid() ? TEXT("yes") : TEXT("no"),
		HoloWidget.IsValid() ? TEXT("yes") : TEXT("no"),
		TextBlocks.Num(),
		Panel.IsValid() ? TEXT("yes") : TEXT("no"));

	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("cockpit dump: backendReady=%d warning=%d session='%s' status='%s'"),
			P->IsBackendReady() ? 1 : 0,
			IsStatusWarning() ? 1 : 0,
			*P->SessionId,
			*GetStatusLine());
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("cockpit dump: map='%s' route='%s' showRoute=%d width=%.2f mode='%s' renderer='%s' ego='%s' weather='%s' algo='%s' traffic='%s'"),
			*P->Config.MapId,
			*P->Config.RoutePresetId,
			P->bShowRoute ? 1 : 0,
			P->RacingWidthM,
			*P->RacingWidthMode,
			*P->RendererValue,
			*P->Config.EgoBlueprint,
			*P->Config.WeatherId,
			*P->Config.AlgoId,
			*P->Config.TrafficId);
	}

	for (int32 Slider = 0; Slider < UE_ARRAY_COUNT(WeatherSliderKeys); ++Slider)
	{
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("cockpit dump: slider %d (%s) fraction=%.3f"),
			Slider, WeatherSliderKeys[Slider], GetWeatherSliderFraction(Slider));
	}

	TArray<int32> Indices;
	TextCache.GetKeys(Indices);
	Indices.Sort();
	for (const int32 Index : Indices)
	{
		const int32* Emphasis = EmphasisCache.Find(Index);
		const bool* bVisible = VisibilityCache.Find(Index);
		const FString& Text = *TextCache.Find(Index);
		UE_LOG(LogTestPlatformHolo, Log,
			TEXT("cockpit dump: T%03d emphasis=%d visible=%d text='%s'"),
			Index,
			Emphasis != nullptr ? *Emphasis : -1,
			bVisible != nullptr ? (*bVisible ? 1 : 0) : -1,
			*Text);
	}
}

// ---------------------------------------------------------------------- //
// 02 vehicle customizer workbench (covers 02+03 while active)
// ---------------------------------------------------------------------- //

namespace
{
	/** Standard drop shadow for runtime text over dark frosted glass (#020812 α 0.85, offset 0,1.5). */
	static FLinearColor HoloTextShadowColor()
	{
		return HoloHex(2, 8, 18, 0.85f);
	}

	static FVector2D HoloTextShadowOffset()
	{
		return FVector2D(0.f, 1.5f);
	}

	/** Sleek holographic parameter slider matching 03/环境与气象控制仓's glowing ring knob. */
	class SHoloParamSlider final : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SHoloParamSlider)
			: _AccentColor(HoloHex(34, 211, 238, 1.f))
		{}
			SLATE_ATTRIBUTE(float, Fraction)
			SLATE_ARGUMENT(FLinearColor, AccentColor)
			SLATE_ARGUMENT(TFunction<void(float)>, OnChanged)
			SLATE_ARGUMENT(TFunction<void(float)>, OnCommitted)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			FractionAttr = InArgs._Fraction;
			AccentColor = InArgs._AccentColor;
			OnChanged = InArgs._OnChanged;
			OnCommitted = InArgs._OnCommitted;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(140.f, 22.f);
		}

		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
			const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
			const FWidgetStyle&, bool) const override
		{
			const FVector2f Size(AllottedGeometry.GetLocalSize());
			const float Frac = FMath::Clamp(FractionAttr.Get(0.f), 0.f, 1.f);
			const float Pad = 9.f;
			const float TrackW = FMath::Max(1.f, Size.X - Pad * 2.f);
			const float Cy = Size.Y * 0.5f;
			const float TrackH = 4.f;
			const float FillW = TrackW * Frac;
			const float ThumbX = Pad + FillW;

			const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");

			// Recessed obsidian track base + subtle top rim
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(TrackW, TrackH),
					FSlateLayoutTransform(FVector2f(Pad, Cy - TrackH * 0.5f))),
				White, ESlateDrawEffect::None, HoloHex(5, 16, 28, 0.96f));
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(FVector2f(TrackW, 1.f),
					FSlateLayoutTransform(FVector2f(Pad, Cy - TrackH * 0.5f))),
				White, ESlateDrawEffect::None, HoloHex(34, 211, 238, 0.22f));

			// Soft outer glow + crisp accent fill
			if (FillW > 0.5f)
			{
				FLinearColor GlowCol = AccentColor;
				GlowCol.A = 0.24f;
				FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
					AllottedGeometry.ToPaintGeometry(FVector2f(FillW, TrackH + 6.f),
						FSlateLayoutTransform(FVector2f(Pad, Cy - (TrackH + 6.f) * 0.5f))),
					White, ESlateDrawEffect::None, GlowCol);
				FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 2,
					AllottedGeometry.ToPaintGeometry(FVector2f(FillW, TrackH),
						FSlateLayoutTransform(FVector2f(Pad, Cy - TrackH * 0.5f))),
					White, ESlateDrawEffect::None, AccentColor);
			}

			// Circular glowing holographic ring thumb (matching 03 SHoloSlider)
			const bool bActive = bDragging || bHovered;
			const float HaloD = bActive ? 22.f : 18.f;
			const float RingD = bActive ? 12.5f : 11.f;
			const float CoreD = 4.5f;
			static const TSharedRef<FSlateBrush> HaloIdle = MakeShared<FSlateRoundedBoxBrush>(
				FLinearColor::White, 9.f, FVector2f(18.f, 18.f));
			static const TSharedRef<FSlateBrush> HaloAct = MakeShared<FSlateRoundedBoxBrush>(
				FLinearColor::White, 11.f, FVector2f(22.f, 22.f));
			static const TSharedRef<FSlateBrush> RingIdle = MakeShared<FSlateRoundedBoxBrush>(
				FLinearColor::White, 5.5f, FVector2f(11.f, 11.f));
			static const TSharedRef<FSlateBrush> RingAct = MakeShared<FSlateRoundedBoxBrush>(
				FLinearColor::White, 6.25f, FVector2f(12.5f, 12.5f));
			static const TSharedRef<FSlateBrush> CoreBrush = MakeShared<FSlateRoundedBoxBrush>(
				FLinearColor::White, 2.25f, FVector2f(4.5f, 4.5f));

			FLinearColor HaloCol = AccentColor;
			HaloCol.A = bActive ? 0.42f : 0.28f;
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 3,
				AllottedGeometry.ToPaintGeometry(FVector2f(HaloD, HaloD),
					FSlateLayoutTransform(FVector2f(ThumbX - HaloD * 0.5f, Cy - HaloD * 0.5f))),
				bActive ? &HaloAct.Get() : &HaloIdle.Get(), ESlateDrawEffect::None, HaloCol);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 4,
				AllottedGeometry.ToPaintGeometry(FVector2f(RingD, RingD),
					FSlateLayoutTransform(FVector2f(ThumbX - RingD * 0.5f, Cy - RingD * 0.5f))),
				bActive ? &RingAct.Get() : &RingIdle.Get(), ESlateDrawEffect::None, AccentColor);
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 5,
				AllottedGeometry.ToPaintGeometry(FVector2f(CoreD, CoreD),
					FSlateLayoutTransform(FVector2f(ThumbX - CoreD * 0.5f, Cy - CoreD * 0.5f))),
				&CoreBrush.Get(), ESlateDrawEffect::None, HoloHex(4, 16, 30, 1.f));

			return LayerId + 6;
		}

		virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (Event.GetEffectingButton() != EKeys::LeftMouseButton)
			{
				return FReply::Unhandled();
			}
			bDragging = true;
			const float F = ComputeFraction(Geometry, Event);
			if (OnChanged) { OnChanged(F); }
			return FReply::Handled().CaptureMouse(SharedThis(this));
		}

		virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (!bDragging)
			{
				return FReply::Unhandled();
			}
			const float F = ComputeFraction(Geometry, Event);
			if (OnChanged) { OnChanged(F); }
			return FReply::Handled();
		}

		virtual FReply OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (!bDragging || Event.GetEffectingButton() != EKeys::LeftMouseButton)
			{
				return FReply::Unhandled();
			}
			bDragging = false;
			const float F = ComputeFraction(Geometry, Event);
			if (OnChanged) { OnChanged(F); }
			if (OnCommitted) { OnCommitted(F); }
			return FReply::Handled().ReleaseMouseCapture();
		}

		virtual void OnMouseEnter(const FGeometry&, const FPointerEvent&) override { bHovered = true; }
		virtual void OnMouseLeave(const FPointerEvent&) override { bHovered = false; }
		virtual FCursorReply OnCursorQuery(const FGeometry&, const FPointerEvent&) const override
		{
			return FCursorReply::Cursor(EMouseCursor::Hand);
		}

	private:
		float ComputeFraction(const FGeometry& Geometry, const FPointerEvent& Event) const
		{
			const FVector2D Local = Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
			const float Pad = 9.f;
			const float TrackW = FMath::Max(1.f, Geometry.GetLocalSize().X - Pad * 2.f);
			return FMath::Clamp((float(Local.X) - Pad) / TrackW, 0.f, 1.f);
		}

		TAttribute<float> FractionAttr;
		FLinearColor AccentColor;
		TFunction<void(float)> OnChanged;
		TFunction<void(float)> OnCommitted;
		bool bDragging = false;
		bool bHovered = false;
	};

	const FButtonStyle& HoloCustomChipIdleStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(7, 20, 36, 0.90f), 2.5f,
			HoloHex(34, 211, 238, 0.24f), 1.f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(11, 35, 58, 0.96f), 2.5f,
			HoloHex(56, 224, 248, 0.68f), 1.f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& HoloCustomChipActiveStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(10, 48, 72, 0.94f), 2.5f,
			HoloHex(34, 211, 238, 0.92f), 1.15f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(14, 62, 92, 0.98f), 2.5f,
			HoloHex(125, 244, 255, 1.0f), 1.25f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& HoloCustomAmberActiveStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(48, 30, 8, 0.94f), 2.5f,
			HoloHex(251, 191, 36, 0.94f), 1.15f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(64, 40, 10, 0.98f), 2.5f,
			HoloHex(253, 224, 71, 1.0f), 1.25f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& HoloCustomPrimaryCtaStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(10, 58, 82, 0.96f), 2.5f,
			HoloHex(45, 212, 191, 0.96f), 1.3f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(15, 78, 108, 1.0f), 2.5f,
			HoloHex(165, 243, 252, 1.0f), 1.4f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}

	/** Frameless HUD tab styles (matching cockpit top-left header tabs + 2.5px cyan underline). */
	const FButtonStyle& HoloCustomTabIdleStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor(0.f, 0.f, 0.f, 0.f), 2.f,
			FLinearColor(0.f, 0.f, 0.f, 0.f), 0.f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(11, 36, 58, 0.52f), 2.f,
			HoloHex(34, 211, 238, 0.24f), 0.8f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& HoloCustomTabActiveStyle()
	{
		static const TSharedRef<FSlateBrush> Norm = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(10, 44, 68, 0.56f), 2.f,
			HoloHex(34, 211, 238, 0.22f), 0.8f);
		static const TSharedRef<FSlateBrush> Hov = MakeShared<FSlateRoundedBoxBrush>(
			HoloHex(13, 54, 82, 0.68f), 2.f,
			HoloHex(56, 224, 248, 0.36f), 0.8f);
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(*Norm); S.SetHovered(*Hov); S.SetPressed(*Hov);
			S.SetNormalPadding(FMargin(0.f)); S.SetPressedPadding(FMargin(0.f));
			return S;
		}();
		return Style;
	}
}

bool FTestPlatformHoloHost::IsLiveVehicleInspectAvailable() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid())
	{
		return false;
	}
	return P->Api->IsCarlaConnected() && P->Session.State == TEXT("preview");
}

namespace
{
	void RgbToHsv(const FColor& C, float& OutH, float& OutS, float& OutV)
	{
		const float R = float(C.R) / 255.f;
		const float G = float(C.G) / 255.f;
		const float B = float(C.B) / 255.f;
		const float MaxC = FMath::Max3(R, G, B);
		const float MinC = FMath::Min3(R, G, B);
		const float Delta = MaxC - MinC;
		OutV = MaxC;
		OutS = (MaxC > 1e-5f) ? (Delta / MaxC) : 0.f;
		if (Delta <= 1e-5f)
		{
			OutH = 0.f;
		}
		else if (MaxC == R)
		{
			OutH = 60.f * FMath::Fmod((G - B) / Delta + 6.f, 6.f);
		}
		else if (MaxC == G)
		{
			OutH = 60.f * ((B - R) / Delta + 2.f);
		}
		else
		{
			OutH = 60.f * ((R - G) / Delta + 4.f);
		}
	}

	FColor HsvToSrgb(float H, float S, float V)
	{
		H = FMath::Fmod(FMath::Fmod(H, 360.f) + 360.f, 360.f);
		S = FMath::Clamp(S, 0.f, 1.f);
		V = FMath::Clamp(V, 0.f, 1.f);
		const float C = V * S;
		const float X = C * (1.f - FMath::Abs(FMath::Fmod(H / 60.f, 2.f) - 1.f));
		const float M = V - C;
		float R = 0.f, G = 0.f, B = 0.f;
		if (H < 60.f)       { R = C; G = X; B = 0.f; }
		else if (H < 120.f) { R = X; G = C; B = 0.f; }
		else if (H < 180.f) { R = 0.f; G = C; B = X; }
		else if (H < 240.f) { R = 0.f; G = X; B = C; }
		else if (H < 300.f) { R = X; G = 0.f; B = C; }
		else                { R = C; G = 0.f; B = X; }
		return FColor(
			uint8(FMath::Clamp(FMath::RoundToInt((R + M) * 255.f), 0, 255)),
			uint8(FMath::Clamp(FMath::RoundToInt((G + M) * 255.f), 0, 255)),
			uint8(FMath::Clamp(FMath::RoundToInt((B + M) * 255.f), 0, 255)),
			255);
	}

	/**
	 * Interactive 2D HSV color palette (SV gradient square + vertical Hue rainbow bar).
	 * Pure Slate OnPaint — zero textures/UObjects. Dragging previews at 60 FPS and
	 * mouse-release commits the paint change to CARLA.
	 */
	class SHoloColorPalette final : public SLeafWidget
	{
	public:
		DECLARE_DELEGATE_TwoParams(FOnColorChanged, FColor /*NewColor*/, bool /*bCommit*/);

		SLATE_BEGIN_ARGS(SHoloColorPalette)
			: _InitialColor(FColor(28, 178, 224, 255))
		{}
			SLATE_ARGUMENT(FColor, InitialColor)
			SLATE_EVENT(FOnColorChanged, OnColorChanged)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			OnColorChanged = InArgs._OnColorChanged;
			SetColor(InArgs._InitialColor);
		}

		void SetColor(const FColor& C)
		{
			float NewH = 0.f, NewS = 0.f, NewV = 0.f;
			RgbToHsv(C, NewH, NewS, NewV);
			// Preserve existing Hue when color is near achromatic so dragging to white/black doesn't jump Hue to 0.
			if (NewS > 0.01f)
			{
				Hue = NewH;
			}
			Sat = NewS;
			Val = NewV;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(260.f, 94.f);
		}

		virtual int32 OnPaint(
			const FPaintArgs& Args, const FGeometry& AllottedGeometry,
			const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
			int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
		{
			const FVector2D Size = AllottedGeometry.GetLocalSize();
			if (Size.X < 40.f || Size.Y < 20.f)
			{
				return LayerId;
			}
			const float HueW = 16.f;
			const float Gap = 8.f;
			const float SvW = FMath::Max(20.f, Size.X - HueW - Gap);
			const float H = Size.Y;
			const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");

			// 1) SV 2D gradient grid (20 x 12 cells)
			constexpr int32 Nx = 20;
			constexpr int32 Ny = 12;
			const float CellW = SvW / float(Nx);
			const float CellH = H / float(Ny);
			for (int32 iy = 0; iy < Ny; ++iy)
			{
				const float V = 1.f - (float(iy) + 0.5f) / float(Ny);
				for (int32 ix = 0; ix < Nx; ++ix)
				{
					const float S = (float(ix) + 0.5f) / float(Nx);
					const FColor CellC = HsvToSrgb(Hue, S, V);
					FSlateDrawElement::MakeBox(
						OutDrawElements, LayerId,
						AllottedGeometry.ToPaintGeometry(
							FVector2f(CellW + 0.6f, CellH + 0.6f),
							FSlateLayoutTransform(FVector2f(float(ix) * CellW, float(iy) * CellH))),
						White, ESlateDrawEffect::None,
						FLinearColor::FromSRGBColor(CellC));
				}
			}

			// 2) Vertical Hue rainbow bar (24 bands)
			constexpr int32 NHue = 24;
			const float BandH = H / float(NHue);
			const float HueX = SvW + Gap;
			for (int32 i = 0; i < NHue; ++i)
			{
				const float BandHue = (float(i) + 0.5f) / float(NHue) * 360.f;
				const FColor BandC = HsvToSrgb(BandHue, 1.f, 1.f);
				FSlateDrawElement::MakeBox(
					OutDrawElements, LayerId,
					AllottedGeometry.ToPaintGeometry(
						FVector2f(HueW, BandH + 0.6f),
						FSlateLayoutTransform(FVector2f(HueX, float(i) * BandH))),
					White, ESlateDrawEffect::None,
					FLinearColor::FromSRGBColor(BandC));
			}

			// 3) Thin cyan borders around SV square & Hue bar
			const FLinearColor BorderC = FLinearColor::FromSRGBColor(FColor(34, 211, 238, 130));
			auto DrawRectBorder = [&](float X, float Y, float W, float RH)
			{
				TArray<FVector2D> Pts = {
					FVector2D(X, Y), FVector2D(X + W, Y),
					FVector2D(X + W, Y + RH), FVector2D(X, Y + RH), FVector2D(X, Y)
				};
				FSlateDrawElement::MakeLines(
					OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(),
					Pts, ESlateDrawEffect::None, BorderC, true, 1.f);
			};
			DrawRectBorder(0.f, 0.f, SvW, H);
			DrawRectBorder(HueX, 0.f, HueW, H);

			// 4) SV crosshair reticle
			const float Cx = FMath::Clamp(Sat, 0.f, 1.f) * SvW;
			const float Cy = (1.f - FMath::Clamp(Val, 0.f, 1.f)) * H;
			FSlateDrawElement::MakeBox(
				OutDrawElements, LayerId + 2,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(10.f, 10.f),
					FSlateLayoutTransform(FVector2f(Cx - 5.f, Cy - 5.f))),
				White, ESlateDrawEffect::None,
				FLinearColor(0.02f, 0.04f, 0.08f, 0.92f));
			FSlateDrawElement::MakeBox(
				OutDrawElements, LayerId + 3,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(6.f, 6.f),
					FSlateLayoutTransform(FVector2f(Cx - 3.f, Cy - 3.f))),
				White, ESlateDrawEffect::None,
				FLinearColor::White);

			// 5) Hue bar handle
			const float Hy = FMath::Clamp(Hue / 360.f, 0.f, 1.f) * H;
			FSlateDrawElement::MakeBox(
				OutDrawElements, LayerId + 2,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(HueW + 4.f, 5.f),
					FSlateLayoutTransform(FVector2f(HueX - 2.f, Hy - 2.5f))),
				White, ESlateDrawEffect::None,
				FLinearColor::White);

			return LayerId + 4;
		}

		virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
		{
			if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
			{
				return FReply::Unhandled();
			}
			const FVector2D Local = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
			const FVector2D Size = MyGeometry.GetLocalSize();
			const float SvW = FMath::Max(20.f, Size.X - 24.f);
			DragMode = (Local.X >= SvW + 4.f) ? 2 : 1;
			UpdateFromLocal(Local, Size, /*bCommit=*/false);
			return FReply::Handled().CaptureMouse(SharedThis(this));
		}

		virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
		{
			if (DragMode == 0 || !HasMouseCapture())
			{
				return FReply::Unhandled();
			}
			UpdateFromLocal(MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition()),
				MyGeometry.GetLocalSize(), /*bCommit=*/false);
			return FReply::Handled();
		}

		virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
		{
			if (DragMode == 0 || !HasMouseCapture())
			{
				return FReply::Unhandled();
			}
			UpdateFromLocal(MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition()),
				MyGeometry.GetLocalSize(), /*bCommit=*/true);
			DragMode = 0;
			return FReply::Handled().ReleaseMouseCapture();
		}

	private:
		void UpdateFromLocal(const FVector2D& Local, const FVector2D& Size, bool bCommit)
		{
			const float SvW = FMath::Max(20.f, Size.X - 24.f);
			const float H = FMath::Max(1.f, Size.Y);
			if (DragMode == 1)
			{
				Sat = FMath::Clamp(Local.X / SvW, 0.f, 1.f);
				Val = FMath::Clamp(1.f - Local.Y / H, 0.f, 1.f);
			}
			else if (DragMode == 2)
			{
				Hue = FMath::Clamp(Local.Y / H, 0.f, 0.999f) * 360.f;
			}
			Invalidate(EInvalidateWidgetReason::Paint);
			if (OnColorChanged.IsBound())
			{
				OnColorChanged.Execute(HsvToSrgb(Hue, Sat, Val), bCommit);
			}
		}

		float Hue = 192.f;
		float Sat = 0.85f;
		float Val = 0.88f;
		int32 DragMode = 0; // 0=none, 1=SV, 2=Hue
		FOnColorChanged OnColorChanged;
	};

	TSharedRef<FJsonObject> SerializeEgoCustomConfig(const FEgoCustomConfig& C)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("use_custom_color"), C.bUseCustomColor);
		Obj->SetNumberField(TEXT("r"), C.PaintColor.R);
		Obj->SetNumberField(TEXT("g"), C.PaintColor.G);
		Obj->SetNumberField(TEXT("b"), C.PaintColor.B);
		Obj->SetNumberField(TEXT("light_mask"), double(C.LightMask));
		Obj->SetNumberField(TEXT("door_mask"), double(C.DoorMask));
		Obj->SetNumberField(TEXT("preview_steer_deg"), C.PreviewSteerDeg);
		Obj->SetBoolField(TEXT("custom_physics"), C.bCustomPhysics);
		Obj->SetNumberField(TEXT("max_torque"), C.MaxTorque);
		Obj->SetNumberField(TEXT("max_rpm"), C.MaxRPM);
		Obj->SetNumberField(TEXT("differential_type"), C.DifferentialType);
		Obj->SetNumberField(TEXT("front_rear_split"), C.FrontRearSplit);
		Obj->SetBoolField(TEXT("use_automatic_gears"), C.bUseAutomaticGears);
		Obj->SetNumberField(TEXT("final_ratio"), C.FinalRatio);
		Obj->SetNumberField(TEXT("gear_change_time"), C.GearChangeTime);
		Obj->SetNumberField(TEXT("mass"), C.Mass);
		Obj->SetNumberField(TEXT("drag_coefficient"), C.DragCoefficient);
		Obj->SetNumberField(TEXT("downforce_coefficient"), C.DownforceCoefficient);
		Obj->SetNumberField(TEXT("com_x"), C.CenterOfMassX);
		Obj->SetNumberField(TEXT("com_z"), C.CenterOfMassZ);
		Obj->SetNumberField(TEXT("friction_multiplier"), C.FrictionMultiplier);
		Obj->SetNumberField(TEXT("max_steer_angle"), C.MaxSteerAngle);
		Obj->SetNumberField(TEXT("max_brake_torque"), C.MaxBrakeTorque);
		Obj->SetBoolField(TEXT("abs_enabled"), C.bAbsEnabled);
		Obj->SetBoolField(TEXT("tc_enabled"), C.bTractionControlEnabled);
		Obj->SetBoolField(TEXT("sweep_wheel_collision"), C.bUseSweepWheelCollision);
		Obj->SetBoolField(TEXT("sticky_control"), C.bStickyControl);
		Obj->SetBoolField(TEXT("terramechanics"), C.bTerramechanics);
		Obj->SetBoolField(TEXT("ros2_ackermann"), C.bRos2Ackermann);
		Obj->SetBoolField(TEXT("ros2_autoware"), C.bRos2Autoware);
		Obj->SetBoolField(TEXT("custom_ackermann"), C.bCustomAckermann);
		Obj->SetNumberField(TEXT("speed_kp"), C.SpeedKp);
		Obj->SetNumberField(TEXT("speed_ki"), C.SpeedKi);
		Obj->SetNumberField(TEXT("speed_kd"), C.SpeedKd);
		Obj->SetNumberField(TEXT("accel_kp"), C.AccelKp);
		Obj->SetNumberField(TEXT("accel_ki"), C.AccelKi);
		Obj->SetNumberField(TEXT("accel_kd"), C.AccelKd);
		return Obj;
	}

	FEgoCustomConfig DeserializeEgoCustomConfig(const TSharedPtr<FJsonObject>& Obj)
	{
		FEgoCustomConfig C;
		if (!Obj.IsValid())
		{
			return C;
		}
		auto GetF = [&](const TCHAR* K, float& Out)
		{
			double V = 0.0;
			if (Obj->TryGetNumberField(K, V)) { Out = float(V); }
		};
		auto GetB = [&](const TCHAR* K, bool& Out)
		{
			bool V = false;
			if (Obj->TryGetBoolField(K, V)) { Out = V; }
		};
		GetB(TEXT("use_custom_color"), C.bUseCustomColor);
		double R = C.PaintColor.R, G = C.PaintColor.G, B = C.PaintColor.B;
		Obj->TryGetNumberField(TEXT("r"), R);
		Obj->TryGetNumberField(TEXT("g"), G);
		Obj->TryGetNumberField(TEXT("b"), B);
		C.PaintColor = FColor(
			uint8(FMath::Clamp(FMath::RoundToInt(R), 0, 255)),
			uint8(FMath::Clamp(FMath::RoundToInt(G), 0, 255)),
			uint8(FMath::Clamp(FMath::RoundToInt(B), 0, 255)),
			255);
		double LM = 0.0, DM = 0.0, Diff = C.DifferentialType;
		if (Obj->TryGetNumberField(TEXT("light_mask"), LM)) { C.LightMask = uint32(LM); }
		if (Obj->TryGetNumberField(TEXT("door_mask"), DM)) { C.DoorMask = uint32(DM); }
		if (Obj->TryGetNumberField(TEXT("differential_type"), Diff)) { C.DifferentialType = FMath::Clamp(FMath::RoundToInt(Diff), 1, 3); }
		GetF(TEXT("preview_steer_deg"), C.PreviewSteerDeg);
		GetB(TEXT("custom_physics"), C.bCustomPhysics);
		GetF(TEXT("max_torque"), C.MaxTorque);
		GetF(TEXT("max_rpm"), C.MaxRPM);
		GetF(TEXT("front_rear_split"), C.FrontRearSplit);
		GetB(TEXT("use_automatic_gears"), C.bUseAutomaticGears);
		GetF(TEXT("final_ratio"), C.FinalRatio);
		GetF(TEXT("gear_change_time"), C.GearChangeTime);
		GetF(TEXT("mass"), C.Mass);
		GetF(TEXT("drag_coefficient"), C.DragCoefficient);
		GetF(TEXT("downforce_coefficient"), C.DownforceCoefficient);
		GetF(TEXT("com_x"), C.CenterOfMassX);
		GetF(TEXT("com_z"), C.CenterOfMassZ);
		GetF(TEXT("friction_multiplier"), C.FrictionMultiplier);
		GetF(TEXT("max_steer_angle"), C.MaxSteerAngle);
		GetF(TEXT("max_brake_torque"), C.MaxBrakeTorque);
		GetB(TEXT("abs_enabled"), C.bAbsEnabled);
		GetB(TEXT("tc_enabled"), C.bTractionControlEnabled);
		GetB(TEXT("sweep_wheel_collision"), C.bUseSweepWheelCollision);
		GetB(TEXT("sticky_control"), C.bStickyControl);
		GetB(TEXT("terramechanics"), C.bTerramechanics);
		GetB(TEXT("ros2_ackermann"), C.bRos2Ackermann);
		GetB(TEXT("ros2_autoware"), C.bRos2Autoware);
		GetB(TEXT("custom_ackermann"), C.bCustomAckermann);
		GetF(TEXT("speed_kp"), C.SpeedKp);
		GetF(TEXT("speed_ki"), C.SpeedKi);
		GetF(TEXT("speed_kd"), C.SpeedKd);
		GetF(TEXT("accel_kp"), C.AccelKp);
		GetF(TEXT("accel_ki"), C.AccelKi);
		GetF(TEXT("accel_kd"), C.AccelKd);
		return C;
	}

	const FEditableTextBoxStyle& HoloNumericInputStyle()
	{
		static const TSharedRef<FSlateBrush> IdleBg = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::FromSRGBColor(FColor(5, 13, 26, 235)), 3.f,
			FLinearColor::FromSRGBColor(FColor(34, 211, 238, 95)), 1.0f);
		static const TSharedRef<FSlateBrush> FocusBg = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::FromSRGBColor(FColor(7, 20, 38, 250)), 3.f,
			FLinearColor::FromSRGBColor(FColor(56, 232, 255, 230)), 1.3f);
		static FEditableTextBoxStyle Style;
		static bool bInit = false;
		if (!bInit)
		{
			bInit = true;
			Style = FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox");
			Style.SetBackgroundImageNormal(IdleBg.Get());
			Style.SetBackgroundImageHovered(FocusBg.Get());
			Style.SetBackgroundImageFocused(FocusBg.Get());
			Style.SetBackgroundImageReadOnly(IdleBg.Get());
			Style.SetForegroundColor(FSlateColor(FLinearColor::FromSRGBColor(FColor(232, 248, 255, 255))));
			Style.SetFocusedForegroundColor(FSlateColor(FLinearColor::FromSRGBColor(FColor(244, 252, 255, 255))));
			Style.SetPadding(FMargin(4.f, 2.f));
		}
		return Style;
	}
}

void FTestPlatformHoloHost::LoadEgoCustomProfiles()
{
	if (bEgoProfilesLoaded)
	{
		return;
	}
	bEgoProfilesLoaded = true;
	const FString FilePath = FPaths::Combine(
		FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("ego_custom_profiles.json"));
	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *FilePath))
	{
		return;
	}
	TSharedPtr<FJsonObject> Root;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return;
	}
	const TSharedPtr<FJsonObject>* PerVehPtr = nullptr;
	if (Root->TryGetObjectField(TEXT("per_vehicle"), PerVehPtr) && PerVehPtr && (*PerVehPtr).IsValid())
	{
		for (const auto& Pair : (*PerVehPtr)->Values)
		{
			const TSharedPtr<FJsonObject>* EntryPtr = nullptr;
			if (Pair.Value.IsValid() && Pair.Value->TryGetObject(EntryPtr) && EntryPtr && (*EntryPtr).IsValid())
			{
				const FString KeyStr(Pair.Key);
				PerVehicleEgoConfigs.Add(KeyStr, DeserializeEgoCustomConfig(*EntryPtr));
				FString ActiveName;
				if ((*EntryPtr)->TryGetStringField(TEXT("active_preset"), ActiveName) && !ActiveName.IsEmpty())
				{
					PerVehicleActivePresetName.Add(KeyStr, ActiveName);
				}
			}
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* PresetsArr = nullptr;
	if (Root->TryGetArrayField(TEXT("presets"), PresetsArr) && PresetsArr)
	{
		for (const TSharedPtr<FJsonValue>& Val : *PresetsArr)
		{
			const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
			if (!Val.IsValid() || !Val->TryGetObject(ObjPtr) || !ObjPtr || !(*ObjPtr).IsValid())
			{
				continue;
			}
			FCustomEgoPreset Preset;
			if (!(*ObjPtr)->TryGetStringField(TEXT("name"), Preset.Name) || Preset.Name.IsEmpty())
			{
				continue;
			}
			const TSharedPtr<FJsonObject>* CfgPtr = nullptr;
			if ((*ObjPtr)->TryGetObjectField(TEXT("config"), CfgPtr) && CfgPtr && (*CfgPtr).IsValid())
			{
				Preset.Config = DeserializeEgoCustomConfig(*CfgPtr);
			}
			CustomEgoPresets.Add(MoveTemp(Preset));
		}
	}
}

void FTestPlatformHoloHost::SaveEgoCustomProfiles() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);

	TSharedRef<FJsonObject> PerVeh = MakeShared<FJsonObject>();
	for (const auto& Pair : PerVehicleEgoConfigs)
	{
		TSharedRef<FJsonObject> Entry = SerializeEgoCustomConfig(Pair.Value);
		if (const FString* ActiveName = PerVehicleActivePresetName.Find(Pair.Key))
		{
			if (!ActiveName->IsEmpty())
			{
				Entry->SetStringField(TEXT("active_preset"), *ActiveName);
			}
		}
		PerVeh->SetObjectField(Pair.Key, Entry);
	}
	Root->SetObjectField(TEXT("per_vehicle"), PerVeh);

	TArray<TSharedPtr<FJsonValue>> PresetsArr;
	for (const FCustomEgoPreset& Preset : CustomEgoPresets)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), Preset.Name);
		Obj->SetObjectField(TEXT("config"), SerializeEgoCustomConfig(Preset.Config));
		PresetsArr.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("presets"), PresetsArr);

	FString OutStr;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
	if (FJsonSerializer::Serialize(Root, Writer))
	{
		const FString FilePath = FPaths::Combine(
			FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("ego_custom_profiles.json"));
		FFileHelper::SaveStringToFile(OutStr, *FilePath);
	}
}

void FTestPlatformHoloHost::RestoreVehicleConfigForCurrentBlueprint()
{
	LoadEgoCustomProfiles();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || P->Config.EgoBlueprint.IsEmpty())
	{
		return;
	}
	if (const FEgoCustomConfig* Saved = PerVehicleEgoConfigs.Find(P->Config.EgoBlueprint))
	{
		P->Config.EgoCustom = *Saved;
	}
	else
	{
		P->Config.EgoCustom = FEgoCustomConfig();
	}
}

FString FTestPlatformHoloHost::CurrentVehicleActivePresetName() const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || P->Config.EgoBlueprint.IsEmpty())
	{
		return FString();
	}
	if (const FString* Name = PerVehicleActivePresetName.Find(P->Config.EgoBlueprint))
	{
		return *Name;
	}
	return FString();
}

bool FTestPlatformHoloHost::HasActiveCustomEgoPreset() const
{
	const FString Active = CurrentVehicleActivePresetName();
	if (Active.IsEmpty())
	{
		return false;
	}
	return CustomEgoPresets.ContainsByPredicate(
		[&Active](const FCustomEgoPreset& P) { return P.Name == Active; });
}

void FTestPlatformHoloHost::OnSaveCustomEgoPreset()
{
	LoadEgoCustomProfiles();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	FString Name = PendingCustomEgoPresetName.TrimStartAndEnd();
	if (Name.IsEmpty() && EgoPresetNameInput.IsValid())
	{
		Name = EgoPresetNameInput->GetText().ToString().TrimStartAndEnd();
	}
	if (Name.IsEmpty())
	{
		Name = FString::Printf(TEXT("改装方案 %d"), CustomEgoPresets.Num() + 1);
	}
	FCustomEgoPreset* Existing = CustomEgoPresets.FindByPredicate(
		[&Name](const FCustomEgoPreset& Item) { return Item.Name == Name; });
	if (Existing != nullptr)
	{
		Existing->Config = P->Config.EgoCustom;
	}
	else
	{
		FCustomEgoPreset Item;
		Item.Name = Name;
		Item.Config = P->Config.EgoCustom;
		CustomEgoPresets.Add(MoveTemp(Item));
	}
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		PerVehicleEgoConfigs.Add(P->Config.EgoBlueprint, P->Config.EgoCustom);
		PerVehicleActivePresetName.Add(P->Config.EgoBlueprint, Name);
	}
	PendingCustomEgoPresetName.Reset();
	if (EgoPresetNameInput.IsValid())
	{
		EgoPresetNameInput->SetText(FText::GetEmpty());
	}
	SaveEgoCustomProfiles();
	P->SetStatus(FString::Printf(TEXT("已保存自定义改装方案「%s」"), *Name));
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::OnDeleteCustomEgoPreset(const FString& Name)
{
	LoadEgoCustomProfiles();
	if (Name.IsEmpty())
	{
		return;
	}
	const int32 Removed = CustomEgoPresets.RemoveAll(
		[&Name](const FCustomEgoPreset& Item) { return Item.Name == Name; });
	if (Removed <= 0)
	{
		return;
	}
	for (auto It = PerVehicleActivePresetName.CreateIterator(); It; ++It)
	{
		if (It.Value() == Name)
		{
			It.RemoveCurrent();
		}
	}
	SaveEgoCustomProfiles();
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->SetStatus(FString::Printf(TEXT("已删除自定义改装方案「%s」"), *Name));
	}
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::OnApplyCustomEgoPreset(const FString& Name)
{
	LoadEgoCustomProfiles();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	const FCustomEgoPreset* Found = CustomEgoPresets.FindByPredicate(
		[&Name](const FCustomEgoPreset& Item) { return Item.Name == Name; });
	if (Found == nullptr)
	{
		return;
	}
	P->Config.EgoCustom = Found->Config;
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		PerVehicleActivePresetName.Add(P->Config.EgoBlueprint, Found->Name);
	}
	PostEgoCustomization();
	P->SetStatus(FString::Printf(TEXT("已套用自定义改装方案「%s」"), *Found->Name));
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::ToggleEgoPresetMenu()
{
	bEgoPresetMenuOpen = !bEgoPresetMenuOpen;
	if (bEgoPresetMenuOpen)
	{
		RebuildEgoPresetMenuItems();
	}
	if (EgoPresetMenuPopup.IsValid())
	{
		EgoPresetMenuPopup->SetVisibility(
			bEgoPresetMenuOpen ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::CloseEgoPresetMenu()
{
	if (!bEgoPresetMenuOpen)
	{
		return;
	}
	bEgoPresetMenuOpen = false;
	if (EgoPresetMenuPopup.IsValid())
	{
		EgoPresetMenuPopup->SetVisibility(EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::RebuildEgoPresetMenuItems()
{
	if (!EgoPresetMenuList.IsValid())
	{
		return;
	}
	LoadEgoCustomProfiles();
	EgoPresetMenuList->ClearChildren();
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);
	const FString ActiveName = CurrentVehicleActivePresetName();

	auto AddBuiltInRow = [&](const TCHAR* Label, int32 PresetIdx)
	{
		const bool bActive = (ActiveName == Label);
		EgoPresetMenuList->AddSlot().AutoHeight().Padding(FMargin(2.f, 1.5f))
		[
			SNew(SButton)
			.ButtonStyle(bActive ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
			.ContentPadding(FMargin(8.f, 4.5f))
			.Cursor(EMouseCursor::Hand)
			.OnClicked_Lambda([HostWeak, PresetIdx]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
				{
					H->CloseEgoPresetMenu();
					H->ApplyVehicleTuningPreset(PresetIdx);
				}
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(Label))
				.Font(MakeHoloFont(EHoloFontRole::Sans, bActive ? FName("Bold") : FName("Regular"), 9.5f))
				.ColorAndOpacity(bActive ? HoloHex(244, 252, 255) : HoloHex(200, 232, 246))
			]
		];
	};
	AddBuiltInRow(TEXT("内置 · 原厂均衡"), 0);
	AddBuiltInRow(TEXT("内置 · 赛道运动"), 1);
	AddBuiltInRow(TEXT("内置 · 工程重载"), 2);

	if (CustomEgoPresets.Num() > 0)
	{
		EgoPresetMenuList->AddSlot().AutoHeight().Padding(FMargin(4.f, 4.f))
		[
			SNew(SBox).HeightOverride(1.f)
			[
				SNew(SImage)
				.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.ColorAndOpacity(HoloHex(34, 211, 238, 0.30f))
			]
		];
		for (const FCustomEgoPreset& Preset : CustomEgoPresets)
		{
			const FString PresetName = Preset.Name;
			const bool bActive = (PresetName == ActiveName);
			EgoPresetMenuList->AddSlot().AutoHeight().Padding(FMargin(2.f, 1.5f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					SNew(SButton)
					.ButtonStyle(bActive ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
					.ContentPadding(FMargin(8.f, 4.5f))
					.Cursor(EMouseCursor::Hand)
					.OnClicked_Lambda([HostWeak, PresetName]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->CloseEgoPresetMenu();
							H->OnApplyCustomEgoPreset(PresetName);
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(PresetName))
						.Font(MakeHoloFont(EHoloFontRole::Sans, bActive ? FName("Bold") : FName("Regular"), 9.5f))
						.ColorAndOpacity(bActive ? HoloHex(244, 252, 255) : HoloHex(170, 224, 242))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(3.f, 0.f, 0.f, 0.f))
				[
					SNew(SButton)
					.ButtonStyle(&HoloCustomChipIdleStyle())
					.ContentPadding(FMargin(6.f, 4.5f))
					.Cursor(EMouseCursor::Hand)
					.ToolTipText(FText::FromString(FString::Printf(TEXT("删除方案「%s」"), *PresetName)))
					.OnClicked_Lambda([HostWeak, PresetName]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->CloseEgoPresetMenu();
							H->OnDeleteCustomEgoPreset(PresetName);
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("×")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.f))
						.ColorAndOpacity(HoloHex(248, 102, 126))
					]
				]
			];
		}
	}
}

void FTestPlatformHoloHost::PostEgoCustomization()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	// Always remember the current vehicle's customization independently on disk,
	// even if the simulator is offline or still connecting.
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		LoadEgoCustomProfiles();
		PerVehicleEgoConfigs.Add(P->Config.EgoBlueprint, P->Config.EgoCustom);
		SaveEgoCustomProfiles();
	}
	if (!P->Api.IsValid() || P->SessionId.IsEmpty())
	{
		bEgoPostInFlight = false;
		bEgoPostDirty = false;
		return;
	}
	if (P->Session.State == TEXT("running") || P->Session.State == TEXT("preview_loading"))
	{
		return;
	}
	// Coalesce rapid vehicle/preset clicks so at most one POST /ego is in flight
	// at a time; if the user clicks again mid-flight, flush the latest state on completion.
	if (bEgoPostInFlight)
	{
		bEgoPostDirty = true;
		return;
	}
	bEgoPostInFlight = true;
	bEgoPostDirty = false;
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);
	P->Api->SetEgo(P->SessionId, P->Config, [HostWeak](bool /*bOk*/, const FString&)
	{
		if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
		{
			H->bEgoPostInFlight = false;
			if (H->bEgoPostDirty)
			{
				H->bEgoPostDirty = false;
				H->PostEgoCustomization();
			}
		}
	});
}

void FTestPlatformHoloHost::EnterVehicleCustomizer()
{
	if (bVehicleCustomizeMode)
	{
		return;
	}
	CloseWeatherMenu();
	CloseGlobalPresetPanel();
	bVehicleCustomizeMode = true;
	UE_LOG(LogTestPlatformHolo, Log, TEXT("cockpit: EnterVehicleCustomizer (live3D=%d)"),
		IsLiveVehicleInspectAvailable() ? 1 : 0);
	if (VehicleCustomizeOverlay.IsValid())
	{
		VehicleCustomizeOverlay->SetVisibility(EVisibility::Visible);
	}
	if (VehicleInspectTopBar.IsValid())
	{
		VehicleInspectTopBar->SetVisibility(EVisibility::Visible);
	}
	if (VehicleOfflineShowcase.IsValid())
	{
		VehicleOfflineShowcase->SetVisibility(
			IsLiveVehicleInspectAvailable() ? EVisibility::Collapsed : EVisibility::HitTestInvisible);
	}
	for (TSharedPtr<SWidget>& Arrow : VehicleRingArrows)
	{
		if (Arrow.IsValid())
		{
			Arrow->SetVisibility(EVisibility::Collapsed);
		}
	}
	OfflineShowcaseFrame = 0.f;
	RebuildVehicleCustomizerContent();
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnVehicleInspectMode)
		{
			P->OnVehicleInspectMode(true);
		}
	}
	if (Shell.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetKeyboardFocus(Shell, EFocusCause::SetDirectly);
	}
}

void FTestPlatformHoloHost::ExitVehicleCustomizer()
{
	if (!bVehicleCustomizeMode)
	{
		return;
	}
	CloseEgoPresetMenu();
	bVehicleCustomizeMode = false;
	UE_LOG(LogTestPlatformHolo, Log, TEXT("cockpit: ExitVehicleCustomizer"));
	if (VehicleCustomizeOverlay.IsValid())
	{
		VehicleCustomizeOverlay->SetVisibility(EVisibility::Collapsed);
	}
	if (VehicleInspectTopBar.IsValid())
	{
		VehicleInspectTopBar->SetVisibility(EVisibility::Collapsed);
	}
	if (VehicleOfflineShowcase.IsValid())
	{
		VehicleOfflineShowcase->SetVisibility(EVisibility::Collapsed);
	}
	for (TSharedPtr<SWidget>& Arrow : VehicleRingArrows)
	{
		if (Arrow.IsValid())
		{
			Arrow->SetVisibility(EVisibility::Visible);
		}
	}
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		if (P->OnVehicleInspectMode)
		{
			P->OnVehicleInspectMode(false);
		}
	}
}

void FTestPlatformHoloHost::SetVehicleCustomizerTab(int32 TabIndex)
{
	CloseEgoPresetMenu();
	VehicleCustomizeTab = FMath::Clamp(TabIndex, 0, 3);
	UE_LOG(LogTestPlatformHolo, Log, TEXT("cockpit: SetVehicleCustomizerTab=%d"), VehicleCustomizeTab);
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::StepVehicleInCustomizer(int32 Delta)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	RebuildVehicleCatalog();
	if (VehicleCatalog.Num() == 0)
	{
		return;
	}
	int32 CurIdx = 0;
	for (int32 i = 0; i < VehicleCatalog.Num(); ++i)
	{
		if (VehicleCatalog[i].Id == P->Config.EgoBlueprint)
		{
			CurIdx = i;
			break;
		}
	}
	const int32 N = VehicleCatalog.Num();
	const int32 NextIdx = (((CurIdx + Delta) % N) + N) % N;
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		PerVehicleEgoConfigs.Add(P->Config.EgoBlueprint, P->Config.EgoCustom);
	}
	P->Config.EgoBlueprint = VehicleCatalog[NextIdx].Id;
	RestoreVehicleConfigForCurrentBlueprint();
	P->RebuildVehicles();
	P->RebuildSummary();
	PostEgoCustomization();
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::ApplyVehicleTuningPreset(int32 PresetIndex)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	FEgoCustomConfig& C = P->Config.EgoCustom;
	FString PresetLabel;
	if (PresetIndex == 0) // 内置 · 原厂均衡（全维度原厂）
	{
		C = FEgoCustomConfig();
		PresetLabel = TEXT("内置 · 原厂均衡");
	}
	else if (PresetIndex == 1) // 内置 · 赛道运动（竞速红 + 夜航灯 + 运动动力底盘）
	{
		C = FEgoCustomConfig();
		C.bUseCustomColor = true;
		C.PaintColor = FColor(208, 28, 36, 255); // 竞速红 #D01C24
		C.LightMask = (1u << 0) | (1u << 1);     // 示宽灯 + 近光灯
		C.bCustomPhysics = true;
		C.MaxTorque = 620.f;
		C.MaxRPM = 8000.f;
		C.DifferentialType = 1;
		C.FrontRearSplit = 0.35f;
		C.bUseAutomaticGears = true;
		C.FinalRatio = 4.4f;
		C.GearChangeTime = 0.14f;
		C.Mass = 1380.f;
		C.DragCoefficient = 0.24f;
		C.DownforceCoefficient = 0.85f;
		C.CenterOfMassX = -0.05f;
		C.CenterOfMassZ = -0.18f;
		C.FrictionMultiplier = 1.45f;
		C.MaxSteerAngle = 66.f;
		C.MaxBrakeTorque = 2800.f;
		C.bAbsEnabled = true;
		C.bTractionControlEnabled = true;
		PresetLabel = TEXT("内置 · 赛道运动");
	}
	else if (PresetIndex == 2) // 内置 · 工程重载（烈焰橙 + 特种灯 + 重载底盘与地形力学）
	{
		C = FEgoCustomConfig();
		C.bUseCustomColor = true;
		C.PaintColor = FColor(236, 108, 22, 255); // 烈焰橙 #EC6C16
		C.LightMask = (1u << 0) | (1u << 9);      // 示宽灯 + 特种灯1
		C.bTerramechanics = true;
		C.bCustomPhysics = true;
		C.MaxTorque = 420.f;
		C.MaxRPM = 5200.f;
		C.DifferentialType = 2;
		C.FrontRearSplit = 0.65f;
		C.bUseAutomaticGears = true;
		C.FinalRatio = 3.6f;
		C.GearChangeTime = 0.55f;
		C.Mass = 2600.f;
		C.DragCoefficient = 0.42f;
		C.DownforceCoefficient = 0.15f;
		C.CenterOfMassX = 0.12f;
		C.CenterOfMassZ = 0.15f;
		C.FrictionMultiplier = 0.55f;
		C.MaxSteerAngle = 52.f;
		C.MaxBrakeTorque = 1400.f;
		C.bAbsEnabled = false;
		C.bTractionControlEnabled = false;
		PresetLabel = TEXT("内置 · 工程重载");
	}
	if (!P->Config.EgoBlueprint.IsEmpty() && !PresetLabel.IsEmpty())
	{
		PerVehicleActivePresetName.Add(P->Config.EgoBlueprint, PresetLabel);
	}
	UE_LOG(LogTestPlatformHolo, Log, TEXT("cockpit: ApplyVehicleTuningPreset(%d -> %s)"), PresetIndex, *PresetLabel);
	CloseEgoPresetMenu();
	PostEgoCustomization();
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::ResetVehicleCustomization()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	P->Config.EgoCustom = FEgoCustomConfig();
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		PerVehicleActivePresetName.Remove(P->Config.EgoBlueprint);
	}
	PostEgoCustomization();
	RebuildVehicleCustomizerContent();
}

void FTestPlatformHoloHost::BuildVehicleCustomizer(SCanvas& Canvas)
{
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

	// Load baked 45°-chamfered holographic glass plates (same visual DNA as 01/03/04/05/06)
	SetMapCardBrush(VehicleCustomBgBrush, VehicleCustomBgTex,
		TEXT("/Game/TestPlatform/UI/Holo/Cards/T_HoloVehicleCustom.T_HoloVehicleCustom"),
		FVector2D(1012.f, 384.f));
	SetMapCardBrush(VehicleInspectBarBrush, VehicleInspectBarTex,
		TEXT("/Game/TestPlatform/UI/Holo/Cards/T_HoloInspectBar.T_HoloInspectBar"),
		FVector2D(980.f, 38.f));

	auto MakeVertSep = [](float Height) -> TSharedRef<SWidget>
	{
		return SNew(SBox)
			.WidthOverride(1.f)
			.HeightOverride(Height)
			[
				SNew(SImage)
				.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.ColorAndOpacity(HoloHex(34, 211, 238, 0.28f))
			];
	};

	// ---- 1) Floating top inspect bar inside the 3D viewport (uses baked chamfered plate) ----
	TSharedRef<SWidget> TopBar = SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SImage)
			.Image(&VehicleInspectBarBrush)
		]
		+ SOverlay::Slot()
		.Padding(FMargin(12.f, 0.f, 12.f, 0.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SButton)
				.ButtonStyle(&HoloCustomPrimaryCtaStyle())
				.ContentPadding(FMargin(12.f, 4.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
					{
						H->ExitVehicleCustomizer();
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("← 返回地图鸟瞰")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.5f))
					.ColorAndOpacity(HoloHex(241, 249, 255))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(FMargin(12.f, 0.f))
			[
				MakeVertSep(16.f)
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("3D 主车特写预览 · 拖拽 360° 环绕 · 滚轮缩放 · Esc 返回")))
				.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 10.f))
				.ColorAndOpacity(HoloHex(156, 206, 228, 0.92f))
				.ShadowOffset(HoloTextShadowOffset())
				.ShadowColorAndOpacity(HoloTextShadowColor())
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			[
				SNew(SSpacer)
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("环境光试灯")))
				.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.5f))
				.ColorAndOpacity(HoloHex(126, 168, 194, 0.88f))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 5.f, 0.f))
			[
				SNew(SButton)
				.ButtonStyle(&HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(9.f, 3.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->OnSelectBuiltInWeather(0); }
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("正午")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 9.5f))
					.ColorAndOpacity(HoloHex(212, 236, 248))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 5.f, 0.f))
			[
				SNew(SButton)
				.ButtonStyle(&HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(9.f, 3.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->OnSelectBuiltInWeather(3); }
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("黄昏")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 9.5f))
					.ColorAndOpacity(HoloHex(252, 211, 108))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SButton)
				.ButtonStyle(&HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(9.f, 3.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->OnSelectBuiltInWeather(2); }
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("暴雨")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 9.5f))
					.ColorAndOpacity(HoloHex(125, 224, 248))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				]
			]
		];
	TopBar->SetVisibility(EVisibility::Collapsed);
	VehicleInspectTopBar = TopBar;
	Canvas.AddSlot()
		.Position(FVector2D(444.f, 118.f))
		.Size(FVector2D(980.f, 38.f))
		[
			TopBar
		];

	// ---- 2) Offline 360° turntable showcase fallback (only shown when CARLA is not live) ----
	OfflineShowcaseBrush = *FCoreStyle::Get().GetBrush("WhiteBrush");
	OfflineShowcaseBrush.DrawAs = ESlateBrushDrawType::Image;
	static const TSharedRef<FSlateBrush> ShowcaseCardBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(6, 17, 31, 0.88f), 4.f,
		HoloHex(34, 211, 238, 0.44f), 1.1f);
	static const TSharedRef<FSlateBrush> OfflinePillBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(40, 26, 7, 0.90f), 2.5f,
		HoloHex(251, 191, 36, 0.70f), 1.f);
	TSharedRef<SImage> ShowcaseImg = SNew(SImage)
		.Image(&OfflineShowcaseBrush);
	OfflineShowcaseImage = ShowcaseImg;

	TSharedRef<SWidget> OfflineCard = SNew(SBorder)
		.BorderImage(&ShowcaseCardBrush.Get())
		.Padding(FMargin(18.f, 14.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(425.f)
				.HeightOverride(255.f)
				[
					ShowcaseImg
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Center)
			.Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SBorder)
				.BorderImage(&OfflinePillBrush.Get())
				.Padding(FMargin(12.f, 4.f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("未连接 CARLA 世界 · 当前为 360° 转台示意预览（改装参数已保存，连线后实时同步至 3D 主车）")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.5f))
					.ColorAndOpacity(HoloHex(252, 224, 142))
				]
			]
		];
	OfflineCard->SetVisibility(EVisibility::Collapsed);
	VehicleOfflineShowcase = OfflineCard;
	Canvas.AddSlot()
		.Position(FVector2D(594.f, 248.f))
		.Size(FVector2D(680.f, 366.f))
		[
			OfflineCard
		];

	// ---- 3) Bottom full-width holographic vehicle customizer workbench (covers 02 + 03) ----
	// Outer 45° chamfered glass plate + metallic 02/主车改装 title + header divider are baked in T_HoloVehicleCustom.
	static const TCHAR* const TabTitles[4] = {
		TEXT("外观与灯光"),
		TEXT("动力与传动"),
		TEXT("底盘与轮胎"),
		TEXT("仿真与接口")
	};

	TSharedRef<SHorizontalBox> TabRow = SNew(SHorizontalBox);
	for (int32 t = 0; t < 4; ++t)
	{
		TSharedRef<SWidget> Underline = SNew(SBox)
			.HeightOverride(2.5f)
			[
				SNew(SImage)
				.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.ColorAndOpacity(HoloHex(34, 211, 238, 1.f))
			];
		Underline->SetVisibility(t == 0 ? EVisibility::Visible : EVisibility::Hidden);
		VehicleCustomizeTabIndicators[t] = Underline;

		TSharedRef<SButton> TBtn = SNew(SButton)
			.ButtonStyle(t == 0 ? &HoloCustomTabActiveStyle() : &HoloCustomTabIdleStyle())
			.ContentPadding(FMargin(0.f))
			.Cursor(EMouseCursor::Hand)
			.OnClicked_Lambda([HostWeak, t]()
			{
				if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
				{
					H->SetVehicleCustomizerTab(t);
				}
				return FReply::Handled();
			})
			[
				SNew(SBox)
				.MinDesiredWidth(88.f)
				.HeightOverride(41.f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.FillHeight(1.f)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.Padding(FMargin(10.f, 2.f, 10.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TabTitles[t]))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 11.f))
						.ShadowOffset(HoloTextShadowOffset())
						.ShadowColorAndOpacity(HoloTextShadowColor())
						.ColorAndOpacity_Lambda([HostWeak, t]() -> FSlateColor
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const bool bAct = H.IsValid() && H->VehicleCustomizeTab == t;
							return FSlateColor(bAct
								? HoloHex(242, 250, 255)
								: HoloHex(140, 178, 202, 0.90f));
						})
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						Underline
					]
				]
			];
		VehicleCustomizeTabBtns[t] = TBtn;
		TabRow->AddSlot()
			.AutoWidth()
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(0.f, 0.f, 4.f, 0.f))
			[
				TBtn
			];
	}

	SAssignNew(VehicleCustomizeTitleText, STextBlock)
		.Text(FText::FromString(TEXT("Tesla Model 3")))
		.Font(MakeHoloFont(EHoloFontRole::Display, FName("Bold"), 12.f))
		.ColorAndOpacity(HoloHex(236, 248, 255))
		.ShadowOffset(HoloTextShadowOffset())
		.ShadowColorAndOpacity(HoloTextShadowColor());

	SAssignNew(VehicleCustomizeBodyHost, SBox)
		.Padding(FMargin(14.f, 10.f, 14.f, 11.f));

	TSharedRef<SWidget> Workbench = SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SImage)
			.Image(&VehicleCustomBgBrush)
		]
		+ SOverlay::Slot()
		[
			SNew(SVerticalBox)
			// ---- Header bar (44px high; left 182px clears baked metallic 02/主车改装) ----
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SBox)
				.HeightOverride(44.f)
				.Padding(FMargin(0.f, 0.f, 14.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SBox).WidthOverride(182.f)
					]
					// Quick prev/next car switcher
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(6.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->StepVehicleInCustomizer(-1); }
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("◀")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 8.5f))
							.ColorAndOpacity(HoloHex(103, 224, 248))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(6.f, 0.f, 6.f, 0.f))
					[
						SNew(SBox)
						.MinDesiredWidth(114.f)
						.HAlign(HAlign_Center)
						[
							VehicleCustomizeTitleText.ToSharedRef()
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(6.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->StepVehicleInCustomizer(+1); }
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("▶")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 8.5f))
							.ColorAndOpacity(HoloHex(103, 224, 248))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(11.f, 0.f))
					[
						MakeVertSep(18.f)
					]
					// 4 Category HUD Underline Tabs
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Bottom)
					[
						TabRow
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					[
						SNew(SSpacer)
					]
					// Right actions: reset + done (all presets unified in the preset bar below)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 7.f, 0.f))
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(8.f, 4.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->ResetVehicleCustomization(); }
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("重置")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 10.f))
							.ColorAndOpacity(HoloHex(196, 218, 232))
							.ShadowOffset(HoloTextShadowOffset())
							.ShadowColorAndOpacity(HoloTextShadowColor())
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomPrimaryCtaStyle())
						.ContentPadding(FMargin(13.f, 4.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin()) { H->ExitVehicleCustomizer(); }
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("完成")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.5f))
							.ColorAndOpacity(HoloHex(244, 252, 255))
							.ShadowOffset(HoloTextShadowOffset())
							.ShadowColorAndOpacity(HoloTextShadowColor())
						]
					]
				]
			]
			// ---- Custom Ego Preset Bar (28px, mirrors 03 Weather Preset CRUD) ----
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(14.f, 4.f, 14.f, 0.f))
			[
				SNew(SBox)
				.HeightOverride(26.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("改装方案")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 9.5f))
						.ColorAndOpacity(HoloHex(126, 214, 246))
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						SNew(SBox)
						.WidthOverride(176.f)
						.HeightOverride(24.f)
						[
							SNew(SButton)
							.ButtonStyle(&HoloCustomChipIdleStyle())
							.ContentPadding(FMargin(8.f, 2.f))
							.Cursor(EMouseCursor::Hand)
							.OnClicked_Lambda([HostWeak]()
							{
								if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
								{
									H->ToggleEgoPresetMenu();
								}
								return FReply::Handled();
							})
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot()
								.FillWidth(1.f)
								.VAlign(VAlign_Center)
								[
									SNew(STextBlock)
									.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
									.ColorAndOpacity(HoloHex(228, 246, 255))
									.Text_Lambda([HostWeak]() -> FText
									{
										const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
										if (!H.IsValid()) { return FText::FromString(TEXT("自定义")); }
										const FString Active = H->CurrentVehicleActivePresetName();
										return FText::FromString(Active.IsEmpty() ? TEXT("当前 · 车型独立配置") : Active);
									})
								]
								+ SHorizontalBox::Slot()
								.AutoWidth()
								.VAlign(VAlign_Center)
								.Padding(FMargin(4.f, 0.f, 0.f, 0.f))
								[
									SNew(SHoloChevron)
									.IsUp_Lambda([HostWeak]()
									{
										const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
										return H.IsValid() && H->IsEgoPresetMenuOpen();
									})
								]
							]
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						SNew(SBox)
						.WidthOverride(196.f)
						.HeightOverride(24.f)
						[
							SAssignNew(EgoPresetNameInput, SEditableTextBox)
							.Style(&HoloNumericInputStyle())
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
							.HintText(FText::FromString(TEXT("输入自定义方案名…")))
							.OnTextChanged_Lambda([HostWeak](const FText& NewText)
							{
								if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
								{
									H->PendingCustomEgoPresetName = NewText.ToString();
								}
							})
							.OnTextCommitted_Lambda([HostWeak](const FText&, ETextCommit::Type CommitType)
							{
								if (CommitType == ETextCommit::OnEnter)
								{
									if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
									{
										H->OnSaveCustomEgoPreset();
									}
								}
							})
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 5.f, 0.f))
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipActiveStyle())
						.ContentPadding(FMargin(10.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.ToolTipText(FText::FromString(TEXT("将当前车辆改装参数保存为自定义方案")))
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->OnSaveCustomEgoPreset();
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("保存")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 9.f))
							.ColorAndOpacity(HoloHex(242, 252, 255))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(10.f, 3.f))
						.Cursor(EMouseCursor::Hand)
						.IsEnabled_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							return H.IsValid() && H->HasActiveCustomEgoPreset();
						})
						.ToolTipText(FText::FromString(TEXT("删除当前选中的自定义改装方案")))
						.OnClicked_Lambda([HostWeak]()
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->OnDeleteCustomEgoPreset(H->CurrentVehicleActivePresetName());
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("删除")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 9.f))
							.ColorAndOpacity_Lambda([HostWeak]() -> FSlateColor
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const bool bCanDel = H.IsValid() && H->HasActiveCustomEgoPreset();
								return FSlateColor(bCanDel ? HoloHex(252, 112, 134) : HoloHex(112, 138, 156, 0.60f));
							})
						]
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					[
						SNew(SSpacer)
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("每辆车独立记忆 · 自动持久化")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
						.ColorAndOpacity(HoloHex(116, 174, 198, 0.85f))
						.ShadowOffset(HoloTextShadowOffset())
						.ShadowColorAndOpacity(HoloTextShadowColor())
					]
				]
			]
			// ---- Tab Body ----
			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			[
				VehicleCustomizeBodyHost.ToSharedRef()
			]
		];

	Workbench->SetVisibility(EVisibility::Collapsed);
	VehicleCustomizeOverlay = Workbench;
	// Covers the combined 02 Pedestal (y=678..880) + 03 Weather (y=902..1058) footprint cleanly
	Canvas.AddSlot()
		.Position(FVector2D(428.f, 674.f))
		.Size(FVector2D(1012.f, 384.f))
		[
			Workbench
		];

	// In-canvas Ego Preset dropdown popup (replaces OS-window SComboButton so scaling & clicks
	// inside SScaleBox stay 100% crisp and deterministic, matching WeatherMenuPopup).
	static const TSharedRef<FSlateBrush> EgoMenuBg = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor::FromSRGBColor(FColor(5, 13, 26, 250)), 4.f,
		FLinearColor::FromSRGBColor(FColor(34, 211, 238, 175)), 1.1f);
	SAssignNew(EgoPresetMenuList, SVerticalBox);
	SAssignNew(EgoPresetMenuPopup, SBox)
		.WidthOverride(200.f)
		.HeightOverride(260.f)
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Top)
		.Visibility(EVisibility::Collapsed)
		[
			SNew(SBox)
			.WidthOverride(200.f)
			[
				SNew(SBorder)
				.BorderImage(&EgoMenuBg.Get())
				.Padding(FMargin(4.f, 5.f))
				[
					EgoPresetMenuList.ToSharedRef()
				]
			]
		];
	Canvas.AddSlot()
		.Position(FVector2D(498.f, 750.f))
		.Size(FVector2D(200.f, 260.f))
		[
			EgoPresetMenuPopup.ToSharedRef()
		];
	RebuildEgoPresetMenuItems();
}

void FTestPlatformHoloHost::RebuildVehicleCustomizerContent()
{
	if (!VehicleCustomizeBodyHost.IsValid())
	{
		return;
	}
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);
	FEgoCustomConfig& Custom = P->Config.EgoCustom;

	// Sync frameless HUD tab styles + 2.5px glowing cyan bottom underlines
	for (int32 t = 0; t < 4; ++t)
	{
		const bool bAct = (VehicleCustomizeTab == t);
		if (VehicleCustomizeTabBtns[t].IsValid())
		{
			VehicleCustomizeTabBtns[t]->SetButtonStyle(
				bAct ? &HoloCustomTabActiveStyle() : &HoloCustomTabIdleStyle());
		}
		if (VehicleCustomizeTabIndicators[t].IsValid())
		{
			VehicleCustomizeTabIndicators[t]->SetVisibility(
				bAct ? EVisibility::Visible : EVisibility::Hidden);
		}
	}

	// Sync vehicle title & offline turntable texture
	const FString VehName = VehicleName(P->Config.EgoBlueprint);
	if (VehicleCustomizeTitleText.IsValid())
	{
		VehicleCustomizeTitleText->SetText(FText::FromString(VehName));
	}
	RebuildVehicleCatalog();
	for (const FVehicleCatalogEntry& Entry : VehicleCatalog)
	{
		if (Entry.Id == P->Config.EgoBlueprint && Entry.TexIndex >= 0
			&& Entry.TexIndex < UE_ARRAY_COUNT(VehicleTextures) && VehicleTextures[Entry.TexIndex].IsValid())
		{
			OfflineShowcaseBrush.SetResourceObject(VehicleTextures[Entry.TexIndex].Get());
			break;
		}
	}

	// Reusable deep obsidian sub-card brush (matches 01/03/04/05/06 dark glass)
	static const TSharedRef<FSlateBrush> SubCardBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(6, 17, 31, 0.78f), 3.f,
		HoloHex(34, 211, 238, 0.22f), 1.f);
	static const TSharedRef<FSlateBrush> TelemetryBarBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(5, 14, 26, 0.88f), 2.f,
		HoloHex(34, 211, 238, 0.16f), 0.8f);
	static const TSharedRef<FSlateBrush> SwatchFrameBrush = MakeShared<FSlateRoundedBoxBrush>(
		HoloHex(4, 12, 22, 1.f), 2.f,
		HoloHex(34, 211, 238, 0.42f), 1.f);

	auto MakeSectionTitle = [](const TCHAR* Title, const TCHAR* Sub = nullptr) -> TSharedRef<SWidget>
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 7.f, 0.f))
			[
				SNew(SBox)
				.WidthOverride(2.5f)
				.HeightOverride(12.f)
				[
					SNew(SImage)
					.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.ColorAndOpacity(HoloHex(34, 211, 238, 0.96f))
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(Title))
				.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 11.5f))
				.ColorAndOpacity(HoloHex(232, 246, 255))
				.ShadowOffset(HoloTextShadowOffset())
				.ShadowColorAndOpacity(HoloTextShadowColor())
			];
		if (Sub != nullptr && Sub[0] != 0)
		{
			Row->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(8.f, 1.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(Sub))
					.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
					.ColorAndOpacity(HoloHex(102, 158, 186, 0.86f))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				];
		}
		return Row;
	};

	auto MakeThinDivider = []() -> TSharedRef<SWidget>
	{
		return SNew(SBox)
			.HeightOverride(1.f)
			[
				SNew(SImage)
				.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.ColorAndOpacity(HoloHex(34, 211, 238, 0.18f))
			];
	};

	/** Compact automotive telemetry toggle switch with 3px glowing left LED strip. */
	auto MakeLedSwitch = [](const TCHAR* Label, const TCHAR* StateTag, bool bOn, bool bAmber,
		TFunction<FReply()> OnClick, float FixedHeight = 32.f) -> TSharedRef<SWidget>
	{
		const FLinearColor LedCol = bOn
			? (bAmber ? HoloHex(251, 191, 36, 1.f) : HoloHex(34, 211, 238, 1.f))
			: HoloHex(34, 211, 238, 0.22f);
		const FLinearColor LabelCol = bOn
			? HoloHex(244, 252, 255)
			: HoloHex(156, 188, 210, 0.90f);
		const FLinearColor TagCol = bOn
			? (bAmber ? HoloHex(253, 216, 102) : HoloHex(103, 232, 249))
			: HoloHex(98, 130, 154, 0.78f);

		TSharedRef<SHorizontalBox> Inner = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Fill)
			.Padding(FMargin(0.f, 4.f, 7.f, 4.f))
			[
				SNew(SBox)
				.WidthOverride(3.f)
				[
					SNew(SImage)
					.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.ColorAndOpacity(LedCol)
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(Label))
				.Font(MakeHoloFont(EHoloFontRole::Sans, bOn ? FName("Bold") : FName("Medium"), 10.f))
				.ColorAndOpacity(LabelCol)
				.ShadowOffset(HoloTextShadowOffset())
				.ShadowColorAndOpacity(HoloTextShadowColor())
			];
		if (StateTag != nullptr && StateTag[0] != 0)
		{
			Inner->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(4.f, 0.f, 2.f, 0.f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(StateTag))
					.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
					.ColorAndOpacity(TagCol)
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				];
		}

		return SNew(SBox)
			.HeightOverride(FixedHeight)
			[
				SNew(SButton)
				.ButtonStyle(bOn ? (bAmber ? &HoloCustomAmberActiveStyle() : &HoloCustomChipActiveStyle()) : &HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(6.f, 0.f, 6.f, 0.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda(OnClick)
				[
					Inner
				]
			];
	};

	auto MakeSliderRow = [HostWeak](const TCHAR* Label, float MinV, float MaxV,
		TFunction<float(const FEgoCustomConfig&)> Getter,
		TFunction<void(FEgoCustomConfig&, float)> Setter,
		TFunction<FString(float)> Formatter,
		FLinearColor Accent = HoloHex(34, 211, 238, 1.f),
		float LabelWidth = 108.f,
		float ValueWidth = 70.f) -> TSharedRef<SWidget>
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(LabelWidth)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Medium"), 10.5f))
					.ColorAndOpacity(HoloHex(184, 214, 234))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			.VAlign(VAlign_Center)
			.Padding(FMargin(4.f, 0.f, 6.f, 0.f))
			[
				SNew(SHoloParamSlider)
				.AccentColor(Accent)
				.Fraction_Lambda([HostWeak, MinV, MaxV, Getter]() -> float
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return 0.f; }
					const float V = Getter(Pn->Config.EgoCustom);
					return FMath::Clamp((V - MinV) / FMath::Max(1e-5f, MaxV - MinV), 0.f, 1.f);
				})
				.OnChanged([HostWeak, MinV, MaxV, Setter](float Frac)
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return; }
					Setter(Pn->Config.EgoCustom, FMath::Lerp(MinV, MaxV, Frac));
				})
				.OnCommitted([HostWeak, MinV, MaxV, Setter](float Frac)
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return; }
					Setter(Pn->Config.EgoCustom, FMath::Lerp(MinV, MaxV, Frac));
					H->PostEgoCustomization();
				})
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(ValueWidth)
				.HAlign(HAlign_Right)
				[
					SNew(STextBlock)
					.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 10.5f))
					.ColorAndOpacity(HoloHex(116, 232, 248))
					.ShadowOffset(HoloTextShadowOffset())
					.ShadowColorAndOpacity(HoloTextShadowColor())
					.Text_Lambda([HostWeak, Getter, Formatter]() -> FText
					{
						const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
						const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
						if (!Pn.IsValid()) { return FText::GetEmpty(); }
						return FText::FromString(Formatter(Getter(Pn->Config.EgoCustom)));
					})
				]
			];
	};

	TSharedPtr<SWidget> Content;

	// =========================================================================
	// TAB 0: 外观与灯光 (Paint + 11 Lights + 4 Doors + Preview Steer)
	// =========================================================================
	if (VehicleCustomizeTab == 0)
	{
		struct FPaintSwatch { const TCHAR* Name; uint8 R; uint8 G; uint8 B; };
		static const FPaintSwatch Swatches[10] = {
			{ TEXT("极地白"), 238, 242, 246 },
			{ TEXT("曜石黑"), 18, 22, 28 },
			{ TEXT("钛空灰"), 102, 114, 128 },
			{ TEXT("竞速红"), 208, 28, 36 },
			{ TEXT("全息青"), 24, 198, 226 },
			{ TEXT("宝石蓝"), 24, 88, 206 },
			{ TEXT("烈焰橙"), 236, 108, 22 },
			{ TEXT("翡翠绿"), 24, 148, 92 },
			{ TEXT("香槟金"), 206, 174, 112 },
			{ TEXT("电光紫"), 124, 62, 214 },
		};

		TSharedRef<SUniformGridPanel> SwatchGrid = SNew(SUniformGridPanel)
			.SlotPadding(FMargin(2.5f));
		for (int32 s = 0; s < 10; ++s)
		{
			const FPaintSwatch Sw = Swatches[s];
			const bool bPicked = Custom.bUseCustomColor
				&& Custom.PaintColor.R == Sw.R
				&& Custom.PaintColor.G == Sw.G
				&& Custom.PaintColor.B == Sw.B;
			SwatchGrid->AddSlot(s % 5, s / 5)
			[
				SNew(SButton)
				.ButtonStyle(bPicked ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(3.f, 3.f))
				.Cursor(EMouseCursor::Hand)
				.ToolTipText(FText::FromString(Sw.Name))
				.OnClicked_Lambda([HostWeak, Sw]()
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return FReply::Handled(); }
					Pn->Config.EgoCustom.bUseCustomColor = true;
					Pn->Config.EgoCustom.PaintColor = FColor(Sw.R, Sw.G, Sw.B, 255);
					H->PostEgoCustomization();
					H->RebuildVehicleCustomizerContent();
					return FReply::Handled();
				})
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(SBox)
						.HeightOverride(11.f)
						[
							SNew(SImage)
							.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
							.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(Sw.R, Sw.G, Sw.B, 255)))
						]
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.HAlign(HAlign_Center)
					.Padding(FMargin(0.f, 2.f, 0.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(Sw.Name))
						.Font(MakeHoloFont(EHoloFontRole::Sans, bPicked ? FName("Bold") : FName("Regular"), 8.f))
						.ColorAndOpacity(bPicked ? HoloHex(244, 252, 255) : HoloHex(176, 206, 224))
					]
				]
			];
		}

		// Col 1: Paint
		TSharedRef<SWidget> ColPaint = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(11.f, 10.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						MakeSectionTitle(TEXT("车漆涂装"))
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					[
						SNew(SSpacer)
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(!Custom.bUseCustomColor ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(8.f, 2.5f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return FReply::Handled(); }
							Pn->Config.EgoCustom.bUseCustomColor = false;
							H->PostEgoCustomization();
							H->RebuildVehicleCustomizerContent();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("原厂漆")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
							.ColorAndOpacity(!Custom.bUseCustomColor ? HoloHex(242, 252, 255) : HoloHex(176, 208, 226))
						]
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SwatchGrid
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 7.f))
				[
					MakeThinDivider()
				]
				// Interactive 2D HSV Color Palette + Numeric HEX / R / G / B inputs
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 6.f))
				[
					SNew(SBox)
					.HeightOverride(90.f)
					[
						SNew(SHoloColorPalette)
						.InitialColor(Custom.PaintColor)
						.OnColorChanged_Lambda([HostWeak](FColor NewColor, bool bCommit)
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return; }
							Pn->Config.EgoCustom.bUseCustomColor = true;
							Pn->Config.EgoCustom.PaintColor = NewColor;
							if (bCommit)
							{
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
							}
						})
					]
				]
				// Live color preview swatch + Numeric HEX / R / G / B input boxes
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 2.f, 0.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						SNew(SBorder)
						.BorderImage(&SwatchFrameBrush.Get())
						.Padding(FMargin(1.5f))
						[
							SNew(SBox)
							.WidthOverride(20.f)
							.HeightOverride(20.f)
							[
								SNew(SImage)
								.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
								.ColorAndOpacity_Lambda([HostWeak]() -> FSlateColor
								{
									const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
									const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
									if (!Pn.IsValid()) { return FLinearColor::White; }
									return FSlateColor(FLinearColor::FromSRGBColor(Pn->Config.EgoCustom.PaintColor));
								})
							]
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						SNew(SBox)
						.WidthOverride(64.f)
						.HeightOverride(22.f)
						[
							SNew(SEditableTextBox)
							.Style(&HoloNumericInputStyle())
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Bold"), 9.f))
							.Text_Lambda([HostWeak]() -> FText
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FText::GetEmpty(); }
								const FColor& C = Pn->Config.EgoCustom.PaintColor;
								return FText::FromString(FString::Printf(TEXT("#%02X%02X%02X"), C.R, C.G, C.B));
							})
							.OnTextCommitted_Lambda([HostWeak](const FText& NewText, ETextCommit::Type CommitType)
							{
								if (CommitType != ETextCommit::OnEnter && CommitType != ETextCommit::OnUserMovedFocus)
								{
									return;
								}
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return; }
								FString Hex = NewText.ToString().TrimStartAndEnd();
								if (Hex.StartsWith(TEXT("#"))) { Hex.RightChopInline(1); }
								if (Hex.Len() == 6)
								{
									const FColor Parsed = FColor::FromHex(Hex);
									Pn->Config.EgoCustom.bUseCustomColor = true;
									Pn->Config.EgoCustom.PaintColor = FColor(Parsed.R, Parsed.G, Parsed.B, 255);
									H->PostEgoCustomization();
									H->RebuildVehicleCustomizerContent();
								}
							})
						]
					]
					// R numeric input
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("R")))
						.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Bold"), 9.f))
						.ColorAndOpacity(HoloHex(244, 96, 96))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 5.f, 0.f))
					[
						SNew(SBox).WidthOverride(36.f).HeightOverride(22.f)
						[
							SNew(SEditableTextBox)
							.Style(&HoloNumericInputStyle())
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
							.Text_Lambda([HostWeak]() -> FText
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								return Pn.IsValid() ? FText::AsNumber(Pn->Config.EgoCustom.PaintColor.R) : FText::GetEmpty();
							})
							.OnTextCommitted_Lambda([HostWeak](const FText& NewText, ETextCommit::Type CommitType)
							{
								if (CommitType != ETextCommit::OnEnter && CommitType != ETextCommit::OnUserMovedFocus) { return; }
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return; }
								const int32 Val = FMath::Clamp(FCString::Atoi(*NewText.ToString().TrimStartAndEnd()), 0, 255);
								Pn->Config.EgoCustom.bUseCustomColor = true;
								Pn->Config.EgoCustom.PaintColor.R = uint8(Val);
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
							})
						]
					]
					// G numeric input
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("G")))
						.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Bold"), 9.f))
						.ColorAndOpacity(HoloHex(52, 211, 153))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 5.f, 0.f))
					[
						SNew(SBox).WidthOverride(36.f).HeightOverride(22.f)
						[
							SNew(SEditableTextBox)
							.Style(&HoloNumericInputStyle())
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
							.Text_Lambda([HostWeak]() -> FText
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								return Pn.IsValid() ? FText::AsNumber(Pn->Config.EgoCustom.PaintColor.G) : FText::GetEmpty();
							})
							.OnTextCommitted_Lambda([HostWeak](const FText& NewText, ETextCommit::Type CommitType)
							{
								if (CommitType != ETextCommit::OnEnter && CommitType != ETextCommit::OnUserMovedFocus) { return; }
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return; }
								const int32 Val = FMath::Clamp(FCString::Atoi(*NewText.ToString().TrimStartAndEnd()), 0, 255);
								Pn->Config.EgoCustom.bUseCustomColor = true;
								Pn->Config.EgoCustom.PaintColor.G = uint8(Val);
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
							})
						]
					]
					// B numeric input
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("B")))
						.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Bold"), 9.f))
						.ColorAndOpacity(HoloHex(56, 189, 248))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SBox).WidthOverride(36.f).HeightOverride(22.f)
						[
							SNew(SEditableTextBox)
							.Style(&HoloNumericInputStyle())
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
							.Text_Lambda([HostWeak]() -> FText
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								return Pn.IsValid() ? FText::AsNumber(Pn->Config.EgoCustom.PaintColor.B) : FText::GetEmpty();
							})
							.OnTextCommitted_Lambda([HostWeak](const FText& NewText, ETextCommit::Type CommitType)
							{
								if (CommitType != ETextCommit::OnEnter && CommitType != ETextCommit::OnUserMovedFocus) { return; }
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return; }
								const int32 Val = FMath::Clamp(FCString::Atoi(*NewText.ToString().TrimStartAndEnd()), 0, 255);
								Pn->Config.EgoCustom.bUseCustomColor = true;
								Pn->Config.EgoCustom.PaintColor.B = uint8(Val);
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
							})
						]
					]
				]
			];

		// Col 2: 11-channel VehicleLightState matrix (compact telemetry switches with LED bar)
		static const TCHAR* const LightLabels[11] = {
			TEXT("示宽灯"), TEXT("近光灯"), TEXT("远光灯"), TEXT("刹车灯"),
			TEXT("左转向"), TEXT("右转向"), TEXT("倒车灯"), TEXT("雾灯"),
			TEXT("车内灯"), TEXT("特种灯1"), TEXT("特种灯2")
		};
		int32 ActiveLightCount = 0;
		TSharedRef<SUniformGridPanel> LightGrid = SNew(SUniformGridPanel)
			.SlotPadding(FMargin(3.f, 4.f));
		for (int32 l = 0; l < 11; ++l)
		{
			const bool bOn = (Custom.LightMask & (1u << l)) != 0;
			if (bOn) { ++ActiveLightCount; }
			const bool bAmber = (l == 3 || l == 4 || l == 5 || l == 9 || l == 10);
			LightGrid->AddSlot(l % 3, l / 3)
			[
				MakeLedSwitch(LightLabels[l], bOn ? TEXT("ON") : TEXT(""), bOn, bAmber,
					[HostWeak, l]()
					{
						const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
						const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
						if (!Pn.IsValid()) { return FReply::Handled(); }
						Pn->Config.EgoCustom.LightMask ^= (1u << l);
						H->PostEgoCustomization();
						H->RebuildVehicleCustomizerContent();
						return FReply::Handled();
					}, 34.f)
			];
		}

		auto MakeLightQuickBtn = [HostWeak](const TCHAR* Label, uint32 Mask, uint32 CurMask) -> TSharedRef<SWidget>
		{
			const bool bMatch = (CurMask == Mask);
			return SNew(SButton)
				.ButtonStyle(bMatch ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(7.f, 2.5f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, Mask]()
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return FReply::Handled(); }
					Pn->Config.EgoCustom.LightMask = Mask;
					H->PostEgoCustomization();
					H->RebuildVehicleCustomizerContent();
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(MakeHoloFont(EHoloFontRole::Sans, bMatch ? FName("Bold") : FName("Regular"), 9.f))
					.ColorAndOpacity(bMatch ? HoloHex(244, 252, 255) : HoloHex(176, 212, 232))
				];
		};

		TSharedRef<SWidget> ColLights = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(11.f, 10.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						MakeSectionTitle(TEXT("车灯矩阵"), TEXT("11-CH"))
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.f)
					[
						SNew(SSpacer)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
					[
						MakeLightQuickBtn(TEXT("全关"), 0u, Custom.LightMask)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
					[
						MakeLightQuickBtn(TEXT("夜航"), (1u << 0) | (1u << 1) | (1u << 7), Custom.LightMask)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
					[
						MakeLightQuickBtn(TEXT("双闪"), (1u << 4) | (1u << 5), Custom.LightMask)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeLightQuickBtn(TEXT("全开"), 0x7FFu, Custom.LightMask)
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					LightGrid
				]
				+ SVerticalBox::Slot()
				.FillHeight(1.f)
				[
					SNew(SSpacer)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 8.f, 0.f, 0.f))
				[
					SNew(SBorder)
					.BorderImage(&TelemetryBarBrush.Get())
					.Padding(FMargin(10.f, 6.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
						[
							SNew(SBox).WidthOverride(6.f).HeightOverride(6.f)
							[
								SNew(SImage)
								.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
								.ColorAndOpacity(ActiveLightCount > 0 ? HoloHex(34, 211, 238) : HoloHex(82, 118, 142))
							]
						]
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(FString::Printf(
								TEXT("已开启 %d / 11 通道 · 实时同步 VehicleLightState"), ActiveLightCount)))
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 9.f))
							.ColorAndOpacity(ActiveLightCount > 0 ? HoloHex(146, 224, 242) : HoloHex(112, 148, 172))
						]
					]
				]
			];

		// Col 3: Doors + Front Wheel Steer Preview
		static const TCHAR* const DoorLabels[4] = {
			TEXT("左前 FL"), TEXT("右前 FR"), TEXT("左后 RL"), TEXT("右后 RR")
		};
		TSharedRef<SUniformGridPanel> DoorGrid = SNew(SUniformGridPanel)
			.SlotPadding(FMargin(3.f, 4.f));
		for (int32 d = 0; d < 4; ++d)
		{
			const bool bOpen = (Custom.DoorMask & (1u << d)) != 0;
			DoorGrid->AddSlot(d % 2, d / 2)
			[
				MakeLedSwitch(DoorLabels[d], bOpen ? TEXT("OPEN") : TEXT("SHUT"), bOpen, false,
					[HostWeak, d]()
					{
						const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
						const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
						if (!Pn.IsValid()) { return FReply::Handled(); }
						Pn->Config.EgoCustom.DoorMask ^= (1u << d);
						H->PostEgoCustomization();
						H->RebuildVehicleCustomizerContent();
						return FReply::Handled();
					}, 34.f)
			];
		}

		TSharedRef<SWidget> ColDoors = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(11.f, 10.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						MakeSectionTitle(TEXT("车门与展车姿态"))
					]
					+ SHorizontalBox::Slot().FillWidth(1.f) [ SNew(SSpacer) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
					[
						SNew(SButton)
						.ButtonStyle(Custom.DoorMask == 0xFu ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(7.f, 2.5f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return FReply::Handled(); }
							Pn->Config.EgoCustom.DoorMask = 0xFu;
							H->PostEgoCustomization();
							H->RebuildVehicleCustomizerContent();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("全开")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
							.ColorAndOpacity(HoloHex(196, 228, 244))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.ButtonStyle(Custom.DoorMask == 0u ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(7.f, 2.5f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return FReply::Handled(); }
							Pn->Config.EgoCustom.DoorMask = 0u;
							H->PostEgoCustomization();
							H->RebuildVehicleCustomizerContent();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("全关")))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
							.ColorAndOpacity(HoloHex(196, 228, 244))
						]
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					DoorGrid
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					MakeThinDivider()
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						MakeSectionTitle(TEXT("前轮展示转向角"))
					]
					+ SHorizontalBox::Slot().FillWidth(1.f) [ SNew(SSpacer) ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&HoloCustomChipIdleStyle())
						.ContentPadding(FMargin(7.f, 2.f))
						.Cursor(EMouseCursor::Hand)
						.OnClicked_Lambda([HostWeak]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return FReply::Handled(); }
							Pn->Config.EgoCustom.PreviewSteerDeg = 0.f;
							H->PostEgoCustomization();
							H->RebuildVehicleCustomizerContent();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("回正 0°")))
							.Font(MakeHoloFont(EHoloFontRole::Mono, FName("Regular"), 8.5f))
							.ColorAndOpacity(HoloHex(146, 218, 240))
						]
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 4.f, 0.f, 10.f))
				[
					MakeSliderRow(TEXT("转向角"), -35.f, 35.f,
						[](const FEgoCustomConfig& C) { return C.PreviewSteerDeg; },
						[](FEgoCustomConfig& C, float V) { C.PreviewSteerDeg = FMath::RoundToFloat(V); },
						[](float V) { return FString::Printf(TEXT("%+.0f°"), V); },
						HoloHex(34, 211, 238), 48.f, 44.f)
				]
				+ SVerticalBox::Slot()
				.FillHeight(1.f)
				[
					SNew(SSpacer)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(SBorder)
					.BorderImage(&TelemetryBarBrush.Get())
					.Padding(FMargin(9.f, 6.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("静态展车转角与车门状态仅预览生效，进入仿真自动归还物理系统。")))
						.AutoWrapText(true)
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 8.5f))
						.ColorAndOpacity(HoloHex(118, 158, 182))
					]
				]
			];

		Content = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(0.31f).Padding(FMargin(0.f, 0.f, 10.f, 0.f)) [ ColPaint ]
			+ SHorizontalBox::Slot().FillWidth(0.40f).Padding(FMargin(0.f, 0.f, 10.f, 0.f)) [ ColLights ]
			+ SHorizontalBox::Slot().FillWidth(0.29f) [ ColDoors ];
	}
	// =========================================================================
	// TAB 1: 动力与传动 (Engine + Differential + Gearbox)
	// =========================================================================
	else if (VehicleCustomizeTab == 1)
	{
		static const TCHAR* const DiffNames[3] = { TEXT("AWD 全驱"), TEXT("FWD 前驱"), TEXT("RWD 后驱") };
		TSharedRef<SHorizontalBox> DiffRow = SNew(SHorizontalBox);
		for (int32 d = 0; d < 3; ++d)
		{
			const int32 EnumVal = d + 1; // EVehicleDifferential: 1=AWD, 2=FWD, 3=RWD
			const bool bSel = Custom.DifferentialType == EnumVal;
			DiffRow->AddSlot()
				.FillWidth(1.f)
				.Padding(FMargin(d == 0 ? 0.f : 6.f, 0.f, 0.f, 0.f))
				[
					MakeLedSwitch(DiffNames[d], bSel ? TEXT("ACT") : TEXT(""), bSel, false,
						[HostWeak, EnumVal]()
						{
							const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
							const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
							if (!Pn.IsValid()) { return FReply::Handled(); }
							Pn->Config.EgoCustom.bCustomPhysics = true;
							Pn->Config.EgoCustom.DifferentialType = EnumVal;
							H->PostEgoCustomization();
							H->RebuildVehicleCustomizerContent();
							return FReply::Handled();
						}, 32.f)
				];
		}

		TSharedRef<SWidget> LeftCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(15.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					MakeSectionTitle(TEXT("发动机与驱动形式"), TEXT("CHAOS ENGINE"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 14.f))
				[
					DiffRow
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
				[
					MakeThinDivider()
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 7.f))
				[
					MakeSliderRow(TEXT("最大扭矩"), 100.f, 1200.f,
						[](const FEgoCustomConfig& C) { return C.MaxTorque; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.MaxTorque = FMath::RoundToFloat(V / 10.f) * 10.f; },
						[](float V) { return FString::Printf(TEXT("%.0f Nm"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 7.f))
				[
					MakeSliderRow(TEXT("最高转速"), 3000.f, 10000.f,
						[](const FEgoCustomConfig& C) { return C.MaxRPM; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.MaxRPM = FMath::RoundToFloat(V / 100.f) * 100.f; },
						[](float V) { return FString::Printf(TEXT("%.0f rpm"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 7.f))
				[
					MakeSliderRow(TEXT("前后动力分配"), 0.f, 1.f,
						[](const FEgoCustomConfig& C) { return C.FrontRearSplit; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.FrontRearSplit = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("前 %.0f%%"), V * 100.f); })
				]
			];

		TSharedRef<SWidget> RightCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(15.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					MakeSectionTitle(TEXT("变速箱与传动比"), TEXT("TRANSMISSION"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 14.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						MakeLedSwitch(TEXT("自动变速箱 (AT)"), Custom.bUseAutomaticGears ? TEXT("ON") : TEXT(""), Custom.bUseAutomaticGears, false,
							[HostWeak]()
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FReply::Handled(); }
								Pn->Config.EgoCustom.bCustomPhysics = true;
								Pn->Config.EgoCustom.bUseAutomaticGears = true;
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
								return FReply::Handled();
							}, 32.f)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						MakeLedSwitch(TEXT("手动换挡 (MT)"), !Custom.bUseAutomaticGears ? TEXT("ON") : TEXT(""), !Custom.bUseAutomaticGears, true,
							[HostWeak]()
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FReply::Handled(); }
								Pn->Config.EgoCustom.bCustomPhysics = true;
								Pn->Config.EgoCustom.bUseAutomaticGears = false;
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
								return FReply::Handled();
							}, 32.f)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
				[
					MakeThinDivider()
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 7.f))
				[
					MakeSliderRow(TEXT("主减速比"), 2.0f, 6.5f,
						[](const FEgoCustomConfig& C) { return C.FinalRatio; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.FinalRatio = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 7.f))
				[
					MakeSliderRow(TEXT("换挡耗时"), 0.05f, 1.20f,
						[](const FEgoCustomConfig& C) { return C.GearChangeTime; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.GearChangeTime = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%.2f s"), V); })
				]
				+ SVerticalBox::Slot().FillHeight(1.f) [ SNew(SSpacer) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 10.f, 0.f, 0.f))
				[
					SNew(SBorder)
					.BorderImage(&TelemetryBarBrush.Get())
					.Padding(FMargin(10.f, 7.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(Custom.bCustomPhysics
							? TEXT("● 已启用自定义 Chaos 动力物理参数，进入仿真后自动生效。")
							: TEXT("○ 当前保持该车型原厂动力标定（拖动任意滑块即自动开启自定义）。")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.f))
						.ColorAndOpacity(Custom.bCustomPhysics
							? HoloHex(52, 232, 206)
							: HoloHex(126, 166, 190))
					]
				]
			];

		Content = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(FMargin(0.f, 0.f, 12.f, 0.f)) [ LeftCol ]
			+ SHorizontalBox::Slot().FillWidth(0.5f) [ RightCol ];
	}
	// =========================================================================
	// TAB 2: 底盘与轮胎 (Mass / Aero / CoM + Tire Grip / Steer / Brake / ABS / TCS)
	// =========================================================================
	else if (VehicleCustomizeTab == 2)
	{
		TSharedRef<SWidget> LeftCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(15.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
				[
					MakeSectionTitle(TEXT("车身质量与空气动力学"), TEXT("CHASSIS & AERO"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("整车质量"), 600.f, 4000.f,
						[](const FEgoCustomConfig& C) { return C.Mass; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.Mass = FMath::RoundToFloat(V / 25.f) * 25.f; },
						[](float V) { return FString::Printf(TEXT("%.0f kg"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("风阻系数 Cd"), 0.15f, 0.80f,
						[](const FEgoCustomConfig& C) { return C.DragCoefficient; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.DragCoefficient = FMath::RoundToFloat(V * 100.f) / 100.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("下压力系数"), 0.f, 1.50f,
						[](const FEgoCustomConfig& C) { return C.DownforceCoefficient; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.DownforceCoefficient = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("重心前后 X"), -0.80f, 0.80f,
						[](const FEgoCustomConfig& C) { return C.CenterOfMassX; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.CenterOfMassX = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%+.2f m"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("重心高低 Z"), -0.50f, 0.50f,
						[](const FEgoCustomConfig& C) { return C.CenterOfMassZ; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.CenterOfMassZ = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%+.2f m"), V); })
				]
			];

		TSharedRef<SWidget> RightCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(15.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
				[
					MakeSectionTitle(TEXT("轮胎抓地、转向与电控辅助"), TEXT("WHEELS & ASSISTS"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("轮胎抓地倍率"), 0.30f, 2.50f,
						[](const FEgoCustomConfig& C) { return C.FrictionMultiplier; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.FrictionMultiplier = FMath::RoundToFloat(V * 20.f) / 20.f; },
						[](float V) { return FString::Printf(TEXT("%.2f ×"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("前轮最大转角"), 25.f, 75.f,
						[](const FEgoCustomConfig& C) { return C.MaxSteerAngle; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.MaxSteerAngle = FMath::RoundToFloat(V); },
						[](float V) { return FString::Printf(TEXT("%.0f°"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
				[
					MakeSliderRow(TEXT("最大制动力矩"), 400.f, 4000.f,
						[](const FEgoCustomConfig& C) { return C.MaxBrakeTorque; },
						[](FEgoCustomConfig& C, float V) { C.bCustomPhysics = true; C.MaxBrakeTorque = FMath::RoundToFloat(V / 50.f) * 50.f; },
						[](float V) { return FString::Printf(TEXT("%.0f Nm"), V); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 14.f, 0.f, 12.f))
				[
					MakeThinDivider()
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						MakeLedSwitch(TEXT("ABS 防抱死"), Custom.bAbsEnabled ? TEXT("ON") : TEXT("OFF"), Custom.bAbsEnabled, false,
							[HostWeak]()
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FReply::Handled(); }
								Pn->Config.EgoCustom.bCustomPhysics = true;
								Pn->Config.EgoCustom.bAbsEnabled = !Pn->Config.EgoCustom.bAbsEnabled;
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
								return FReply::Handled();
							}, 34.f)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
					[
						MakeLedSwitch(TEXT("TCS 牵引力"), Custom.bTractionControlEnabled ? TEXT("ON") : TEXT("OFF"), Custom.bTractionControlEnabled, false,
							[HostWeak]()
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FReply::Handled(); }
								Pn->Config.EgoCustom.bCustomPhysics = true;
								Pn->Config.EgoCustom.bTractionControlEnabled = !Pn->Config.EgoCustom.bTractionControlEnabled;
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
								return FReply::Handled();
							}, 34.f)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						MakeLedSwitch(TEXT("扫掠碰撞"), Custom.bUseSweepWheelCollision ? TEXT("ON") : TEXT("OFF"), Custom.bUseSweepWheelCollision, false,
							[HostWeak]()
							{
								const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
								const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
								if (!Pn.IsValid()) { return FReply::Handled(); }
								Pn->Config.EgoCustom.bCustomPhysics = true;
								Pn->Config.EgoCustom.bUseSweepWheelCollision = !Pn->Config.EgoCustom.bUseSweepWheelCollision;
								H->PostEgoCustomization();
								H->RebuildVehicleCustomizerContent();
								return FReply::Handled();
							}, 34.f)
					]
				]
			];

		Content = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(FMargin(0.f, 0.f, 12.f, 0.f)) [ LeftCol ]
			+ SHorizontalBox::Slot().FillWidth(0.5f) [ RightCol ];
	}
	// =========================================================================
	// TAB 3: 仿真与接口 (Blueprint Attributes + ROS 2 + Ackermann PID)
	// =========================================================================
	else
	{
		auto MakeAttrRow = [HostWeak](const TCHAR* Title, const TCHAR* Desc, bool bOn,
			TFunction<void(FEgoCustomConfig&)> ToggleFn) -> TSharedRef<SWidget>
		{
			return SNew(SButton)
				.ButtonStyle(bOn ? &HoloCustomChipActiveStyle() : &HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(8.f, 7.f, 12.f, 7.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, ToggleFn]()
				{
					const TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin();
					const TSharedPtr<STestPlatformUI> Pn = H.IsValid() ? H->Panel.Pin() : nullptr;
					if (!Pn.IsValid()) { return FReply::Handled(); }
					ToggleFn(Pn->Config.EgoCustom);
					H->PostEgoCustomization();
					H->RebuildVehicleCustomizerContent();
					return FReply::Handled();
				})
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Fill).Padding(FMargin(0.f, 2.f, 9.f, 2.f))
					[
						SNew(SBox).WidthOverride(3.f)
						[
							SNew(SImage)
							.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
							.ColorAndOpacity(bOn ? HoloHex(34, 211, 238) : HoloHex(34, 211, 238, 0.22f))
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(Title))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.f))
							.ColorAndOpacity(bOn ? HoloHex(244, 252, 255) : HoloHex(196, 222, 238))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 1.f, 0.f, 0.f))
						[
							SNew(STextBlock)
							.Text(FText::FromString(Desc))
							.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 8.5f))
							.ColorAndOpacity(HoloHex(126, 166, 190))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(10.f, 0.f, 0.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(bOn ? TEXT("ON") : TEXT("OFF")))
						.Font(MakeHoloFont(EHoloFontRole::Display, FName("Bold"), 10.f))
						.ColorAndOpacity(bOn ? HoloHex(56, 232, 252) : HoloHex(102, 134, 158))
					]
				];
		};

		TSharedRef<SWidget> LeftCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(14.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					MakeSectionTitle(TEXT("蓝图特性与 ROS 2 控制接口"), TEXT("ATTRIBUTES"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 3.5f))
				[
					MakeAttrRow(TEXT("控制输入保持 (sticky_control)"),
						TEXT("帧间未收到新指令时维持上一帧油门与转向"), Custom.bStickyControl,
						[](FEgoCustomConfig& C) { C.bStickyControl = !C.bStickyControl; })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 3.5f))
				[
					MakeAttrRow(TEXT("复杂地形力学 (terramechanics)"),
						TEXT("启用松软路面/泥地/砂石的精细轮地交互"), Custom.bTerramechanics,
						[](FEgoCustomConfig& C) { C.bTerramechanics = !C.bTerramechanics; })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 3.5f))
				[
					MakeAttrRow(TEXT("ROS 2 Ackermann 控制"),
						TEXT("订阅原生 ROS 2 Ackermann 话题控制主车（与 Autoware 互斥）"), Custom.bRos2Ackermann,
						[](FEgoCustomConfig& C)
						{
							C.bRos2Ackermann = !C.bRos2Ackermann;
							if (C.bRos2Ackermann) { C.bRos2Autoware = false; }
						})
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 3.5f))
				[
					MakeAttrRow(TEXT("ROS 2 Autoware 接口"),
						TEXT("接管 /control/command/* 与 /vehicle/engage 协议"), Custom.bRos2Autoware,
						[](FEgoCustomConfig& C)
						{
							C.bRos2Autoware = !C.bRos2Autoware;
							if (C.bRos2Autoware) { C.bRos2Ackermann = false; }
						})
				]
			];

		TSharedRef<SWidget> RightCol = SNew(SBorder)
			.BorderImage(&SubCardBrush.Get())
			.Padding(FMargin(15.f, 12.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					MakeSectionTitle(TEXT("Ackermann PID 纵横向控制器"), TEXT("ACKERMANN PID"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("速度环 Kp"), 0.f, 2.0f,
						[](const FEgoCustomConfig& C) { return C.SpeedKp; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.SpeedKp = FMath::RoundToFloat(V * 100.f) / 100.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); },
						HoloHex(34, 211, 238), 96.f)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("速度环 Ki"), 0.f, 1.0f,
						[](const FEgoCustomConfig& C) { return C.SpeedKi; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.SpeedKi = FMath::RoundToFloat(V * 100.f) / 100.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); },
						HoloHex(34, 211, 238), 96.f)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("速度环 Kd"), 0.f, 1.0f,
						[](const FEgoCustomConfig& C) { return C.SpeedKd; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.SpeedKd = FMath::RoundToFloat(V * 100.f) / 100.f; },
						[](float V) { return FString::Printf(TEXT("%.2f"), V); },
						HoloHex(34, 211, 238), 96.f)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("加速度环 Kp"), 0.f, 0.50f,
						[](const FEgoCustomConfig& C) { return C.AccelKp; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.AccelKp = FMath::RoundToFloat(V * 1000.f) / 1000.f; },
						[](float V) { return FString::Printf(TEXT("%.3f"), V); },
						HoloHex(45, 212, 191), 96.f)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("加速度环 Ki"), 0.f, 0.50f,
						[](const FEgoCustomConfig& C) { return C.AccelKi; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.AccelKi = FMath::RoundToFloat(V * 1000.f) / 1000.f; },
						[](float V) { return FString::Printf(TEXT("%.3f"), V); },
						HoloHex(45, 212, 191), 96.f)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.5f))
				[
					MakeSliderRow(TEXT("加速度环 Kd"), 0.f, 0.50f,
						[](const FEgoCustomConfig& C) { return C.AccelKd; },
						[](FEgoCustomConfig& C, float V) { C.bCustomAckermann = true; C.AccelKd = FMath::RoundToFloat(V * 1000.f) / 1000.f; },
						[](float V) { return FString::Printf(TEXT("%.3f"), V); },
						HoloHex(45, 212, 191), 96.f)
				]
			];

		Content = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(FMargin(0.f, 0.f, 12.f, 0.f)) [ LeftCol ]
			+ SHorizontalBox::Slot().FillWidth(0.5f) [ RightCol ];
	}

	VehicleCustomizeBodyHost->SetContent(Content.ToSharedRef());
}

// ---------------------------------------------------------------------- //
// Global Scene Presets (top-right 「载入预设」 unified configuration snapshot)
// ---------------------------------------------------------------------- //

void FTestPlatformHoloHost::BuildGlobalPresetPanel(SCanvas& Canvas)
{
	LoadGlobalScenePresets();
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

	static const TSharedRef<FSlateBrush> PanelBg = MakeShared<FSlateRoundedBoxBrush>(
		FLinearColor::FromSRGBColor(FColor(5, 13, 26, 248)), 6.f,
		FLinearColor::FromSRGBColor(FColor(34, 211, 238, 195)), 1.4f);

	SAssignNew(GlobalPresetListBox, SVerticalBox);

	TSharedRef<SWidget> PanelWidget = SNew(SBorder)
		.BorderImage(&PanelBg.Get())
		.Padding(FMargin(14.f, 12.f))
		[
			SNew(SVerticalBox)
			// Header
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("全局场景大配置")))
					.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 12.f))
					.ColorAndOpacity(HoloHex(236, 250, 255))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.f)
				[
					SNew(SSpacer)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
				[
					SNew(SButton)
					.ButtonStyle(&HoloCustomChipIdleStyle())
					.ContentPadding(FMargin(8.f, 2.5f))
					.Cursor(EMouseCursor::Hand)
					.ToolTipText(FText::FromString(TEXT("重新向后端拉取地图、车辆与算法目录")))
					.OnClicked_Lambda([HostWeak]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->OnReloadCatalog();
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("刷新目录")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 8.5f))
						.ColorAndOpacity(HoloHex(150, 218, 240))
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(SButton)
					.ButtonStyle(&HoloCustomChipIdleStyle())
					.ContentPadding(FMargin(7.f, 2.f))
					.Cursor(EMouseCursor::Hand)
					.OnClicked_Lambda([HostWeak]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->CloseGlobalPresetPanel();
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("×")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.5f))
						.ColorAndOpacity(HoloHex(180, 214, 232))
					]
				]
			]
			// Subtitle
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 0.f, 0.f, 8.f))
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("一键保存 / 恢复：地图 + 路线 + 天气 + 交通 + 主车完整改装 + 智驾算法")))
				.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 8.5f))
				.ColorAndOpacity(HoloHex(130, 186, 210))
			]
			// Save current configuration bar
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 0.f, 0.f, 10.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.f)
				.Padding(FMargin(0.f, 0.f, 6.f, 0.f))
				[
					SNew(SBox)
					.HeightOverride(26.f)
					[
						SAssignNew(GlobalPresetNameInput, SEditableTextBox)
						.Style(&HoloNumericInputStyle())
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 9.5f))
						.HintText(FText::FromString(TEXT("输入场景方案名，如「暴雨夜航压测」…")))
						.OnTextChanged_Lambda([HostWeak](const FText& NewText)
						{
							if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
							{
								H->PendingGlobalPresetName = NewText.ToString();
							}
						})
						.OnTextCommitted_Lambda([HostWeak](const FText&, ETextCommit::Type CommitType)
						{
							if (CommitType == ETextCommit::OnEnter)
							{
								if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
								{
									H->OnSaveGlobalScenePreset();
								}
							}
						})
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(SButton)
					.ButtonStyle(&HoloCustomChipActiveStyle())
					.ContentPadding(FMargin(11.f, 4.f))
					.Cursor(EMouseCursor::Hand)
					.OnClicked_Lambda([HostWeak]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->OnSaveGlobalScenePreset();
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("保存当前")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 9.5f))
						.ColorAndOpacity(HoloHex(244, 252, 255))
					]
				]
			]
			// Scrollable list of built-in + custom global presets
			+ SVerticalBox::Slot()
			.MaxHeight(340.f)
			[
				SNew(SScrollBox)
				.ScrollBarStyle(&HoloMapScrollBarStyle())
				.ScrollBarThickness(FVector2f(5.f, 5.f))
				+ SScrollBox::Slot()
				[
					GlobalPresetListBox.ToSharedRef()
				]
			]
		];

	PanelWidget->SetVisibility(EVisibility::Collapsed);
	GlobalPresetOverlay = PanelWidget;
	Canvas.AddSlot()
		.Position(FVector2D(1256.f, 88.f))
		.Size(FVector2D(436.f, 444.f))
		[
			PanelWidget
		];
	RebuildGlobalPresetList();
}

void FTestPlatformHoloHost::ToggleGlobalPresetPanel()
{
	if (bGlobalPresetPanelOpen)
	{
		CloseGlobalPresetPanel();
		return;
	}
	CloseWeatherMenu();
	LoadGlobalScenePresets();
	RebuildGlobalPresetList();
	bGlobalPresetPanelOpen = true;
	if (GlobalPresetOverlay.IsValid())
	{
		GlobalPresetOverlay->SetVisibility(EVisibility::Visible);
	}
}

void FTestPlatformHoloHost::CloseGlobalPresetPanel()
{
	bGlobalPresetPanelOpen = false;
	if (GlobalPresetOverlay.IsValid())
	{
		GlobalPresetOverlay->SetVisibility(EVisibility::Collapsed);
	}
}

void FTestPlatformHoloHost::LoadGlobalScenePresets()
{
	if (bGlobalPresetsLoaded)
	{
		return;
	}
	bGlobalPresetsLoaded = true;
	const FString FilePath = FPaths::Combine(
		FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("global_scene_presets.json"));
	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *FilePath))
	{
		return;
	}
	TArray<TSharedPtr<FJsonValue>> Arr;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (!FJsonSerializer::Deserialize(Reader, Arr))
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& Val : Arr)
	{
		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (!Val.IsValid() || !Val->TryGetObject(ObjPtr) || !ObjPtr || !(*ObjPtr).IsValid())
		{
			continue;
		}
		FGlobalScenePreset P;
		if (!(*ObjPtr)->TryGetStringField(TEXT("name"), P.Name) || P.Name.IsEmpty())
		{
			continue;
		}
		(*ObjPtr)->TryGetStringField(TEXT("summary"), P.Summary);
		(*ObjPtr)->TryGetStringField(TEXT("map"), P.MapId);
		(*ObjPtr)->TryGetStringField(TEXT("route"), P.RoutePresetId);
		(*ObjPtr)->TryGetStringField(TEXT("ego_blueprint"), P.EgoBlueprint);
		const TSharedPtr<FJsonObject>* EgoCfgPtr = nullptr;
		if ((*ObjPtr)->TryGetObjectField(TEXT("ego_custom"), EgoCfgPtr) && EgoCfgPtr && (*EgoCfgPtr).IsValid())
		{
			P.EgoCustom = DeserializeEgoCustomConfig(*EgoCfgPtr);
		}
		(*ObjPtr)->TryGetStringField(TEXT("weather"), P.WeatherId);
		const TSharedPtr<FJsonObject>* WeatherCustomPtr = nullptr;
		if ((*ObjPtr)->TryGetObjectField(TEXT("weather_custom"), WeatherCustomPtr) && WeatherCustomPtr && (*WeatherCustomPtr).IsValid())
		{
			for (const auto& Pair : (*WeatherCustomPtr)->Values)
			{
				double Num = 0.0;
				if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(Num))
				{
					P.WeatherCustomParams.Add(FString(Pair.Key), float(Num));
				}
			}
		}
		(*ObjPtr)->TryGetStringField(TEXT("traffic"), P.TrafficId);
		(*ObjPtr)->TryGetStringField(TEXT("algo"), P.AlgoId);
		(*ObjPtr)->TryGetStringField(TEXT("algo_behavior"), P.AlgoBehavior);
		double Speed = 50.0;
		if ((*ObjPtr)->TryGetNumberField(TEXT("algo_speed"), Speed))
		{
			P.AlgoTargetSpeed = float(Speed);
		}
		CustomGlobalPresets.Add(MoveTemp(P));
	}
}

void FTestPlatformHoloHost::SaveGlobalScenePresets() const
{
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FGlobalScenePreset& P : CustomGlobalPresets)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), P.Name);
		Obj->SetStringField(TEXT("summary"), P.Summary);
		Obj->SetStringField(TEXT("map"), P.MapId);
		Obj->SetStringField(TEXT("route"), P.RoutePresetId);
		Obj->SetStringField(TEXT("ego_blueprint"), P.EgoBlueprint);
		Obj->SetObjectField(TEXT("ego_custom"), SerializeEgoCustomConfig(P.EgoCustom));
		Obj->SetStringField(TEXT("weather"), P.WeatherId);
		if (P.WeatherCustomParams.Num() > 0)
		{
			TSharedRef<FJsonObject> WObj = MakeShared<FJsonObject>();
			for (const auto& Pair : P.WeatherCustomParams)
			{
				WObj->SetNumberField(Pair.Key, Pair.Value);
			}
			Obj->SetObjectField(TEXT("weather_custom"), WObj);
		}
		Obj->SetStringField(TEXT("traffic"), P.TrafficId);
		Obj->SetStringField(TEXT("algo"), P.AlgoId);
		Obj->SetStringField(TEXT("algo_behavior"), P.AlgoBehavior);
		Obj->SetNumberField(TEXT("algo_speed"), P.AlgoTargetSpeed);
		Arr.Add(MakeShared<FJsonValueObject>(Obj));
	}
	FString OutStr;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
	if (FJsonSerializer::Serialize(Arr, Writer))
	{
		const FString FilePath = FPaths::Combine(
			FPaths::ProjectSavedDir(), TEXT("holo"), TEXT("global_scene_presets.json"));
		FFileHelper::SaveStringToFile(OutStr, *FilePath);
	}
}

void FTestPlatformHoloHost::RebuildGlobalPresetList()
{
	if (!GlobalPresetListBox.IsValid())
	{
		return;
	}
	GlobalPresetListBox->ClearChildren();
	const TWeakPtr<FTestPlatformHoloHost> HostWeak = SharedThis(this);

	// 3 built-in full-scenario presets
	TArray<FGlobalScenePreset> BuiltIns;
	{
		FGlobalScenePreset P;
		P.Name = TEXT("内置 · 晴天城区巡航");
		P.Summary = TEXT("Town10HD · 环线 · 晴正午 · 轻度交通 · 原厂 Model 3");
		P.bBuiltIn = true;
		P.MapId = TEXT("Town10HD");
		P.RoutePresetId = TEXT("loop");
		P.EgoBlueprint = TEXT("vehicle.tesla.model3");
		P.EgoCustom = FEgoCustomConfig();
		P.WeatherId = TEXT("ClearNoon");
		P.TrafficId = TEXT("light");
		P.AlgoId = TEXT("carla.behavior");
		P.AlgoBehavior = TEXT("normal");
		P.AlgoTargetSpeed = 50.f;
		BuiltIns.Add(MoveTemp(P));
	}
	{
		FGlobalScenePreset P;
		P.Name = TEXT("内置 · 暴雨夜航极限");
		P.Summary = TEXT("Town10HD · 路口穿行 · 暴雨 · 标准交通 · 竞速红赛道运动");
		P.bBuiltIn = true;
		P.MapId = TEXT("Town10HD");
		P.RoutePresetId = TEXT("turns");
		P.EgoBlueprint = TEXT("vehicle.tesla.model3");
		P.EgoCustom.bUseCustomColor = true;
		P.EgoCustom.PaintColor = FColor(208, 28, 36, 255);
		P.EgoCustom.LightMask = (1u << 0) | (1u << 1);
		P.EgoCustom.bCustomPhysics = true;
		P.EgoCustom.MaxTorque = 620.f;
		P.EgoCustom.FrictionMultiplier = 1.45f;
		P.WeatherId = TEXT("HardRainNoon");
		P.TrafficId = TEXT("standard");
		P.AlgoId = TEXT("carla.behavior");
		P.AlgoBehavior = TEXT("cautious");
		P.AlgoTargetSpeed = 40.f;
		BuiltIns.Add(MoveTemp(P));
	}
	{
		FGlobalScenePreset P;
		P.Name = TEXT("内置 · 拥堵环线压测");
		P.Summary = TEXT("Town01 · 环线 · 晴黄昏 · 拥堵交通 · 烈焰橙工程重载");
		P.bBuiltIn = true;
		P.MapId = TEXT("Town01");
		P.RoutePresetId = TEXT("loop");
		P.EgoBlueprint = TEXT("vehicle.lincoln.mkz_2020");
		P.EgoCustom.bUseCustomColor = true;
		P.EgoCustom.PaintColor = FColor(236, 108, 22, 255);
		P.EgoCustom.LightMask = (1u << 0) | (1u << 9);
		P.EgoCustom.bCustomPhysics = true;
		P.EgoCustom.bTerramechanics = true;
		P.EgoCustom.Mass = 2600.f;
		P.WeatherId = TEXT("ClearSunset");
		P.TrafficId = TEXT("dense");
		P.AlgoId = TEXT("carla.behavior");
		P.AlgoBehavior = TEXT("aggressive");
		P.AlgoTargetSpeed = 60.f;
		BuiltIns.Add(MoveTemp(P));
	}

	auto AddPresetCard = [&](const FGlobalScenePreset& Preset)
	{
		const FGlobalScenePreset Captured = Preset;
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			[
				SNew(SButton)
				.ButtonStyle(&HoloCustomChipIdleStyle())
				.ContentPadding(FMargin(10.f, 6.f))
				.Cursor(EMouseCursor::Hand)
				.OnClicked_Lambda([HostWeak, Captured]()
				{
					if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
					{
						H->ApplyGlobalScenePreset(Captured);
					}
					return FReply::Handled();
				})
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(FText::FromString(Preset.Name))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 10.f))
						.ColorAndOpacity(Preset.bBuiltIn ? HoloHex(146, 226, 248) : HoloHex(240, 250, 255))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 0.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(Preset.Summary.IsEmpty()
							? FString::Printf(TEXT("%s · %s · %s"), *Preset.MapId, *Preset.WeatherId, *Preset.TrafficId)
							: Preset.Summary))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Regular"), 8.5f))
						.ColorAndOpacity(HoloHex(140, 188, 210))
					]
				]
			];

		if (!Preset.bBuiltIn)
		{
			const FString DelName = Preset.Name;
			Row->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Fill)
				.Padding(FMargin(4.f, 0.f, 0.f, 0.f))
				[
					SNew(SButton)
					.ButtonStyle(&HoloCustomChipIdleStyle())
					.ContentPadding(FMargin(8.f, 6.f))
					.VAlign(VAlign_Center)
					.Cursor(EMouseCursor::Hand)
					.ToolTipText(FText::FromString(FString::Printf(TEXT("删除全局预设「%s」"), *DelName)))
					.OnClicked_Lambda([HostWeak, DelName]()
					{
						if (TSharedPtr<FTestPlatformHoloHost> H = HostWeak.Pin())
						{
							H->OnDeleteGlobalScenePreset(DelName);
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("×")))
						.Font(MakeHoloFont(EHoloFontRole::Sans, FName("Bold"), 11.f))
						.ColorAndOpacity(HoloHex(252, 108, 130))
					]
				];
		}

		GlobalPresetListBox->AddSlot()
			.AutoHeight()
			.Padding(FMargin(0.f, 0.f, 0.f, 5.f))
			[
				Row
			];
	};

	for (const FGlobalScenePreset& B : BuiltIns)
	{
		AddPresetCard(B);
	}
	if (CustomGlobalPresets.Num() > 0)
	{
		GlobalPresetListBox->AddSlot()
			.AutoHeight()
			.Padding(FMargin(0.f, 4.f, 0.f, 6.f))
			[
				SNew(SBox).HeightOverride(1.f)
				[
					SNew(SImage)
					.Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.ColorAndOpacity(HoloHex(34, 211, 238, 0.30f))
				]
			];
		for (const FGlobalScenePreset& C : CustomGlobalPresets)
		{
			AddPresetCard(C);
		}
	}
}

void FTestPlatformHoloHost::OnSaveGlobalScenePreset()
{
	LoadGlobalScenePresets();
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid())
	{
		return;
	}
	FString Name = PendingGlobalPresetName.TrimStartAndEnd();
	if (Name.IsEmpty() && GlobalPresetNameInput.IsValid())
	{
		Name = GlobalPresetNameInput->GetText().ToString().TrimStartAndEnd();
	}
	if (Name.IsEmpty())
	{
		Name = FString::Printf(TEXT("场景方案 %d"), CustomGlobalPresets.Num() + 1);
	}

	FGlobalScenePreset Snap;
	Snap.Name = Name;
	Snap.bBuiltIn = false;
	Snap.MapId = P->Config.MapId;
	Snap.RoutePresetId = P->Config.RoutePresetId;
	Snap.EgoBlueprint = P->Config.EgoBlueprint;
	Snap.EgoCustom = P->Config.EgoCustom;
	Snap.WeatherId = P->Config.WeatherId;
	Snap.WeatherCustomParams = P->Config.WeatherCustomParams;
	Snap.TrafficId = P->Config.TrafficId;
	Snap.AlgoId = P->Config.AlgoId;
	if (const FAlgoParamValue* Beh = P->Config.AlgoParams.Find(TEXT("behavior")))
	{
		Snap.AlgoBehavior = Beh->StringValue;
	}
	if (const FAlgoParamValue* Spd = P->Config.AlgoParams.Find(TEXT("target_speed_kmh")))
	{
		Snap.AlgoTargetSpeed = Spd->Number;
	}
	Snap.Summary = FString::Printf(TEXT("%s · %s · %s · %s"),
		*Snap.MapId, *Snap.WeatherId, *Snap.TrafficId, *Snap.EgoBlueprint);

	FGlobalScenePreset* Existing = CustomGlobalPresets.FindByPredicate(
		[&Name](const FGlobalScenePreset& Item) { return Item.Name == Name; });
	if (Existing != nullptr)
	{
		*Existing = MoveTemp(Snap);
	}
	else
	{
		CustomGlobalPresets.Add(MoveTemp(Snap));
	}
	PendingGlobalPresetName.Reset();
	if (GlobalPresetNameInput.IsValid())
	{
		GlobalPresetNameInput->SetText(FText::GetEmpty());
	}
	SaveGlobalScenePresets();
	RebuildGlobalPresetList();
	P->SetStatus(FString::Printf(TEXT("已保存全局场景配置「%s」"), *Name));
}

void FTestPlatformHoloHost::OnDeleteGlobalScenePreset(const FString& Name)
{
	LoadGlobalScenePresets();
	const int32 Removed = CustomGlobalPresets.RemoveAll(
		[&Name](const FGlobalScenePreset& Item) { return Item.Name == Name; });
	if (Removed > 0)
	{
		SaveGlobalScenePresets();
		RebuildGlobalPresetList();
		if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
		{
			P->SetStatus(FString::Printf(TEXT("已删除全局场景配置「%s」"), *Name));
		}
	}
}

void FTestPlatformHoloHost::ApplyGlobalScenePreset(const FGlobalScenePreset& Preset)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	CloseGlobalPresetPanel();

	const bool bMapChanged = !Preset.MapId.IsEmpty() && Preset.MapId != P->Config.MapId;
	if (!Preset.RoutePresetId.IsEmpty())
	{
		P->Config.RoutePresetId = Preset.RoutePresetId;
	}
	if (!Preset.EgoBlueprint.IsEmpty())
	{
		P->Config.EgoBlueprint = Preset.EgoBlueprint;
	}
	P->Config.EgoCustom = Preset.EgoCustom;
	if (!P->Config.EgoBlueprint.IsEmpty())
	{
		LoadEgoCustomProfiles();
		PerVehicleEgoConfigs.Add(P->Config.EgoBlueprint, P->Config.EgoCustom);
		PerVehicleActivePresetName.Add(P->Config.EgoBlueprint, Preset.Name);
		SaveEgoCustomProfiles();
	}
	if (!Preset.TrafficId.IsEmpty())
	{
		P->Config.TrafficId = Preset.TrafficId;
	}
	if (!Preset.AlgoId.IsEmpty())
	{
		P->Config.AlgoId = Preset.AlgoId;
	}
	if (!Preset.AlgoBehavior.IsEmpty())
	{
		FAlgoParamValue& V = P->Config.AlgoParams.FindOrAdd(TEXT("behavior"));
		V.Type = TEXT("enum");
		V.StringValue = Preset.AlgoBehavior;
		V.bUserSet = true;
	}
	if (Preset.AlgoTargetSpeed > 0.f)
	{
		FAlgoParamValue& V = P->Config.AlgoParams.FindOrAdd(TEXT("target_speed_kmh"));
		V.Type = TEXT("number");
		V.Number = Preset.AlgoTargetSpeed;
		V.bUserSet = true;
	}
	if (!Preset.WeatherId.IsEmpty())
	{
		P->Config.WeatherId = Preset.WeatherId;
		P->Config.WeatherCustomParams = Preset.WeatherCustomParams;
	}

	P->RebuildVehicles();
	P->RebuildRouteChips();
	P->RebuildWeather();
	P->RebuildAgent();
	P->RebuildSummary();

	if (bMapChanged)
	{
		// Triggers async LoadPackageAsync + preview_map with the entire new config.
		P->OnSelectMap(Preset.MapId);
	}
	else
	{
		// Same map: apply weather + route + ego live with zero map reload!
		if (P->Api.IsValid() && !P->SessionId.IsEmpty())
		{
			P->Api->SetWeather(P->SessionId, P->Config.WeatherId, P->Config.WeatherCustomParams, nullptr);
			P->Api->SetRoute(P->SessionId, true, true, P->Config.RoutePresetId, nullptr);
		}
		PostEgoCustomization();
	}
	if (bVehicleCustomizeMode)
	{
		RebuildVehicleCustomizerContent();
	}
	P->SetStatus(FString::Printf(TEXT("已载入全局场景配置「%s」"), *Preset.Name));
}
