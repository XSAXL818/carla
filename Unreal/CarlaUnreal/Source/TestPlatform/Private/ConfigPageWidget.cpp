#include "ConfigPageWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/ButtonSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/SlateWrapperTypes.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Components/WrapBoxSlot.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateColor.h"
#include "TestPlatformUiStyle.h"

DEFINE_LOG_CATEGORY_STATIC(LogConfigPageWidget, Log, All);

namespace
{
	/**
	 * STextBlock's own shadow offset is zero; UTextBlock defaults it to (1, 1),
	 * and STextBlock adds the shadow offset to the measured text, so every UMG
	 * text would ask for one pixel more width and height than the Slate card's.
	 * The shadow colour is transparent on both sides, so nothing is painted --
	 * only the desired size moves.
	 */
	void MatchSlateTextShadow(UTextBlock* Text)
	{
		Text->SetShadowOffset(FVector2D::ZeroVector);
		Text->SetShadowColorAndOpacity(FLinearColor::Transparent);
	}
}

// ---------------------------------------------------------------------- //
// UWeatherChipButton
// ---------------------------------------------------------------------- //

TSharedRef<SWidget> UWeatherChipButton::RebuildWidget()
{
	TSharedRef<SWidget> Built = Super::RebuildWidget();
	// RebuildWidget runs again whenever the Slate widget is released and rebuilt,
	// so unbind before binding or a second rebuild doubles every click.
	OnClicked.RemoveDynamic(this, &UWeatherChipButton::HandleClicked);
	OnClicked.AddDynamic(this, &UWeatherChipButton::HandleClicked);
	return Built;
}

void UWeatherChipButton::HandleClicked()
{
	OnChipClicked.ExecuteIfBound(this);
}

// ---------------------------------------------------------------------- //
// UWeatherParamSlider
// ---------------------------------------------------------------------- //

TSharedRef<SWidget> UWeatherParamSlider::RebuildWidget()
{
	TSharedRef<SWidget> Built = Super::RebuildWidget();
	OnValueChanged.RemoveDynamic(this, &UWeatherParamSlider::HandleValueChanged);
	OnValueChanged.AddDynamic(this, &UWeatherParamSlider::HandleValueChanged);
	OnMouseCaptureEnd.RemoveDynamic(this, &UWeatherParamSlider::HandleMouseCaptureEnd);
	OnMouseCaptureEnd.AddDynamic(this, &UWeatherParamSlider::HandleMouseCaptureEnd);
	OnControllerCaptureEnd.RemoveDynamic(this, &UWeatherParamSlider::HandleControllerCaptureEnd);
	OnControllerCaptureEnd.AddDynamic(this, &UWeatherParamSlider::HandleControllerCaptureEnd);
	return Built;
}

void UWeatherParamSlider::HandleValueChanged(float NewValue)
{
	OnSliderValueChanged.ExecuteIfBound(this, NewValue);
}

void UWeatherParamSlider::HandleMouseCaptureEnd()
{
	OnSliderCommitted.ExecuteIfBound(this);
}

void UWeatherParamSlider::HandleControllerCaptureEnd()
{
	OnSliderCommitted.ExecuteIfBound(this);
}

// ---------------------------------------------------------------------- //
// UConfigPageWidget
// ---------------------------------------------------------------------- //

void UConfigPageWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// The blueprint stores /Engine/EngineFonts/Roboto because
	// FSlateFontInfo::CompositeFont is not a UPROPERTY: a CoreStyle font
	// written into the asset would load back as the fallback face. CoreStyle's
	// own face is what the Slate card measures with, so swap back here -- same
	// size, same typeface. The widgets this class builds itself already use
	// TestPlatformUi::Font and are left alone.
	if (WidgetTree != nullptr)
	{
		TArray<UWidget*> AllWidgets;
		WidgetTree->GetAllWidgets(AllWidgets);
		for (UWidget* Widget : AllWidgets)
		{
			UTextBlock* Text = Cast<UTextBlock>(Widget);
			if (Text == nullptr)
			{
				continue;
			}
			const FSlateFontInfo& Stored = Text->GetFont();
			if (Stored.FontObject == nullptr)
			{
				continue;
			}
			Text->SetFont(FCoreStyle::GetDefaultFontStyle(
				Stored.TypefaceFontName, FMath::RoundToInt(Stored.Size)));
		}
	}

	if (ResetButton)
	{
		ResetButton->OnClicked.RemoveDynamic(this, &UConfigPageWidget::HandleResetClicked);
		ResetButton->OnClicked.AddDynamic(this, &UConfigPageWidget::HandleResetClicked);
	}
	if (TitleSizeBox && !TitleTooltip.IsEmpty())
	{
		TitleSizeBox->SetToolTipText(FText::FromString(TitleTooltip));
	}

	RebuildPresets();
	RebuildParams();

	UE_LOG(LogConfigPageWidget, Log,
		TEXT("weather card built: %d preset(s), %d custom knob(s), preset container %s, param container %s"),
		Presets.Num(), Custom.Params.Num(),
		PresetWrap ? TEXT("present") : TEXT("absent"),
		ParamGrid ? TEXT("present") : TEXT("absent"));
}

void UConfigPageWidget::SetWeatherCatalog(const TArray<FWeatherInfo>& InPresets,
	const FWeatherCustomInfo& InCustom, const FString& InCustomChipTooltip)
{
	Presets = InPresets;
	Custom = InCustom;
	CustomChipTooltip = InCustomChipTooltip;
	RebuildPresets();
	RebuildParams();
}

void UConfigPageWidget::SetSelection(const FString& InWeatherId, const TMap<FString, float>& InCustomValues)
{
	SelectedId = InWeatherId;
	CustomValues = InCustomValues;
	RebuildPresets();
	RebuildParams();
}

float UConfigPageWidget::CardWidthOverride() const
{
	return CardSizeBox ? CardSizeBox->GetWidthOverride() : 0.f;
}

void UConfigPageWidget::SetTitleTooltip(const FString& InTooltip)
{
	TitleTooltip = InTooltip;
	if (TitleSizeBox)
	{
		TitleSizeBox->SetToolTipText(FText::FromString(TitleTooltip));
	}
}

float UConfigPageWidget::ValueFor(const FWeatherParam& Param) const
{
	if (const float* Stored = CustomValues.Find(Param.Key))
	{
		return *Stored;
	}
	return Param.Default;
}

void UConfigPageWidget::HandleChipClicked(UWeatherChipButton* Chip)
{
	if (Chip != nullptr)
	{
		OnWeatherChanged.ExecuteIfBound(Chip->WeatherId);
	}
}

void UConfigPageWidget::HandleResetClicked()
{
	OnResetClicked.ExecuteIfBound();
}

void UConfigPageWidget::RebuildPresets()
{
	if (!PresetWrap)
	{
		return;
	}
	PresetWrap->ClearChildren();

	for (const FWeatherInfo& Weather : Presets)
	{
		AddChip(Weather.Id, Weather.Name, Weather.Desc, Weather.Id == SelectedId);
	}

	// The 7th chip: the synthetic preset the backend already supports
	// (POST /sessions/{id}/weather {"preset":"custom","custom":{...}}). It is
	// appended after the named presets, which stay in place and unchanged --
	// the same order the Slate card builds them in.
	AddChip(Custom.Id, Custom.Name, CustomChipTooltip, !Custom.Id.IsEmpty() && SelectedId == Custom.Id);
}

void UConfigPageWidget::AddChip(const FString& Id, const FString& Name, const FString& Tooltip, bool bSelected)
{
	const TestPlatformUi::FMetrics& M = TestPlatformUi::Metrics();

	UWeatherChipButton* Chip = WidgetTree->ConstructWidget<UWeatherChipButton>(UWeatherChipButton::StaticClass());
	Chip->WeatherId = Id;
	Chip->SetStyle(TestPlatformUi::ChipButtonStyle(bSelected));
	if (!Tooltip.IsEmpty())
	{
		Chip->SetToolTipText(FText::FromString(Tooltip));
	}

	UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	Label->SetText(FText::FromString(Name));
	Label->SetFont(TestPlatformUi::Font(10, bSelected));
	Label->SetColorAndOpacity(FSlateColor(bSelected ? M.Text : M.Muted));
	MatchSlateTextShadow(Label);
	Chip->AddChild(Label);
	// The Slate chip's SButton::ContentPadding(10, 5). SButton adds this to the
	// style's own padding, which is zero, so the slot is the only place it
	// belongs -- and the designer can read and edit it in the Details panel.
	if (UButtonSlot* ChipSlot = Cast<UButtonSlot>(Chip->GetContentSlot()))
	{
		ChipSlot->SetPadding(FMargin(10.f, 5.f));
	}

	Chip->OnChipClicked.BindUObject(this, &UConfigPageWidget::HandleChipClicked);
	PresetWrap->AddChildToWrapBox(Chip);
}

void UConfigPageWidget::RebuildParams()
{
	const bool bAvailable = Custom.Params.Num() > 0;

	if (AsideText)
	{
		AsideText->SetText(TestPlatformUi::Text::CustomWeatherAside(Custom.Params.Num()));
	}
	if (UnavailableText)
	{
		UnavailableText->SetVisibility(bAvailable ? ESlateVisibility::Collapsed : ESlateVisibility::Visible);
	}
	if (HintText)
	{
		HintText->SetVisibility(bAvailable ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (!ParamGrid)
	{
		return;
	}

	ParamGrid->ClearChildren();
	ParamGrid->SetVisibility(bAvailable ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (!bAvailable)
	{
		return;
	}

	// Three columns of three: nine sliders laid out horizontally keeps the block
	// ~110 px tall, so it costs the world view far less than a single column of
	// nine would. FillWidth columns follow the window, unlike fixed widths.
	const int32 Columns = 3;
	for (int32 ColumnIndex = 0; ColumnIndex < Columns; ++ColumnIndex)
	{
		UVerticalBox* ColumnBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		for (int32 Index = ColumnIndex; Index < Custom.Params.Num(); Index += Columns)
		{
			UTextBlock* ValueText = nullptr;
			UWidget* RowWidget = BuildParamRow(Custom.Params[Index], ValueText);
			UVerticalBoxSlot* RowSlot = ColumnBox->AddChildToVerticalBox(RowWidget);
			RowSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			RowSlot->SetPadding(FMargin(0.f, 0.f, 0.f, 5.f));
		}
		UHorizontalBoxSlot* ColumnSlot = ParamGrid->AddChildToHorizontalBox(ColumnBox);
		ColumnSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		ColumnSlot->SetPadding(FMargin(0.f, 0.f, ColumnIndex == Columns - 1 ? 0.f : 12.f, 0.f));
	}
}

UWidget* UConfigPageWidget::BuildParamRow(const FWeatherParam& Param, UTextBlock*& OutValueText)
{
	const TestPlatformUi::FMetrics& M = TestPlatformUi::Metrics();

	UVerticalBox* Row = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

	// Value + unit in the schema's own terms: a percentage knob reads "60 %", a
	// sun angle reads "45 deg". FormatParamNumber respects the schema's step, so
	// a 0.5-step knob shows one decimal instead of pretending to be integral.
	const FString Label = Param.Label.IsEmpty() ? Param.Key : Param.Label;
	UHorizontalBox* LabelRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

	UTextBlock* LabelText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	LabelText->SetText(FText::FromString(Label));
	LabelText->SetFont(TestPlatformUi::Font(10, false));
	LabelText->SetColorAndOpacity(FSlateColor(M.Muted));
	MatchSlateTextShadow(LabelText);
	UHorizontalBoxSlot* LabelSlot = LabelRow->AddChildToHorizontalBox(LabelText);
	LabelSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	LabelSlot->SetVerticalAlignment(VAlign_Center);

	UTextBlock* ValueText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	ValueText->SetFont(TestPlatformUi::Font(10, true));
	ValueText->SetColorAndOpacity(FSlateColor(M.Accent));
	ValueText->SetText(FText::FromString(
		TestPlatformUi::FormatParamNumber(ValueFor(Param), Param.Step, Param.Unit)));
	MatchSlateTextShadow(ValueText);
	UHorizontalBoxSlot* ValueSlot = LabelRow->AddChildToHorizontalBox(ValueText);
	ValueSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
	ValueSlot->SetVerticalAlignment(VAlign_Center);
	OutValueText = ValueText;

	UVerticalBoxSlot* TopSlot = Row->AddChildToVerticalBox(LabelRow);
	TopSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));

	UWeatherParamSlider* Slider = WidgetTree->ConstructWidget<UWeatherParamSlider>(UWeatherParamSlider::StaticClass());
	Slider->ParamKey = Param.Key;
	Slider->SetMinValue(Param.Min);
	Slider->SetMaxValue(Param.Max);
	Slider->SetStepSize(Param.Step);
	Slider->SetValue(ValueFor(Param));
	// SSlider's defaults are CoreStyle's "Slider" style with the handle
	// indented; USlider's are the runtime default style, and its IndentHandle
	// is a UPROPERTY the constructor never sets, so it is false. Both are
	// spelled out, or the row would not measure like the Slate one.
	Slider->SetWidgetStyle(FCoreStyle::Get().GetWidgetStyle<FSliderStyle>(TEXT("Slider")));
	Slider->SetIndentHandle(true);
	Slider->SetToolTipText(FText::FromString(FString::Printf(
		TEXT("%s（%s）：%s ～ %s，ClearNoon 默认 %s"),
		*Label, *Param.Key,
		*TestPlatformUi::FormatParamNumber(Param.Min, Param.Step, Param.Unit),
		*TestPlatformUi::FormatParamNumber(Param.Max, Param.Step, Param.Unit),
		*TestPlatformUi::FormatParamNumber(Param.Default, Param.Step, Param.Unit))));

	// The readout belongs to the tree, not to this lambda: hold it weakly so a
	// rebuilt block cannot leave a slider pointing at a collected text block.
	TWeakObjectPtr<UTextBlock> WeakValueText = ValueText;
	Slider->OnSliderValueChanged.BindLambda(
		[this, Param, WeakValueText](UWeatherParamSlider* /*InSlider*/, float NewValue)
		{
			// Local only: the readout follows the thumb, nothing is posted.
			const float Clamped = FMath::Clamp(NewValue, Param.Min, Param.Max);
			CustomValues.Add(Param.Key, Clamped);
			if (UTextBlock* Readout = WeakValueText.Get())
			{
				Readout->SetText(FText::FromString(
					TestPlatformUi::FormatParamNumber(Clamped, Param.Step, Param.Unit)));
			}
			OnCustomValueChanged.ExecuteIfBound(Param.Key, Clamped);
		});
	// Release, not every step: one request per drag instead of dozens.
	Slider->OnSliderCommitted.BindLambda([this](UWeatherParamSlider* /*InSlider*/)
	{
		OnCustomCommitted.ExecuteIfBound();
	});

	UVerticalBoxSlot* BottomSlot = Row->AddChildToVerticalBox(Slider);
	BottomSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
	BottomSlot->SetPadding(FMargin(0.f, 1.f, 0.f, 0.f));

	return Row;
}
