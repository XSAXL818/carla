#include "TestPlatformHoloHost.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateLayoutTransform.h"
#include "STestPlatformUI.h"
#include "Styling/CoreStyle.h"
#include "TestPlatformApi.h"
#include "TestPlatformHoloGeometry.h"
#include "TestPlatformLog.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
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

	/** A rectangle in design space. The struct and every value live in the
	 *  generated header, so a hotspot can never drift from the baked artwork. */
	using HoloGeo::FHoloRect;

	/** The eight custom-weather sliders, in the order the artwork draws them. */
	const TCHAR* const WeatherSliderKeys[8] = {
		TEXT("sun_azimuth_angle"), TEXT("wetness"), TEXT("cloudiness"), TEXT("fog_density"),
		TEXT("precipitation"), TEXT("wind_intensity"), TEXT("precipitation_deposits"), TEXT("dust_storm") };

	/** The three header tabs. The first one is the page that exists; the two
	 *  others are reserved and answer with a note when they are clicked. */
	const TCHAR* const TabNames[3] = { TEXT("场景配置"), TEXT("场景库"), TEXT("AI创建") };

	/** The frames of one vehicle's turntable sheet. */
	constexpr int32 VehicleFrameCount = 24;

	/** How fast the turntable turns while the pointer rests on a slot. */
	constexpr float VehicleFramesPerSecond = 12.f;

	/** The aspect of one frame of a turntable sheet (246x98), as the
	 *  renderer produced it. It is only a fallback: once the texture is
	 *  built, its real size is measured. */
	constexpr float VehicleFrameAspect = 246.f / 98.f;

	/** The eight turntable sheets, one per pedestal slot. They are rendered
	 *  offline (tools/holo/render_vehicle_shots.py) and imported as textures;
	 *  each sheet holds the 24 frames of one turn side by side. */
	const TCHAR* const VehicleTexIds[8] = {
		TEXT("T_Veh_tesla_model3"), TEXT("T_Veh_lincoln_mkz"), TEXT("T_Veh_audi_tt"),
		TEXT("T_Veh_mercedes_ccc"), TEXT("T_Veh_nissan_patrol"), TEXT("T_Veh_dodge_charger"),
		TEXT("T_Veh_mini_cooper"), TEXT("T_Veh_kia_niro") };

	/** The five weather chips; the fifth is the synthetic custom preset. */
	const TCHAR* const WeatherPresetIds[4] = {
		TEXT("ClearNoon"), TEXT("CloudyNoon"), TEXT("HardRainNoon"), TEXT("ClearSunset") };

	/** The eight pedestal slots, in the order the artwork draws them. */
	const TCHAR* const VehicleIds[8] = {
		TEXT("vehicle.tesla.model3"), TEXT("vehicle.lincoln.mkz"), TEXT("vehicle.ue4.audi.tt"),
		TEXT("vehicle.ue4.mercedes.ccc"), TEXT("vehicle.nissan.patrol"), TEXT("vehicle.dodge.charger"),
		TEXT("vehicle.mini.cooper"), TEXT("vehicle.kia.niro") };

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

	/** The four map cards, in the order the artwork draws them. */
	const TCHAR* const MapCardIds[4] = {
		TEXT("Town10HD"), TEXT("Town01"), TEXT("Town04"), TEXT("Town07") };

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
		/** The left region is 402x1004 at (14, 66); the list is its inner area. */
		constexpr float ListX = 24.f;
		/**
	 * The list starts below the section title: the 01 number and the Chinese
	 * title occupy design y 76..100 (T009/T010), so the cards begin at 108.
	 * The list keeps its old bottom edge (1060, ten pixels above the region's
	 * bottom at 1070).
	 */
	constexpr float ListY = 108.f;
		constexpr float ListW = 390.f;
		constexpr float ListH = 952.f;

		/** One card. The old "big" card was 382x400 and swallowed the panel;
		 *  these rows are 255 tall, so the selected one is no longer twice the
		 *  size of the others. Four of them are taller than the column, which
		 *  is what makes the list actually scroll instead of just fitting. */
		constexpr float CardW = 370.f;
		constexpr float CardH = 255.f;
		constexpr float CardGap = 14.f;

		/** The slot one card occupies in the list. The card sits in the slot's
		 *  top-left corner; the room on the right and the bottom is what the
		 *  selected card grows into, so no card below it has to move. */
		constexpr float SlotW = 385.f;
		constexpr float SlotH = 266.f;
		/** How much the selected card grows, from its own top-left corner. */
		constexpr float ActiveScale = 1.04f;

		/** The screenshot inside a card, and the name under it. The shot keeps
		 *  16:9, which is what a game window gives you, so a capture does not
		 *  have to be cropped to look right. */
		constexpr float ShotX = 10.f;
		constexpr float ShotY = 8.f;
		constexpr float ShotW = 350.f;
		constexpr float ShotH = 197.f;
		constexpr float NameX = 16.f;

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
// SHoloSlider
//
// The eight weather sliders are baked into the region texture, so the track
// and the knob are a picture. This widget owns the input and repaints the
// filled part and the knob on top of that picture, which is what makes the
// control follow the value instead of only looking like it does.
// ---------------------------------------------------------------------- //

class SHoloSlider : public SLeafWidget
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
		return FVector2D(387.5f, 16.f);
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		const float Fraction = FMath::Clamp(CurrentFraction(), 0.f, 1.f);
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		// The baked track sits 7.5 units below the top of this box (the
		// artwork puts the track at y+17.5 and the hotspot at y+10), so the
		// knob lands on the track instead of floating above it.
		constexpr float TrackY = 7.5f;
		const FLinearColor Cyan(0.133f, 0.827f, 0.933f, 1.f);
		const FLinearColor Core(0.016f, 0.063f, 0.118f, 1.f);
		// The knob is a circle, the way the artwork used to bake it: a rounded
		// box whose corner radius is half its size is a circle, and it needs
		// no texture. The brushes are process level statics, because the draw
		// element only keeps a raw pointer to them.
		static const TSharedRef<FSlateBrush> KnobBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::White, 5.f, FVector2f(10.f, 10.f));
		static const TSharedRef<FSlateBrush> KnobCoreBrush = MakeShared<FSlateRoundedBoxBrush>(
			FLinearColor::White, 2.f, FVector2f(4.f, 4.f));
		if (Fraction > 0.f)
		{
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(
					FVector2f(FMath::Max(3.f, Size.X * Fraction), 3.f),
					FSlateLayoutTransform(FVector2f(0.f, TrackY))),
				White, ESlateDrawEffect::None, Cyan);
		}
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
			AllottedGeometry.ToPaintGeometry(
				FVector2f(10.f, 10.f),
				FSlateLayoutTransform(FVector2f(Size.X * Fraction - 5.f, TrackY - 3.5f))),
			&KnobBrush.Get(), ESlateDrawEffect::None, Cyan);
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 2,
			AllottedGeometry.ToPaintGeometry(
				FVector2f(4.f, 4.f),
				FSlateLayoutTransform(FVector2f(Size.X * Fraction - 2.f, TrackY - 1.f))),
			&KnobCoreBrush.Get(), ESlateDrawEffect::None, Core);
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
		return FVector2D(1039.f, 566.f);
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
	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bHovered = Pinned.IsValid() && Pinned->IsVehicleHovered(Index);
		const bool bSelected = Pinned.IsValid() && Pinned->IsVehicleSelected(Index);
		const float TargetWash = bHovered ? 0.12f : 0.f;
		const float NextWash = HoloFadeStep(WashAlpha, TargetWash, DeltaSeconds, 14.f);
		const float TargetBright = bSelected
			? 0.75f + 0.25f * (Pinned.IsValid() ? Pinned->HoloBreath(2.2f) : 0.5f)
			: 0.75f;
		const bool bChanged = !FMath::IsNearlyEqual(NextWash, WashAlpha, 0.002f)
			|| !FMath::IsNearlyEqual(TargetBright, SelectBrightness, 0.002f);
		WashAlpha = NextWash;
		SelectBrightness = TargetBright;
		if (bChanged || bSelected)
		{
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bSelected = Pinned.IsValid() && Pinned->IsVehicleSelected(Index);

		if (Brush->GetResourceObject() != nullptr)
		{
			// The sheet holds the frames side by side, so a frame is a slice
			// of it: the brush's UV region is the frame, and the slice is
			// drawn into the picture area of the slot.
			//
			// The sheet's pixel size is only known once the texture is
			// built: right after it is loaded it still reports the 32x32
			// placeholder, and a frame measured on that is a sliver. So the
			// size is read at paint time, and until the real one is there the
			// aspect the renderer used (246x98) is assumed.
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
			float Width = Size.X;
			float Height = Width / Aspect;
			if (Height > PictureHeight)
			{
				Height = PictureHeight;
				Width = Height * Aspect;
			}
			const float U = float(CurrentFrame()) / float(VehicleFrameCount);
			Brush->SetUVRegion(FBox2f(FVector2f(U, 0.f),
				FVector2f(U + 1.f / float(VehicleFrameCount), 1.f)));
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2f(Width, Height),
					FSlateLayoutTransform(FVector2f((Size.X - Width) * 0.5f, 0.f))),
				Brush.Get(), ESlateDrawEffect::None, FLinearColor::White);
		}

		// The pointer is on the slot: the same faint teal wash the invisible
		// hotspots use, so the slot reads as a control and not as a picture.
		// The wash fades in and out: the slot answers the pointer instead of
		// blinking at it.
		if (WashAlpha > 0.001f)
		{
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
				AllottedGeometry.ToPaintGeometry(FVector2f(Size.X, PictureHeight),
					FSlateLayoutTransform(FVector2f::ZeroVector)),
				White, ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, WashAlpha));
		}

		// The vehicle in force wears a cyan frame, like a chosen route chip:
		// four thin edges, because a fill would cover the car.
		if (bSelected)
		{
			// The frame of the vehicle in force breathes: the mark stays on,
			// but it stops being a static sticker.
			FLinearColor Cyan(0.133f, 0.827f, 0.933f, SelectBrightness);
			const float Thickness = 1.5f;
			const float Bottom = PictureHeight;
			auto Edge = [&](const FVector2f& Offset, const FVector2f& Dim)
			{
				FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 2,
					AllottedGeometry.ToPaintGeometry(Dim, FSlateLayoutTransform(Offset)),
					White, ESlateDrawEffect::None, Cyan);
			};
			Edge(FVector2f(0.f, 0.f), FVector2f(Size.X, Thickness));
			Edge(FVector2f(0.f, Bottom - Thickness), FVector2f(Size.X, Thickness));
			Edge(FVector2f(0.f, 0.f), FVector2f(Thickness, Bottom));
			Edge(FVector2f(Size.X - Thickness, 0.f), FVector2f(Thickness, Bottom));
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
		if (TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin())
		{
			Pinned->OnSelectVehicle(Index);
		}
		return FReply::Handled();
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

private:
	/** The frame on screen: the turntable only turns under the pointer. */
	int32 CurrentFrame() const
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		if (!Pinned.IsValid() || !Pinned->IsVehicleHovered(Index))
		{
			return 0;
		}
		const int32 Frame = FMath::FloorToInt(Pinned->VehicleFrame() * float(VehicleFrameCount));
		return FMath::Clamp(Frame, 0, VehicleFrameCount - 1);
	}

	TWeakPtr<FTestPlatformHoloHost> Host;
	int32 Index = 0;
	float PictureHeight = 39.f;
	TSharedPtr<FSlateBrush> Brush;
	/** The live opacity of the hover wash. */
	float WashAlpha = 0.f;

public:
	/** The wash's live opacity: the log reads it to show the fade. */
	float CurrentWash() const { return WashAlpha; }

private:
	/** The live brightness of the frame of the vehicle in force. */
	float SelectBrightness = 0.75f;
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
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(1.f, 1.f);
	}

	/**
	 * The tab's own animation: the wash and the edges fade in and out, so a
	 * tab that comes under the pointer, or takes over, answers the change
	 * instead of switching.
	 */
	virtual void AnimateHolo(float DeltaSeconds) override
	{
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		const bool bActive = Pinned.IsValid() && Pinned->IsTabActive(Index);
		const bool bHovered = Pinned.IsValid() && Pinned->IsTabHovered(Index);
		float TargetWash = 0.f;
		if (bActive && bHovered) { TargetWash = 0.20f; }
		else if (bHovered) { TargetWash = 0.14f; }
		else if (bActive) { TargetWash = 0.12f; }
		const float TargetEdge = (bActive || bHovered) ? 1.f : 0.f;
		const float NextWash = HoloFadeStep(WashAlpha, TargetWash, DeltaSeconds, 14.f);
		const float NextEdge = HoloFadeStep(EdgeBlend, TargetEdge, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(NextWash, WashAlpha, 0.002f)
			|| !FMath::IsNearlyEqual(NextEdge, EdgeBlend, 0.002f))
		{
			WashAlpha = NextWash;
			EdgeBlend = NextEdge;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(AllottedGeometry.GetLocalSize());

		// The wash: cyan at 0.14 under the pointer, 0.12 on the tab in force,
		// 0.20 when it is both. The value is the animated one, so the wash
		// arrives and leaves instead of switching.
		const float Alpha = WashAlpha;
		if (Alpha > 0.001f)
		{
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
				AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(FVector2f::ZeroVector)),
				Brush.Get(), ESlateDrawEffect::None,
				FLinearColor(0.133f, 0.827f, 0.933f, Alpha));
		}

		// Four 1px edges: dim normally, one step brighter when hovered or in force.
		const FLinearColor IdleEdge = Srgb(0.114f, 0.227f, 0.322f);    // #1D3A52
		const FLinearColor BrightEdge = Srgb(0.180f, 0.498f, 0.549f);  // #2E7F8C
		const FLinearColor Edge(
			FMath::Lerp(IdleEdge.R, BrightEdge.R, EdgeBlend),
			FMath::Lerp(IdleEdge.G, BrightEdge.G, EdgeBlend),
			FMath::Lerp(IdleEdge.B, BrightEdge.B, EdgeBlend),
			1.f);
		// One closed polyline rather than four boxes: a 1px-wide box whose origin
		// lands on a half pixel rounds to zero width and is not drawn at all, which
		// is how the second and third tabs lost their left edge at 1600x900.
		TArray<FVector2f> Outline;
		Outline.Add(FVector2f(0.f, 0.f));
		Outline.Add(FVector2f(Size.X, 0.f));
		Outline.Add(FVector2f(Size.X, Size.Y));
		Outline.Add(FVector2f(0.f, Size.Y));
		Outline.Add(FVector2f(0.f, 0.f));
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
			AllottedGeometry.ToPaintGeometry(), MoveTemp(Outline),
			ESlateDrawEffect::None, Edge, true, 1.f);
		return LayerId + 2;
	}

private:
	TWeakPtr<FTestPlatformHoloHost> Host;
	int32 Index = 0;
	TSharedPtr<FSlateBrush> Brush;
	/** The live opacity of the wash. */
	float WashAlpha = 0.f;
	/** How far the edges have moved from idle to the brighter tone. */
	float EdgeBlend = 0.f;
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
	 * The glow breathes: its brightness rises and falls on a slow sine, so the
	 * selected card reads as "in force" without a single pixel moving.
	 */
	virtual void AnimateHolo(float DeltaSeconds) override
	{
		if (GetVisibility() == EVisibility::Collapsed)
		{
			return;
		}
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& AllottedGeometry,
		const FSlateRect&, FSlateWindowElementList& OutDrawElements, int32 LayerId,
		const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(AllottedGeometry.GetLocalSize());
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		const TSharedPtr<FTestPlatformHoloHost> Pinned = Host.Pin();
		// 0.70 .. 1.00 over 1.8 s: alive, but slow enough not to look like a
		// blinking warning light.
		const float Breath = Pinned.IsValid() ? Pinned->HoloBreath(BreathPeriod) : 0.5f;
		const float Brightness = 0.70f + 0.30f * Breath;
		// Six rings, each 1.5px further in and fainter: a soft falloff that needs
		// no texture and never leaves the card.
		for (int32 Ring = 0; Ring < 6; ++Ring)
		{
			const float Inset = 1.5f + Ring * 1.5f;
			FLinearColor Color = Srgb(0.133f, 0.827f, 0.933f);   // #22D3EE
			Color.A = 0.20f * (1.f - float(Ring) / 6.f) * Brightness;
			auto Band = [&](const FVector2f& Offset, const FVector2f& Dim)
			{
				FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
					AllottedGeometry.ToPaintGeometry(Dim, FSlateLayoutTransform(Offset)),
					White, ESlateDrawEffect::None, Color);
			};
			Band(FVector2f(Inset, Inset), FVector2f(Size.X - 2.f * Inset, 1.5f));
			Band(FVector2f(Inset, Size.Y - Inset - 1.5f), FVector2f(Size.X - 2.f * Inset, 1.5f));
			Band(FVector2f(Inset, Inset), FVector2f(1.5f, Size.Y - 2.f * Inset));
			Band(FVector2f(Size.X - Inset - 1.5f, Inset), FVector2f(1.5f, Size.Y - 2.f * Inset));
		}
		return LayerId + 1;
	}

private:
	/** Seconds of one breath of the glow. */
	static constexpr float BreathPeriod = 1.8f;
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

// ---------------------------------------------------------------------- //
// STestPlatformHoloShell
// ---------------------------------------------------------------------- //

class STestPlatformHoloShell : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(STestPlatformHoloShell) {}
		SLATE_ARGUMENT(TWeakPtr<FTestPlatformHoloHost>, Host)
		SLATE_ARGUMENT(TSharedPtr<SWidget>, Cockpit)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Host = InArgs._Host;
		const TSharedRef<SWidget> CockpitWidget = InArgs._Cockpit.IsValid()
			? InArgs._Cockpit.ToSharedRef()
			: SNullWidget::NullWidget;

		ChildSlot
		[
			// The cockpit's own root is a ScaleBox, but it can only fit what it is
			// given. Pinning the whole overlay to the design size and scaling that
			// once here is what keeps a hotspot on top of the picture it belongs to
			// at any window size.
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
						CockpitWidget
					]
					+ SOverlay::Slot()
					[
						BuildOverlay()
					]
				]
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

private:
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
			TFunction<void(FTestPlatformHoloHost&)> Action)
		{
			Canvas->AddSlot()
				.Position(FVector2D(Rect.X, Rect.Y))
				.Size(FVector2D(Rect.W, Rect.H))
				[
					SNew(SButton)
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
					]
				];
		};

		// ---- header ---------------------------------------------------------
		AddHotspot(HoloGeo::HeaderReload,
			[](FTestPlatformHoloHost& H) { H.OnReloadCatalog(); });
		AddHotspot(HoloGeo::HeaderEnterWorld,
			[](FTestPlatformHoloHost& H) { H.OnEnterWorld(); });

		// ---- the three header tabs --------------------------------------------
		// The page that exists and two reserved ones. The underline under the
		// tab in force is drawn here, because the artwork cannot know which
		// tab is in force. A reserved tab is a hotspot as well: it answers
		// with a note in the status line instead of switching.
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
			{
				for (int32 i = 0; i < 3; ++i)
				{
					const FHoloRect Rect = HoloGeo::HoloTab[i];
					const FHoloRect Box = HoloGeo::HoloTabFrame[i];
					const FHoloRect Under = HoloGeo::HoloTabUnderline[i];

					// The tab's own box: a wash and four 1px edges, inset 2px inside the
					// click rect so two neighbours leave a 4px gap and each one keeps four
					// sides of its own.
					TSharedRef<SHoloTabArt> Art = SNew(SHoloTabArt)
						.Host(HostWeak)
						.Index(i);
					Canvas->AddSlot()
						.Position(FVector2D(Box.X, Box.Y))
						.Size(FVector2D(Box.W, Box.H))
						[
							Art
						];
					Pinned->SetTabArt(i, Art);

					TSharedRef<SWidget> Underline = SNew(SBorder)
						.BorderImage(&CyanBrush.Get())
						.Padding(0.f);
					Underline->SetVisibility(EVisibility::Collapsed);
					Canvas->AddSlot()
						.Position(FVector2D(Under.X, Under.Y))
						.Size(FVector2D(Under.W, Under.H))
						[
							Underline
						];
					Pinned->SetTabUnderline(i, Underline);

					// The click rect keeps its geometry; the button is built here instead
					// of through AddHotspot because a tab also has to tell the host when
					// the pointer comes and goes.
					Canvas->AddSlot()
						.Position(FVector2D(Rect.X, Rect.Y))
						.Size(FVector2D(Rect.W, Rect.H))
						[
							SNew(SButton)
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
								]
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
				const FHoloRect Badge = HoloGeo::HoloVehicleBadge[i];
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

				TSharedRef<SWidget> BadgeWidget = SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FLinearColor(0.96f, 0.62f, 0.04f, 1.f))
					.Padding(FMargin(6.f, 1.f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Selected")))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold", 11))
						.Justification(ETextJustify::Center)
						.ColorAndOpacity(FLinearColor(0.02f, 0.06f, 0.12f, 1.f))
					];
				BadgeWidget->SetVisibility(EVisibility::Collapsed);
				Canvas->AddSlot()
					.Position(FVector2D(Badge.X, Badge.Y))
					.Size(FVector2D(Badge.W, Badge.H))
					[
						BadgeWidget
					];
				Pinned->SetVehicleBadge(i, BadgeWidget);
			}
			Pinned->LoadVehicleAssets();
		}

		// ---- weather ---------------------------------------------------------
		AddHotspot(HoloGeo::WeatherReset,
			[](FTestPlatformHoloHost& H) { H.OnResetWeather(); });
		for (int32 i = 0; i < 5; ++i)
		{
			AddHotspot(HoloGeo::WeatherPresets[i],
				[i](FTestPlatformHoloHost& H) { H.OnSelectWeatherPreset(i); });
		}
		// The five weather chips share one idle background now, so the chip in
		// force is marked with a cyan frame drawn here: the artwork cannot
		// know which one is chosen, and a baked frame left "custom" lit all
		// the time. Exactly one frame is visible, so the five stay exclusive.
		{
			if (TSharedPtr<FTestPlatformHoloHost> Pinned = HostWeak.Pin())
			{
				for (int32 i = 0; i < 5; ++i)
				{
					const FHoloRect Rect = HoloGeo::WeatherPresets[i];
					TSharedRef<SHoloSelectionFrame> FrameWidget = SNew(SHoloSelectionFrame);
					Canvas->AddSlot()
						.Position(FVector2D(Rect.X, Rect.Y))
						.Size(FVector2D(Rect.W, Rect.H))
						[
							FrameWidget
						];
					Pinned->AddSelectionFrame(SelGroup::WeatherPreset, i, FrameWidget);
				}
			}
		}
		for (int32 i = 0; i < 8; ++i)
		{
			const FHoloRect Rect = WeatherSliderRect(i);
			Canvas->AddSlot()
				.Position(FVector2D(Rect.X, Rect.Y))
				.Size(FVector2D(Rect.W, Rect.H))
				[
					SNew(SHoloSlider)
					.Host(HostWeak)
					.Index(i)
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
				.Font(FCoreStyle::GetDefaultFontStyle("Regular", 15))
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

		return Canvas;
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
		TSharedPtr<SWidget> Cockpit;
		if (HoloWidget.IsValid())
		{
			Cockpit = HoloWidget->TakeWidget();
		}
		SAssignNew(Shell, STestPlatformHoloShell)
			.Host(SharedThis(this))
			.Cockpit(Cockpit);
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
	// The cockpit offers two renderers -- the racing line and the debug lines --
	// so the backend has to be one of them while the cockpit is up: a chip that
	// named a third one would be a lie about what is painted. The backend's own
	// default is the geometric band, which this cockpit does not offer, so it is
	// pulled back to the racing line here. Rate limited, so a backend that is
	// offline does not turn this into a request per frame.
	if (P->Api.IsValid())
	{
		const FString Current = P->RendererValue;
		if (Current != TEXT("racing") && Current != TEXT("debug")
			&& Now - LastRendererPulledAt >= 1.0)
		{
			LastRendererPulledAt = Now;
			P->RendererValue = TEXT("racing");
			P->Api->SetRouteRenderer(P->RendererValue, nullptr);
			UE_LOG(LogTestPlatformHolo, Log,
				TEXT("cockpit: renderer '%s' is not one of the two this cockpit offers; switched to 'racing'"),
				*Current);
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
	if (P->OnViewRectChanged)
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
			const FVector4 Band = FreeViewRect();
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
			UE_LOG(LogTestPlatformHolo, Log,
				TEXT("cockpit: anim t=%.2f breath=%.3f scale=%.3f/%.3f/%.3f/%.3f target=%.2f underline=%.2f badge=%.2f wash=%.3f flight=%d"),
				HoloClockSeconds, HoloBreath(1.8f),
				MapCardScale[0], MapCardScale[1], MapCardScale[2], MapCardScale[3],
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
	Shell.Reset();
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
		// A header tab that is neither in force nor hovered.
		Font.TypefaceFontName = FName("Regular");
		Color = Srgb(0.561f, 0.639f, 0.722f);   // #8FA3B8
		break;
	case EEmphasis::TabHover:
		// A header tab under the pointer.
		Font.TypefaceFontName = FName("Regular");
		Color = Srgb(0.839f, 0.894f, 0.941f);   // #D6E4F0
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
			FVector2D(MapList::ShotW, MapList::ShotH));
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

		TSharedRef<SImage> Frame = SNew(SImage).Image(&MapCardFrameIdle);
		TSharedRef<SImage> Shot = SNew(SImage).Image(&MapCardShotBrush[i]);
		TSharedRef<STextBlock> Name = SNew(STextBlock)
			.Text(FText::FromString(MapId))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 18))
			.ColorAndOpacity(MapList::MapTeal());
		TSharedRef<SWidget> Badge = SNew(SBorder)
			.Padding(FMargin(10.f, 3.f))
			.BorderBackgroundColor(MapList::MapTeal())
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("ACTIVE")))
				.Font(FCoreStyle::GetDefaultFontStyle("Bold", 13))
				.ColorAndOpacity(FLinearColor::White)
			];

		MapCardFrames[i] = Frame;
		MapCardShots[i] = Shot;
		MapCardNames[i] = Name;
		MapCardBadges[i] = Badge;
		Badge->SetVisibility(EVisibility::Collapsed);

		TSharedRef<SHoloCardGlow> Glow = SNew(SHoloCardGlow)
			.Host(SharedThis(this));
		Glow->SetVisibility(EVisibility::Collapsed);
		MapCardGlows[i] = Glow;
		RegisterAnimated(AsAnimated(Glow));

		// The card body is 370x255 and sits in the top-left corner of a slot that
		// keeps room on the right and the bottom: the selected card grows into that
		// room from its own top-left corner, so no card below it has to move.
		TSharedRef<SBox> Slot = SNew(SBox)
			.WidthOverride(MapList::SlotW)
			.HeightOverride(MapList::SlotH)
			[
				SNew(SBox)
				.WidthOverride(MapList::CardW)
				.HeightOverride(MapList::CardH)
				[
					SNew(SButton)
					.ButtonStyle(&HoloHotspotStyle())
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
						.HAlign(HAlign_Left)
						.VAlign(VAlign_Top)
						.Padding(FMargin(MapList::ShotX, MapList::ShotY, 0.f, 0.f))
						[
							SNew(SBox)
							.WidthOverride(MapList::ShotW)
							.HeightOverride(MapList::ShotH)
							[
								Shot
							]
						]
						+ SOverlay::Slot()
						.HAlign(HAlign_Left)
						.VAlign(VAlign_Bottom)
						.Padding(FMargin(MapList::NameX, 0.f, 0.f, 7.f))
						[
							Name
						]
						+ SOverlay::Slot()
						.HAlign(HAlign_Right)
						.VAlign(VAlign_Bottom)
						.Padding(FMargin(0.f, 0.f, 14.f, 14.f))
						[
							Badge
						]
						+ SOverlay::Slot()
						[
							Glow
						]
					]
				]
			];
		MapCardBodies[i] = Slot;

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
			SNew(SScrollBox)
			.Orientation(Orient_Vertical)
			// UE 5.8 drives the scroll bar with a plain visibility plus an
			// "always visible" switch; false means it appears only when the
			// list is longer than the panel.
			.ScrollBarVisibility(EVisibility::Visible)
			.ScrollBarAlwaysVisible(false)
			+ SScrollBox::Slot()
			[
				List
			]
		];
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

bool FTestPlatformHoloHost::IsVehicleSelected(int32 Slot) const
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || Slot < 0 || Slot >= UE_ARRAY_COUNT(VehicleIds))
	{
		return false;
	}
	return P->Config.EgoBlueprint == VehicleIds[Slot];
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
		// The badge's opacity carries its state, so the widget has to start at
		// the value the animation thinks it has. Without this every badge would
		// sit at the default opacity of one and all eight would read "Selected".
		Badge->SetRenderOpacity(VehicleBadgeOpacity[Index]);
		Badge->SetVisibility(EVisibility::HitTestInvisible);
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
	// and imported as textures: one sheet per vehicle, the 24 frames of one
	// turn side by side. A sheet that is not there leaves its slot empty --
	// an empty slot is honest, a placeholder that pretends to be a car is not.
	for (int32 i = 0; i < 8; ++i)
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
		if (VehicleSlots[i].IsValid())
		{
			VehicleSlots[i]->SetSheet(VehicleTextures[i].Get());
		}
	}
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
	for (int32 i = 0; i < UE_ARRAY_COUNT(MapCardIds); ++i)
	{
		const bool bActive = (FString(MapCardIds[i]) == Current);
		if (MapCardFrames[i].IsValid())
		{
			MapCardFrames[i]->SetImage(bActive ? &MapCardFrameActive : &MapCardFrameIdle);
		}
		if (MapCardBadges[i].IsValid())
		{
			MapCardBadges[i]->SetVisibility(
				bActive ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
		}
		if (MapCardNames[i].IsValid())
		{
			MapCardNames[i]->SetColorAndOpacity(
				bActive ? FSlateColor(FLinearColor::White) : FSlateColor(MapList::MapTeal()));
		}
		if (MapCardBodies[i].IsValid())
		{
			// The selected card grows from its own top-left corner, into the room its
			// slot keeps on the right and the bottom. The layout size does not change,
			// so the card below it does not move at all. The scale itself is
			// animated: this is only the target, and Tick() moves the card towards
			// it.
			MapCardScaleTarget[i] = bActive ? MapList::ActiveScale : 1.f;
		}
		if (MapCardGlows[i].IsValid())
		{
			MapCardGlows[i]->SetVisibility(
				bActive ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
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
		const float Next = HoloFadeStep(TabUnderlineOpacity[i], Target, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(Next, TabUnderlineOpacity[i], 0.002f))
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
		const float Target = IsVehicleSelected(i) ? 1.f : 0.f;
		const float Next = HoloFadeStep(VehicleBadgeOpacity[i], Target, DeltaSeconds, 14.f);
		if (!FMath::IsNearlyEqual(Next, VehicleBadgeOpacity[i], 0.002f))
		{
			VehicleBadgeOpacity[i] = Next;
			if (VehicleBadges[i].IsValid())
			{
				VehicleBadges[i]->SetRenderOpacity(Next);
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
		const FString SessionWord = bBackendUp
			? P->StateText(P->Session.State)
			: TEXT("未知");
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
	for (int32 i = 0; i < 8; ++i)
	{
		const int32 Index = Text::VehicleName0 + i * 2;
		const bool bChosen = P->Config.EgoBlueprint == VehicleIds[i];
		SetEmphasis(Index, bChosen ? EEmphasis::Active : EEmphasis::Idle);
		if (VehicleBadges[i].IsValid())
		{
			// The badge fades in and out instead of blinking: it stays in the tree
			// and its opacity carries the state.
			VehicleBadges[i]->SetVisibility(EVisibility::HitTestInvisible);
		}
	}

	// ---- weather -----------------------------------------------------------
	// The five weather chips share one idle background now, so the chip in
	// force is marked by the overlay: a cyan frame over the chosen chip and
	// the chosen colour on its label. The artwork cannot do either -- it
	// used to bake the frame in, which left "custom" lit all the time.
	int32 ChosenWeather = INDEX_NONE;
	for (int32 i = 0; i < 5; ++i)
	{
		const FString Wanted = (i < 4) ? FString(WeatherPresetIds[i]) : P->CustomWeatherId();
		const bool bChosen = P->Config.WeatherId == Wanted;
		SetEmphasis(Text::WeatherPreset0 + i,
			bChosen ? EEmphasis::Chosen : EEmphasis::Idle);
		if (bChosen)
		{
			ChosenWeather = i;
		}
	}
	UpdateSelectionFrame(SelGroup::WeatherPreset, ChosenWeather);
	for (int32 i = 0; i < 8; ++i)
	{
		const int32 Index = Text::WeatherValue0 + i * 2;
		const FWeatherParam* Param = FindWeatherParam(WeatherSliderKeys[i]);
		if (Param == nullptr)
		{
			SetText(Index, TEXT("—"));
			continue;
		}
		const float Value = P->CustomWeatherValue(*Param);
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
	SetText(Text::SummaryWeather, WeatherName(P->Config.WeatherId));
	SetText(Text::SummaryAlgo, P->Config.AlgoId.IsEmpty() ? FString(TEXT("—")) : P->Config.AlgoId);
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
	return FMath::Clamp((P->CustomWeatherValue(*Param) - Param->Min) / Range, 0.f, 1.f);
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

void FTestPlatformHoloHost::OnEnterWorld()
{
	if (TSharedPtr<STestPlatformUI> P = Panel.Pin())
	{
		P->OnPrimaryClicked();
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
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->Api.IsValid())
	{
		return;
	}
	int32 Next = 0;
	for (int32 i = 0; i < UE_ARRAY_COUNT(RendererIds); ++i)
	{
		if (P->RendererValue == RendererIds[i])
		{
			Next = (i + 1) % UE_ARRAY_COUNT(RendererIds);
			break;
		}
	}
	P->RendererValue = RendererIds[Next];
	P->Api->SetRouteRenderer(P->RendererValue, nullptr);
	P->RebuildRouteChips();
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
	if (Slot < 0 || Slot >= UE_ARRAY_COUNT(VehicleIds))
	{
		return;
	}
	const FString Id(VehicleIds[Slot]);
	const bool bInCatalog = P->Api->Vehicles().ContainsByPredicate(
		[&Id](const FVehicleInfo& Vehicle) { return Vehicle.Id == Id; });
	if (!bInCatalog)
	{
		P->SetStatus(FString::Printf(TEXT("后端目录里没有车型 %s"), *Id), true);
		return;
	}
	P->Config.EgoBlueprint = Id;
	P->RebuildVehicles();
	P->RebuildSummary();
}

void FTestPlatformHoloHost::OnSelectWeatherPreset(int32 Index)
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	if (Index >= 0 && Index < UE_ARRAY_COUNT(WeatherPresetIds))
	{
		P->SelectWeather(FString(WeatherPresetIds[Index]));
	}
	else if (Index == UE_ARRAY_COUNT(WeatherPresetIds))
	{
		P->SelectWeather(P->CustomWeatherId());
	}
}

void FTestPlatformHoloHost::OnResetWeather()
{
	TSharedPtr<STestPlatformUI> P = Panel.Pin();
	if (!P.IsValid() || !P->IsBackendReady())
	{
		return;
	}
	// 恢复默认 belongs to the custom block: the native panel only shows it while
	// custom is selected. The cockpit shows it always, so a named preset is
	// switched to custom first -- otherwise the reset would be invisible and its
	// commit would be refused by CommitCustomWeather.
	P->SelectWeather(P->CustomWeatherId());
	P->ResetCustomWeatherParams();
}

void FTestPlatformHoloHost::OnWeatherSliderMoved(int32 Slider, float Fraction)
{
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
	// Moving a knob means the custom block, whatever was selected before. One
	// switch per drag: SelectWeather leaves the selection on custom, so the guard
	// is false from the second step on.
	if (!P->IsCustomWeatherSelected())
	{
		P->SelectWeather(P->CustomWeatherId());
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
