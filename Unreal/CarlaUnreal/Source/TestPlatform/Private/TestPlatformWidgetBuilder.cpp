#include "TestPlatformWidgetBuilder.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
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
#include "ConfigPageWidget.h"
#include "RuntimeHudWidget.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "TestPlatformUiStyle.h"
#include "UObject/SavePackage.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintFactory.h"

DEFINE_LOG_CATEGORY_STATIC(LogTestPlatformWidgetBuilder, Log, All);

namespace
{
	using TestPlatformUi::Metrics;

	UTextBlock* MakeText(UWidgetTree* Tree, const FName& Name, const FText& Text, int32 Size,
		bool bBold, const FLinearColor& Color, float WrapWidth = 0.f)
	{
		UTextBlock* Block = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		Block->SetText(Text);
		// An asset font, not the CoreStyle one the Slate card uses at runtime:
		// FSlateFontInfo::CompositeFont is not a UPROPERTY, so a CoreStyle font
		// written here would load back as the fallback face.
		Block->SetFont(TestPlatformUi::AssetFont(Size, bBold));
		Block->SetColorAndOpacity(FSlateColor(Color));
		// UTextBlock defaults the shadow offset to (1, 1) and STextBlock adds it
		// to the measured text, so a default text block wants one pixel more
		// than the Slate card's STextBlock. Nothing is painted either way (the
		// shadow colour is transparent); only the desired size moves.
		Block->SetShadowOffset(FVector2D::ZeroVector);
		Block->SetShadowColorAndOpacity(FLinearColor::Transparent);
		if (WrapWidth > 0.f)
		{
			Block->SetWrapTextAt(WrapWidth);
			Block->SetAutoWrapText(true);
		}
		return Block;
	}

	UBorder* MakeBorder(UWidgetTree* Tree, const FName& Name, const FLinearColor& Color, const FMargin& Padding)
	{
		UBorder* Border = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), Name);
		// The same FSlateColorBrush the Slate side paints with, so the fill is
		// the same draw call, not merely the same colour.
		Border->SetBrush(TestPlatformUi::ColorBrush(Color));
		Border->SetBrushColor(FLinearColor::White);
		Border->SetPadding(Padding);
		return Border;
	}

	/**
	 * The numbered title row both cards open with, matching
	 * STestPlatformUI::NumberedTitle: badge, title, filler, aside.
	 */
	UHorizontalBox* MakeTitleRow(UWidgetTree* Tree, const FName& RowName, const FString& Number,
		const FText& Title, const FName& AsideName, const FText& Aside)
	{
		const TestPlatformUi::FMetrics& M = Metrics();
		UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), RowName);

		UBorder* Badge = MakeBorder(Tree, FName(*(RowName.ToString() + TEXT("_Badge"))),
			M.ChipOnNormal, FMargin(5.f, 1.f));
		Badge->SetContent(MakeText(Tree, FName(*(RowName.ToString() + TEXT("_Number"))),
			FText::FromString(Number), 10, true, M.Accent));
		UHorizontalBoxSlot* BadgeSlot = Row->AddChildToHorizontalBox(Badge);
		BadgeSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		BadgeSlot->SetVerticalAlignment(VAlign_Center);

		UTextBlock* TitleText = MakeText(Tree, FName(*(RowName.ToString() + TEXT("_Title"))),
			Title, 13, true, M.Text);
		UHorizontalBoxSlot* TitleSlot = Row->AddChildToHorizontalBox(TitleText);
		TitleSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		TitleSlot->SetVerticalAlignment(VAlign_Center);
		TitleSlot->SetPadding(FMargin(7.f, 0.f, 0.f, 0.f));

		USpacer* Filler = Tree->ConstructWidget<USpacer>(USpacer::StaticClass(),
			FName(*(RowName.ToString() + TEXT("_Spacer"))));
		Filler->SetSize(FVector2D(1.f, 1.f));
		UHorizontalBoxSlot* FillerSlot = Row->AddChildToHorizontalBox(Filler);
		FillerSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));

		UTextBlock* AsideText = MakeText(Tree, AsideName, Aside, 10, false, M.Dim);
		UHorizontalBoxSlot* AsideSlot = Row->AddChildToHorizontalBox(AsideText);
		AsideSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		AsideSlot->SetVerticalAlignment(VAlign_Center);

		return Row;
	}

	/** Card(): two nested borders, each padded the same. */
	void MakeCardShell(UWidgetTree* Tree, USizeBox*& OutCardSizeBox, UVerticalBox*& OutBody)
	{
		const TestPlatformUi::FMetrics& M = Metrics();
		OutCardSizeBox = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("CardSizeBox"));
		UBorder* PanelBorder = MakeBorder(Tree, TEXT("PanelBorder"), M.Panel, M.CardPaddingMargin());
		UBorder* CardBorder = MakeBorder(Tree, TEXT("CardBorder"), M.Card, M.CardPaddingMargin());
		OutBody = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("CardBody"));

		OutCardSizeBox->SetContent(PanelBorder);
		PanelBorder->SetContent(CardBorder);
		CardBorder->SetContent(OutBody);
	}

	void BuildPresetsTree(UWidgetTree* Tree)
	{
		USizeBox* CardSizeBox = nullptr;
		UVerticalBox* Body = nullptr;
		MakeCardShell(Tree, CardSizeBox, Body);

		// The title sits in a SizeBox because that is where the Slate card hangs
		// its long unit/range tooltip; C++ fills the text in at runtime.
		USizeBox* TitleSizeBox = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("TitleSizeBox"));
		TitleSizeBox->SetContent(MakeTitleRow(Tree, TEXT("TitleRow"), TEXT("4"),
			TestPlatformUi::Text::WeatherTitle(), TEXT("PresetAsideText"),
			TestPlatformUi::Text::WeatherAside()));
		UVerticalBoxSlot* TitleSlot = Body->AddChildToVerticalBox(TitleSizeBox);
		TitleSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));

		UWrapBox* PresetWrap = Tree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass(), TEXT("PresetWrap"));
		PresetWrap->SetInnerSlotPadding(FVector2D(6.f, 6.f));
		// bExplicitWrapSize false == SWrapBox::UseAllottedSize(true), which is what
		// the Slate card asks for: wrap at whatever width the slot is given.
		PresetWrap->SetExplicitWrapSize(false);
		UVerticalBoxSlot* WrapSlot = Body->AddChildToVerticalBox(PresetWrap);
		WrapSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		WrapSlot->SetPadding(FMargin(0.f, 8.f, 0.f, 0.f));

		Tree->RootWidget = CardSizeBox;
	}

	void BuildCustomTree(UWidgetTree* Tree)
	{
		const TestPlatformUi::FMetrics& M = Metrics();
		// The hint paragraphs wrap at twice the right column's card content
		// width, exactly as WrappedText does in the Slate card.
		const float WrapWidth = M.RightCardContentWidth() * 2.f;

		USizeBox* CardSizeBox = nullptr;
		UVerticalBox* Body = nullptr;
		MakeCardShell(Tree, CardSizeBox, Body);

		// Header: the title row takes the free width, 恢复默认 sits at its end.
		UHorizontalBox* HeaderRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("HeaderRow"));
		UHorizontalBox* TitleRow = MakeTitleRow(Tree, TEXT("TitleRow"), TEXT("4"),
			TestPlatformUi::Text::CustomWeatherTitle(), TEXT("AsideText"), FText::GetEmpty());
		UHorizontalBoxSlot* TitleSlot = HeaderRow->AddChildToHorizontalBox(TitleRow);
		TitleSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		TitleSlot->SetVerticalAlignment(VAlign_Center);

		UButton* ResetButton = Tree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("ResetButton"));
		ResetButton->SetStyle(TestPlatformUi::GhostButtonStyle());
		ResetButton->SetToolTipText(TestPlatformUi::Text::CustomWeatherResetTip());
		ResetButton->SetContent(MakeText(Tree, TEXT("ResetLabel"),
			TestPlatformUi::Text::CustomWeatherReset(), 10, false, M.Muted));
		// The Slate button's SButton::ContentPadding(10, 3), in the slot rather
		// than in the skin: SButton adds the two, and UButtonSlot would
		// otherwise contribute its own default FMargin(4, 2) on top.
		if (UButtonSlot* ResetContentSlot = Cast<UButtonSlot>(ResetButton->GetContentSlot()))
		{
			ResetContentSlot->SetPadding(FMargin(10.f, 3.f));
		}
		UHorizontalBoxSlot* ResetSlot = HeaderRow->AddChildToHorizontalBox(ResetButton);
		ResetSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		ResetSlot->SetVerticalAlignment(VAlign_Center);

		UVerticalBoxSlot* HeaderSlot = Body->AddChildToVerticalBox(HeaderRow);
		HeaderSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));

		// Shown instead of the sliders when /weather declared no custom block.
		UTextBlock* Unavailable = MakeText(Tree, TEXT("UnavailableText"),
			TestPlatformUi::Text::CustomWeatherUnavailable(), 9, false, M.Warn, WrapWidth);
		Unavailable->SetVisibility(ESlateVisibility::Collapsed);
		UVerticalBoxSlot* UnavailableSlot = Body->AddChildToVerticalBox(Unavailable);
		UnavailableSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		UnavailableSlot->SetPadding(FMargin(0.f, 6.f, 0.f, 0.f));

		// The three columns of slider rows; C++ fills them from the schema.
		UHorizontalBox* ParamGrid = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("ParamGrid"));
		UVerticalBoxSlot* GridSlot = Body->AddChildToVerticalBox(ParamGrid);
		GridSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		GridSlot->SetPadding(FMargin(0.f, 8.f, 0.f, 0.f));

		UTextBlock* Hint = MakeText(Tree, TEXT("HintText"),
			TestPlatformUi::Text::CustomWeatherHint(), 9, false, M.Dim, WrapWidth);
		UVerticalBoxSlot* HintSlot = Body->AddChildToVerticalBox(Hint);
		HintSlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		HintSlot->SetPadding(FMargin(0.f, 2.f, 0.f, 0.f));

		Tree->RootWidget = CardSizeBox;
	}

	UWidgetBlueprint* CreateOrLoad(const FString& PackageName, const FString& AssetName,
		UClass* ExpectedParentClass, FString& OutError)
	{
		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			OutError = FString::Printf(TEXT("cannot create package %s"), *PackageName);
			return nullptr;
		}
		Package->FullyLoad();

		UWidgetBlueprint* Blueprint = FindObject<UWidgetBlueprint>(Package, *AssetName);
		if (Blueprint == nullptr)
		{
			UWidgetBlueprintFactory* Factory = NewObject<UWidgetBlueprintFactory>();
			Factory->ParentClass = ExpectedParentClass;
			Blueprint = Cast<UWidgetBlueprint>(Factory->FactoryCreateNew(
				UWidgetBlueprint::StaticClass(), Package, *AssetName,
				RF_Public | RF_Standalone, nullptr, GWarn));
			if (Blueprint == nullptr)
			{
				OutError = FString::Printf(TEXT("widget blueprint factory refused %s"), *PackageName);
				return nullptr;
			}
			FAssetRegistryModule::AssetCreated(Blueprint);
		}
		else if (Blueprint->ParentClass == nullptr
			|| !Blueprint->ParentClass->IsChildOf(ExpectedParentClass))
		{
			OutError = FString::Printf(
				TEXT("%s exists with parent %s, expected a %s subclass"),
				*PackageName,
				Blueprint->ParentClass ? *Blueprint->ParentClass->GetName() : TEXT("(none)"),
				*ExpectedParentClass->GetName());
			return nullptr;
		}

		if (Blueprint->WidgetTree == nullptr)
		{
			Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint, TEXT("WidgetTree"), RF_Transactional);
		}
		return Blueprint;
	}

	/** Rebuild one widget blueprint's tree, compile and save the package. */
	bool RebuildCard(const FString& PackagePath, const FString& AssetName,
		UClass* ExpectedParentClass, TFunctionRef<void(UWidgetTree*)> BuildTree)
	{
		const FString PackageName = PackagePath / AssetName;
		FString Error;
		UWidgetBlueprint* Blueprint = CreateOrLoad(PackageName, AssetName, ExpectedParentClass, Error);
		if (Blueprint == nullptr)
		{
			UE_LOG(LogTestPlatformWidgetBuilder, Error, TEXT("%s"), *Error);
			return false;
		}

		UWidgetTree* Tree = Blueprint->WidgetTree;
		Tree->Modify();
		if (Tree->RootWidget != nullptr)
		{
			// Move previous subobjects to the transient package with unique names so
			// rebuilding with a different UWidget class for an existing name (e.g.
			// Border -> SizeBox) never hits StaticAllocateObject's class-mismatch check.
			TArray<UWidget*> OldWidgets;
			Tree->GetAllWidgets(OldWidgets);
			for (UWidget* OldW : OldWidgets)
			{
				if (OldW != nullptr)
				{
					OldW->Rename(nullptr, GetTransientPackage(),
						REN_DontCreateRedirectors | REN_NonTransactional | REN_ForceNoResetLoaders);
					OldW->MarkAsGarbage();
				}
			}
			Tree->RootWidget = nullptr;
		}
		BuildTree(Tree);

		Blueprint->Modify();
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		if (Blueprint->Status == BS_Error)
		{
			UE_LOG(LogTestPlatformWidgetBuilder, Error, TEXT("%s did not compile"), *PackageName);
			return false;
		}

		UPackage* Package = Blueprint->GetOutermost();
		Package->MarkPackageDirty();
		const FString FilePath = FPackageName::LongPackageNameToFilename(
			PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		if (!UPackage::SavePackage(Package, Blueprint, *FilePath, SaveArgs))
		{
			UE_LOG(LogTestPlatformWidgetBuilder, Error, TEXT("could not save %s"), *FilePath);
			return false;
		}

		UE_LOG(LogTestPlatformWidgetBuilder, Log,
			TEXT("built %s -> %s (parent %s)"),
			*PackageName, *FilePath, *Blueprint->ParentClass->GetName());
		return true;
	}
}

bool UTestPlatformWidgetBuilder::BuildWeatherWidgets(const FString& PackagePath)
{
	// The factory and the widget-blueprint compiler live in UMGEditor, which a
	// commandlet does not necessarily have loaded.
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("UMGEditor"));

	const FString Path = PackagePath.IsEmpty() ? TEXT("/Game/TestPlatform/UI") : PackagePath;
	const bool bPresets = RebuildCard(Path, TEXT("WBP_WeatherPresets"), UConfigPageWidget::StaticClass(), BuildPresetsTree);
	const bool bCustom = RebuildCard(Path, TEXT("WBP_WeatherCustom"), UConfigPageWidget::StaticClass(), BuildCustomTree);
	return bPresets && bCustom;
}

bool UTestPlatformWidgetBuilder::BuildRuntimeHudWidget(const FString& PackagePath)
{
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("UMGEditor"));

	const FString Path = PackagePath.IsEmpty() ? TEXT("/Game/TestPlatform/UI/Holo") : PackagePath;
	return RebuildCard(Path, TEXT("WBP_CarlaRuntimeHud"), URuntimeHudWidget::StaticClass(),
		[](UWidgetTree* Tree) { URuntimeHudWidget::PopulateDefaultWidgetTree(Tree); });
}

#else // WITH_EDITOR

bool UTestPlatformWidgetBuilder::BuildWeatherWidgets(const FString& PackagePath)
{
	UE_LOG(LogTemp, Warning,
		TEXT("TestPlatformWidgetBuilder: Widget Blueprints can only be built in an editor build (ignored %s)"),
		*PackagePath);
	return false;
}

bool UTestPlatformWidgetBuilder::BuildRuntimeHudWidget(const FString& PackagePath)
{
	UE_LOG(LogTemp, Warning,
		TEXT("TestPlatformWidgetBuilder: Widget Blueprints can only be built in an editor build (ignored %s)"),
		*PackagePath);
	return false;
}

#endif // WITH_EDITOR
