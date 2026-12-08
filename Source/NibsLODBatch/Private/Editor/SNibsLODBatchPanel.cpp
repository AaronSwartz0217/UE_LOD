#include "Editor/SNibsLODBatchPanel.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/StaticMeshComponent.h"
#include "ContentBrowserModule.h"
#include "Editor.h"
#include "EditorBuildUtils.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureDefines.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "IContentBrowserSingleton.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopedSlowTask.h"
#include "NibsLODBatchLog.h"
#include "RHI.h"
#include "ScopedTransaction.h"
#include "StaticMeshResources.h"
#include "Selection.h"
#include "Styling/CoreStyle.h"
#include "Subsystems/EditorAssetSubsystem.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"
#include "Widgets/Views/STableRow.h"

namespace
{
	FString CsvField(const FString& In)
	{
		if (In.Contains(TEXT(",")) || In.Contains(TEXT("\"")) || In.Contains(TEXT("\n")))
		{
			FString Escaped = In;
			Escaped.ReplaceInline(TEXT("\""), TEXT("\"\""));
			return FString::Printf(TEXT("\"%s\""), *Escaped);
		}
		return In;
	}

	FString TrianglesLabel(const TArray<int32>& Triangles)
	{
		TArray<FString> Parts;
		for (int32 Index = 0; Index < Triangles.Num(); ++Index)
		{
			const int32 Count = Triangles[Index];
			if (Count >= 1000)
			{
				Parts.Add(FString::Printf(TEXT("L%d %.1fK"), Index, Count / 1000.f));
			}
			else
			{
				Parts.Add(FString::Printf(TEXT("L%d %d"), Index, Count));
			}
		}
		return Parts.Num() > 0 ? FString::Join(Parts, TEXT(" | ")) : TEXT("-");
	}

	bool LodBatchIsPowerOfTwo(int32 Value)
	{
		return Value > 0 && (Value & (Value - 1)) == 0;
	}

	/** 单张贴图的流送风险标记（与 T-03 的判定口径一致）。 */
	struct FLodBatchTextureRiskFlags
	{
		FString Path;
		bool bNeverStream = false;
		bool bNoMip = false;
		bool bNonPow2 = false;
		bool bVirtual = false;
	};

	void LodBatchCollectMaterialTextures(UMaterialInterface* Material, TArray<UTexture2D*>& Out)
	{
		UMaterialInterface* Node = Material;
		for (int32 Guard = 0; Node && Guard < 16; ++Guard)
		{
			TArray<UTexture*> UsedTextures;
			Node->GetUsedTextures(UsedTextures, EMaterialQualityLevel::Num, false, GMaxRHIFeatureLevel, true);
			for (UTexture* Used : UsedTextures)
			{
				if (UTexture2D* Texture = Cast<UTexture2D>(Used))
				{
					Out.Add(Texture);
				}
			}

			UMaterialInstance* Instance = Cast<UMaterialInstance>(Node);
			if (!Instance)
			{
				break;
			}
			for (const FTextureParameterValue& Parameter : Instance->TextureParameterValues)
			{
				if (UTexture2D* Texture = Cast<UTexture2D>(Parameter.ParameterValue))
				{
					Out.Add(Texture);
				}
			}
			Node = Instance->Parent;
		}
	}

	/**
	 * 只读审计：统计网格材质用到的贴图里，哪些会削弱纹理流送收益。
	 * 本工具不改贴图属性，修复仍由 T-03「NIBS 纹理流送」面板负责。
	 */
	void LodBatchAuditTextures(UStaticMesh* Mesh, FNibsLODRow& Row)
	{
		TSet<UTexture2D*> UniqueTextures;
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			TArray<UTexture2D*> Found;
			LodBatchCollectMaterialTextures(Slot.MaterialInterface, Found);
			for (UTexture2D* Texture : Found)
			{
				if (Texture)
				{
					UniqueTextures.Add(Texture);
				}
			}
		}

		Row.TextureCount = UniqueTextures.Num();
		TArray<FString> Samples;
		for (UTexture2D* Texture : UniqueTextures)
		{
			FLodBatchTextureRiskFlags Flags;
			Flags.Path = Texture->GetOutermost() ? Texture->GetOutermost()->GetName() : Texture->GetName();
			Flags.bVirtual = Texture->VirtualTextureStreaming != 0;
			Flags.bNeverStream = Texture->NeverStream != 0;

			const bool bNoMipmaps = Texture->MipGenSettings.GetValue() == TMGS_NoMipmaps;
			Flags.bNoMip = bNoMipmaps || Texture->GetNumMips() <= 1;

			const bool bPow2 = LodBatchIsPowerOfTwo(Texture->GetSizeX()) && LodBatchIsPowerOfTwo(Texture->GetSizeY());
			Flags.bNonPow2 = !bPow2 && Texture->PowerOfTwoMode.GetValue() == ETexturePowerOfTwoSetting::None;

			bool bRisk = false;
			if (Flags.bNeverStream)
			{
				++Row.TexNeverStream;
				bRisk = true;
			}
			if (Flags.bNoMip)
			{
				++Row.TexNoMip;
				bRisk = true;
			}
			if (Flags.bNonPow2)
			{
				++Row.TexNonPow2;
				bRisk = true;
			}
			if (Flags.bVirtual)
			{
				++Row.TexVirtual;
				bRisk = true;
			}
			if (bRisk && Samples.Num() < 6)
			{
				Samples.Add(FPaths::GetCleanFilename(Flags.Path));
			}
		}

		if (Row.TextureCount == 0)
		{
			Row.TextureSummary = TEXT("无材质贴图");
		}
		else if (!Row.HasTextureRisk())
		{
			Row.TextureSummary = TEXT("可流送");
		}
		else
		{
			TArray<FString> Parts;
			if (Row.TexNeverStream > 0)
			{
				Parts.Add(FString::Printf(TEXT("常驻×%d"), Row.TexNeverStream));
			}
			if (Row.TexNoMip > 0)
			{
				Parts.Add(FString::Printf(TEXT("无mip×%d"), Row.TexNoMip));
			}
			if (Row.TexNonPow2 > 0)
			{
				Parts.Add(FString::Printf(TEXT("非2^n×%d"), Row.TexNonPow2));
			}
			if (Row.TexVirtual > 0)
			{
				Parts.Add(FString::Printf(TEXT("VT×%d"), Row.TexVirtual));
			}
			Row.TextureSummary = FString::Join(Parts, TEXT(" / "));
		}

		Row.TextureTooltip = FString::Printf(
			TEXT("只读：贴图 %d 张。常驻(NeverStream) %d / 无 mip %d / 非 2 的幂 %d / VirtualTexture %d。\n"
				"本工具不改贴图；这些项请用 T-03「NIBS 纹理流送」面板处理。"),
			Row.TextureCount, Row.TexNeverStream, Row.TexNoMip, Row.TexNonPow2, Row.TexVirtual);
		if (Samples.Num() > 0)
		{
			Row.TextureTooltip += FString::Printf(TEXT("\n示例：%s"), *FString::Join(Samples, TEXT("，")));
		}
	}

	/** 读取各级屏幕尺寸：优先渲染数据，缺失时退回源模型编辑值。 */
	void LodBatchReadScreenSizes(UStaticMesh* Mesh, TArray<float>& Out)
	{
		Out.Reset();
		if (!Mesh)
		{
			return;
		}
		const int32 NumLods = Mesh->GetNumSourceModels();
		if (const FStaticMeshRenderData* RenderData = Mesh->GetRenderData())
		{
			for (int32 Index = 0; Index < NumLods && Index < MAX_STATIC_MESH_LODS; ++Index)
			{
				Out.Add(RenderData->ScreenSize[Index].Default);
			}
		}
		for (int32 Index = Out.Num(); Index < NumLods; ++Index)
		{
			Out.Add(Mesh->GetSourceModel(Index).ScreenSize.Default);
		}
	}

	/** 表格行：勾选框 + 资产信息。 */
	class SNibsLODBatchRow : public SMultiColumnTableRow<TSharedPtr<FNibsLODRow>>
	{
	public:
		SLATE_BEGIN_ARGS(SNibsLODBatchRow) {}
			SLATE_ARGUMENT(TSharedPtr<FNibsLODRow>, Item)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs, const TSharedRef<STableViewBase>& OwnerTable)
		{
			Item = InArgs._Item;
			FSuperRowType::Construct(FTableRowArgs(), OwnerTable);
		}

		virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& ColumnName) override
		{
			if (!Item.IsValid())
			{
				return SNullWidget::NullWidget;
			}

			if (ColumnName == TEXT("Check"))
			{
				return SNew(SBox)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SNew(SCheckBox)
						.IsEnabled(Item->bEligible)
						.IsChecked_Lambda([this]()
						{
							return Item->bChecked ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
						})
						.OnCheckStateChanged_Lambda([this](ECheckBoxState NewState)
						{
							if (Item.IsValid())
							{
								Item->bChecked = (NewState == ECheckBoxState::Checked);
							}
						})
					];
			}

			if (ColumnName == TEXT("Asset"))
			{
				return MakeCell(Item->AssetPath, Item->AssetPath, FSlateColor::UseForeground());
			}

			if (ColumnName == TEXT("LOD"))
			{
				return MakeCell(FString::FromInt(Item->LODCount), TEXT("当前 LOD 数量"), FSlateColor::UseForeground());
			}

			if (ColumnName == TEXT("Sizes"))
			{
				const FSlateColor Color = Item->HasValidScreenSizes()
					? FSlateColor::UseForeground()
					: FSlateColor(FLinearColor(0.95f, 0.70f, 0.24f));
				return MakeCell(
					Item->ScreenSizesLabel(),
					TEXT("各级 LOD 切换屏幕尺寸。纹理流送会读取这些值；执行后会按自动尺寸重算并重建流送数据。"),
					Color);
			}

			if (ColumnName == TEXT("Triangles"))
			{
				return MakeCell(TrianglesLabel(Item->Triangles), TEXT("每级三角形数量"), FSlateColor::UseForeground());
			}

			if (ColumnName == TEXT("Tex"))
			{
				const FSlateColor Color = Item->HasTextureRisk()
					? FSlateColor(FLinearColor(0.95f, 0.70f, 0.24f))
					: FSlateColor::UseForeground();
				return MakeCell(Item->TextureSummary, Item->TextureTooltip, Color);
			}

			if (ColumnName == TEXT("Slots"))
			{
				return MakeCell(FString::FromInt(Item->MaterialSlots), TEXT("材质槽数量"), FSlateColor::UseForeground());
			}

			if (ColumnName == TEXT("Status"))
			{
				const FSlateColor Color = Item->bEligible
					? FSlateColor(FLinearColor(0.48f, 0.80f, 0.52f))
					: FSlateColor(FLinearColor(0.95f, 0.70f, 0.24f));
				return MakeCell(Item->Status, Item->Status, Color);
			}

			return SNullWidget::NullWidget;
		}

	private:
		TSharedRef<SWidget> MakeCell(const FString& Text, const FString& Tooltip, const FSlateColor& Color) const
		{
			return SNew(SBox)
				.Padding(FMargin(4.f, 0.f))
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Text))
					.ToolTipText(FText::FromString(Tooltip))
					.ColorAndOpacity(Color)
				];
		}

		TSharedPtr<FNibsLODRow> Item;
	};
}

void SNibsLODBatchPanel::Construct(const FArguments& InArgs)
{
	StatusMessage = TEXT(
		"在内容浏览器选中静态模型或文件夹，或在关卡中选中物体，然后点「读取选中」。"
		"已有自定义 LOD、Nanite 网格会跳过。执行后若改动落在当前关卡，会自动重建纹理流送数据；"
		"使用静态光照的关卡建议重新构建光照；Lumen/全动态光照可跳过。"
		"贴图属性只读，修复请用 T-03「NIBS 纹理流送」面板。");

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("ToolPanel.GroupBorder"))
		.Padding(8.f)
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 6.f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("NIBS 批量 LOD · T-06")))
				.Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 6.f)
			[
				MakeToolbar()
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 4.f)
			[
				MakeSettings()
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 4.f)
			[
				MakePresets()
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 4.f)
			[
				SNew(STextBlock)
				.Text(this, &SNibsLODBatchPanel::GetStatsText)
			]

			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			[
				SNew(SBorder)
				.Padding(FMargin(1.f))
				[
					SAssignNew(RowListView, SListView<TSharedPtr<FNibsLODRow>>)
					.ListItemsSource(&Rows)
					.OnGenerateRow(this, &SNibsLODBatchPanel::OnGenerateRow)
					.SelectionMode(ESelectionMode::None)
					.HeaderRow(MakeHeaderRow())
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 6.f, 0.f, 0.f)
			[
				SNew(STextBlock)
				.AutoWrapText(true)
				.ColorAndOpacity(FSlateColor(FLinearColor(0.72f, 0.72f, 0.72f)))
				.Text(this, &SNibsLODBatchPanel::GetStatusText)
			]
		]
	];
}

TSharedRef<SHeaderRow> SNibsLODBatchPanel::MakeHeaderRow()
{
	return SNew(SHeaderRow)
		+ SHeaderRow::Column(TEXT("Check"))
		.FixedWidth(34.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("选")))

		+ SHeaderRow::Column(TEXT("Asset"))
		.FillWidth(2.6f)
		.DefaultLabel(FText::FromString(TEXT("资产")))

		+ SHeaderRow::Column(TEXT("LOD"))
		.FixedWidth(48.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("LOD")))

		+ SHeaderRow::Column(TEXT("Sizes"))
		.FillWidth(1.5f)
		.DefaultLabel(FText::FromString(TEXT("屏幕尺寸")))

		+ SHeaderRow::Column(TEXT("Triangles"))
		.FillWidth(2.8f)
		.DefaultLabel(FText::FromString(TEXT("三角形")))

		+ SHeaderRow::Column(TEXT("Tex"))
		.FixedWidth(140.f)
		.DefaultLabel(FText::FromString(TEXT("贴图流送（只读）")))

		+ SHeaderRow::Column(TEXT("Slots"))
		.FixedWidth(52.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("材质")))

		+ SHeaderRow::Column(TEXT("Status"))
		.FillWidth(1.6f)
		.DefaultLabel(FText::FromString(TEXT("状态")));
}

TSharedRef<SWidget> SNibsLODBatchPanel::MakeToolbar()
{
	return SNew(SHorizontalBox)

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 4.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("读取内容浏览器选中")))
			.ToolTipText(FText::FromString(TEXT("读取内容浏览器选中的静态模型或文件夹，递归收集 StaticMesh")))
			.OnClicked(this, &SNibsLODBatchPanel::OnScanContentBrowserClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 4.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("读取关卡全部")))
			.ToolTipText(FText::FromString(TEXT("一键遍历当前已加载关卡的所有 Actor，收集所有 StaticMeshComponent 所用模型")))
			.OnClicked(this, &SNibsLODBatchPanel::OnScanLevelAllClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("读取关卡选中物体")))
			.ToolTipText(FText::FromString(TEXT("读取关卡中选中 Actor 的 StaticMeshComponent 所用模型")))
			.OnClicked(this, &SNibsLODBatchPanel::OnScanLevelSelectionClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 4.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("全选")))
			.OnClicked(this, &SNibsLODBatchPanel::OnSelectAllClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("全不选")))
			.OnClicked(this, &SNibsLODBatchPanel::OnSelectNoneClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(this, &SNibsLODBatchPanel::GetApplyButtonText)
			.ToolTipText(FText::FromString(TEXT("对勾选且未跳过自定义 LOD 的模型批量生成 LOD")))
			.IsEnabled(this, &SNibsLODBatchPanel::IsApplyEnabled)
			.OnClicked(this, &SNibsLODBatchPanel::OnApplyClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("打开输出目录")))
			.ToolTipText(FText::FromString(TEXT("打开 Saved/NibsLODBatch，查看扫描与执行日志")))
			.OnClicked(this, &SNibsLODBatchPanel::OnOpenOutputDirClicked)
		];
}

TSharedRef<SWidget> SNibsLODBatchPanel::MakeSettings()
{
	auto MakeLabel = [](const TCHAR* Text)
	{
		return SNew(SBox)
			.VAlign(VAlign_Center)
			.Padding(0.f, 0.f, 3.f, 0.f)
			[
				SNew(STextBlock).Text(FText::FromString(Text))
			];
	};

	return SNew(SHorizontalBox)

		+ SHorizontalBox::Slot().AutoWidth()[MakeLabel(TEXT("LOD 数"))]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(SBox).WidthOverride(42.f)
			[
				SAssignNew(LodCountBox, SEditableTextBox)
				.Text(FText::FromString(TEXT("3")))
			]
		]

		+ SHorizontalBox::Slot().AutoWidth()[MakeLabel(TEXT("LOD1 %"))]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(SBox).WidthOverride(42.f)
			[
				SAssignNew(P1Box, SEditableTextBox)
				.Text(FText::FromString(TEXT("50")))
			]
		]

		+ SHorizontalBox::Slot().AutoWidth()[MakeLabel(TEXT("LOD2 %"))]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(SBox).WidthOverride(42.f)
			[
				SAssignNew(P2Box, SEditableTextBox)
				.Text(FText::FromString(TEXT("20")))
			]
		]

		+ SHorizontalBox::Slot().AutoWidth()[MakeLabel(TEXT("LOD3 %"))]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(SBox).WidthOverride(42.f)
			[
				SAssignNew(P3Box, SEditableTextBox)
				.Text(FText::FromString(TEXT("10")))
			]
		]

		+ SHorizontalBox::Slot().AutoWidth()[MakeLabel(TEXT("LOD Group"))]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(SBox).WidthOverride(100.f)
			[
				SAssignNew(GroupBox, SEditableTextBox)
				.Text(FText::FromString(TEXT("Props")))
				.ToolTipText(FText::FromString(TEXT("常用：Props / SmallProp / Foliage / Architecture；无效值会跳过")))
			]
		]

		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SAssignNew(SaveAssetsCheck, SCheckBox)
			.IsChecked(ECheckBoxState::Checked)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("执行后保存资产")))
			]
		];
}

TSharedRef<SWidget> SNibsLODBatchPanel::MakePresets()
{
	auto MakePresetButton = [this](const TCHAR* Label, int32 Count, int32 P1, int32 P2, int32 P3)
	{
		return SNew(SButton)
			.Text(FText::FromString(Label))
			.OnClicked_Lambda([this, Count, P1, P2, P3]()
			{
				ApplyPreset(Count, P1, P2, P3);
				return FReply::Handled();
			});
	};

	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("预设：")))
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 4.f, 0.f)[MakePresetButton(TEXT("小道具 2级 50%"), 2, 50, 20, 10)]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 4.f, 0.f)[MakePresetButton(TEXT("普通 3级 50/20"), 3, 50, 20, 10)]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 4.f, 0.f)[MakePresetButton(TEXT("硬表面 3级 60/30"), 3, 60, 30, 15)]
		+ SHorizontalBox::Slot().AutoWidth()[MakePresetButton(TEXT("主角 4级 60/30/15"), 4, 60, 30, 15)];
}

TSharedRef<ITableRow> SNibsLODBatchPanel::OnGenerateRow(
	TSharedPtr<FNibsLODRow> Item, const TSharedRef<STableViewBase>& OwnerTable)
{
	return SNew(SNibsLODBatchRow, OwnerTable).Item(Item);
}

FReply SNibsLODBatchPanel::OnScanContentBrowserClicked()
{
	ScanContentBrowser();
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnScanLevelAllClicked()
{
	ScanLevelAll();
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnScanLevelSelectionClicked()
{
	ScanLevelSelection();
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnSelectAllClicked()
{
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bEligible)
		{
			Row->bChecked = true;
		}
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnSelectNoneClicked()
{
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (Row.IsValid())
		{
			Row->bChecked = false;
		}
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnApplyClicked()
{
	ApplyChecked();
	return FReply::Handled();
}

FReply SNibsLODBatchPanel::OnOpenOutputDirClicked()
{
	FPlatformProcess::ExploreFolder(*GetOutputDir());
	return FReply::Handled();
}

void SNibsLODBatchPanel::ScanContentBrowser()
{
	Rows.Reset();

	TArray<FAssetData> SelectedAssets;
	TArray<FString> SelectedFolders;
	if (FContentBrowserModule* ContentBrowser = FModuleManager::GetModulePtr<FContentBrowserModule>(TEXT("ContentBrowser")))
	{
		ContentBrowser->Get().GetSelectedAssets(SelectedAssets);
		ContentBrowser->Get().GetSelectedFolders(SelectedFolders);
	}

	TSet<FString> Seen;
	for (const FAssetData& Data : SelectedAssets)
	{
		if (Data.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
		{
			AddMesh(Cast<UStaticMesh>(Data.GetAsset()), Seen);
		}
	}

	if (SelectedFolders.Num() > 0)
	{
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		for (const FString& Folder : SelectedFolders)
		{
			TArray<FAssetData> FolderAssets;
			Registry.GetAssetsByPath(FName(*Folder), FolderAssets, true);
			for (const FAssetData& Data : FolderAssets)
			{
				if (Data.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
				{
					AddMesh(Cast<UStaticMesh>(Data.GetAsset()), Seen);
				}
			}
		}
	}

	LastScanned = Rows.Num();
	Rows.Sort([](const TSharedPtr<FNibsLODRow>& A, const TSharedPtr<FNibsLODRow>& B)
	{
		return A->AssetPath < B->AssetPath;
	});

	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	if (Rows.Num() == 0)
	{
		SetStatus(TEXT("内容浏览器没有选中 StaticMesh 或包含 StaticMesh 的文件夹。"));
	}
	else
	{
		WriteScanCsv();
		SetStatus(FString::Printf(TEXT("已读取 %d 个 StaticMesh；已有自定义 LOD 的模型会跳过。日志已写入 Saved/NibsLODBatch。"), Rows.Num()));
	}
}

void SNibsLODBatchPanel::ScanLevelAll()
{
	Rows.Reset();

	TSet<FString> Seen;
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			TInlineComponentArray<UStaticMeshComponent*> Components(*It);
			for (UStaticMeshComponent* Component : Components)
			{
				if (Component)
				{
					AddMesh(Component->GetStaticMesh(), Seen);
				}
			}
		}
	}

	LastScanned = Rows.Num();
	Rows.Sort([](const TSharedPtr<FNibsLODRow>& A, const TSharedPtr<FNibsLODRow>& B)
	{
		return A->AssetPath < B->AssetPath;
	});

	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	if (Rows.Num() == 0)
	{
		SetStatus(TEXT("当前已加载关卡中没有找到 StaticMeshComponent。"));
	}
	else
	{
		WriteScanCsv();
		SetStatus(FString::Printf(TEXT("已读取当前关卡全部 StaticMesh：%d 个；可逐行取消勾选。"), Rows.Num()));
	}
}

void SNibsLODBatchPanel::ScanLevelSelection()
{
	Rows.Reset();

	TSet<FString> Seen;
	if (GEditor)
	{
		if (USelection* Selection = GEditor->GetSelectedActors())
		{
			for (FSelectionIterator It(*Selection); It; ++It)
			{
				if (AActor* Actor = Cast<AActor>(*It))
				{
					TInlineComponentArray<UStaticMeshComponent*> Components(Actor);
					for (UStaticMeshComponent* Component : Components)
					{
						if (Component)
						{
							AddMesh(Component->GetStaticMesh(), Seen);
						}
					}
				}
			}
		}
	}

	LastScanned = Rows.Num();
	Rows.Sort([](const TSharedPtr<FNibsLODRow>& A, const TSharedPtr<FNibsLODRow>& B)
	{
		return A->AssetPath < B->AssetPath;
	});

	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	if (Rows.Num() == 0)
	{
		SetStatus(TEXT("关卡中没有选中带 StaticMeshComponent 的 Actor。"));
	}
	else
	{
		WriteScanCsv();
		SetStatus(FString::Printf(TEXT("已读取 %d 个关卡 StaticMesh；已有自定义 LOD 的模型会跳过。"), Rows.Num()));
	}
}

void SNibsLODBatchPanel::AddMesh(UStaticMesh* Mesh, TSet<FString>& Seen)
{
	if (!Mesh)
	{
		return;
	}

	const FString Path = Mesh->GetPathName();
	if (Seen.Contains(Path))
	{
		return;
	}
	Seen.Add(Path);

	TSharedPtr<FNibsLODRow> Row = MakeShared<FNibsLODRow>();
	Row->Mesh = Mesh;
	Row->AssetPath = Path;
	Row->LODCount = Mesh->GetNumSourceModels();
	for (int32 Index = 0; Index < Row->LODCount; ++Index)
	{
		Row->Triangles.Add(Mesh->GetNumTriangles(Index));
	}
	Row->MaterialSlots = Mesh->GetStaticMaterials().Num();

	LodBatchReadScreenSizes(Mesh, Row->ScreenSizes);

	// 贴图侧只读审计：提示会削弱流送收益的贴图，写入仍归 T-03
	LodBatchAuditTextures(Mesh, *Row);

	if (Mesh->bDoFastBuild)
	{
		Row->bEligible = false;
		Row->Status = TEXT("跳过：FastBuild 网格");
	}
	else if (!Mesh->IsMeshDescriptionValid(0))
	{
		Row->bEligible = false;
		Row->Status = TEXT("跳过：LOD0 源数据无效");
	}
	else if (Mesh->NaniteSettings.bEnabled)
	{
		Row->bEligible = false;
		Row->Status = TEXT("跳过：Nanite 开启（LOD 不参与 Nanite 渲染）");
	}
	else if (HasCustomLODs(Mesh))
	{
		Row->bEligible = false;
		Row->Status = TEXT("跳过：已有自定义 LOD");
	}
	else
	{
		Row->bEligible = true;
		Row->Status = Row->HasValidScreenSizes()
			? TEXT("可处理")
			: TEXT("可处理；屏幕尺寸非单调，执行后按自动尺寸重算并重建流送");
	}

	Row->bChecked = Row->bEligible;
	Rows.Add(Row);
}

void SNibsLODBatchPanel::ApplyPreset(int32 InLodCount, int32 InP1, int32 InP2, int32 InP3)
{
	if (LodCountBox.IsValid())
	{
		LodCountBox->SetText(FText::FromString(FString::FromInt(FMath::Clamp(InLodCount, 1, 8))));
	}
	if (P1Box.IsValid())
	{
		P1Box->SetText(FText::FromString(FString::FromInt(FMath::Clamp(InP1, 1, 100))));
	}
	if (P2Box.IsValid())
	{
		P2Box->SetText(FText::FromString(FString::FromInt(FMath::Clamp(InP2, 1, 100))));
	}
	if (P3Box.IsValid())
	{
		P3Box->SetText(FText::FromString(FString::FromInt(FMath::Clamp(InP3, 1, 100))));
	}
}

void SNibsLODBatchPanel::ApplyChecked()
{
	TArray<TSharedPtr<FNibsLODRow>> Targets;
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked && Row->bEligible)
		{
			Targets.Add(Row);
		}
	}

	if (Targets.Num() == 0)
	{
		SetStatus(TEXT("没有勾选可处理的模型。"));
		return;
	}

	TArray<FString> LogLines;
	LogLines.Add(TEXT("asset,old_lod_count,new_lod_count,old_tris_lod0,new_tris_lod0,status"));

	int32 Success = 0;
	int32 Failed = 0;
	TSet<UStaticMesh*> AppliedMeshes;

	// 整批放在一个事务里：网格 LOD 与 LOD Group 的改动可以整批 Undo。
	{
		const FScopedTransaction Transaction(FText::FromString(TEXT("NIBS 批量 LOD：生成 LOD")));
		FScopedSlowTask SlowTask(Targets.Num(), FText::FromString(TEXT("批量生成 LOD")));
		SlowTask.MakeDialog();

		for (const TSharedPtr<FNibsLODRow>& Row : Targets)
		{
			SlowTask.EnterProgressFrame(1.f, FText::FromString(Row->AssetPath));

			UStaticMesh* Mesh = Row->Mesh.Get();
			const int32 OldCount = Row->LODCount;
			const int32 OldTriangles = Row->GetLOD0Triangles();
			FString Result;
			const bool bOk = ApplyToMesh(Mesh, Result);
			if (bOk)
			{
				++Success;
				if (Mesh)
				{
					AppliedMeshes.Add(Mesh);
				}
			}
			else
			{
				++Failed;
			}

			int32 NewCount = OldCount;
			int32 NewTriangles = OldTriangles;
			if (Mesh)
			{
				NewCount = Mesh->GetNumSourceModels();
				NewTriangles = Mesh->GetNumTriangles(0);
				Row->LODCount = NewCount;
				Row->Triangles.Reset();
				for (int32 Index = 0; Index < NewCount; ++Index)
				{
					Row->Triangles.Add(Mesh->GetNumTriangles(Index));
				}
				Row->MaterialSlots = Mesh->GetStaticMaterials().Num();
				LodBatchReadScreenSizes(Mesh, Row->ScreenSizes);
			}
			Row->Status = Result;

			LogLines.Add(FString::Printf(
				TEXT("%s,%d,%d,%d,%d,%s"),
				*CsvField(Row->AssetPath), OldCount, NewCount, OldTriangles, NewTriangles, *CsvField(Result)));
		}
	}

	WriteApplyCsv(LogLines);

	// 纹理流送对齐：组件里的流送数据由 LOD 屏幕尺寸 / UV 密度推导，
	// 改完 LOD 必须重建，否则贴图 mip 会与新 LOD 错位。贴图属性本身只读，仍由 T-03 负责。
	FString StreamingNote;
	FString LightingNote;
	if (AppliedMeshes.Num() > 0)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		bool bAnyInCurrentWorld = false;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It && !bAnyInCurrentWorld; ++It)
			{
				TArray<UStaticMeshComponent*> Components;
				It->GetComponents<UStaticMeshComponent>(Components);
				for (const UStaticMeshComponent* Component : Components)
				{
					if (Component && AppliedMeshes.Contains(Component->GetStaticMesh()))
					{
						bAnyInCurrentWorld = true;
						break;
					}
				}
			}
		}

		if (World && bAnyInCurrentWorld)
		{
			const double StartSeconds = FPlatformTime::Seconds();
			const bool bStreamingOk = FEditorBuildUtils::EditorBuildTextureStreaming(World);
			StreamingNote = FString::Printf(
				TEXT(" 已%s当前关卡的纹理流送数据（Build Texture Streaming，%.2f 秒）；关卡已标记修改，请保存关卡。"),
				bStreamingOk ? TEXT("重建") : TEXT("尝试重建"),
				FPlatformTime::Seconds() - StartSeconds);
		}
		else
		{
			StreamingNote = TEXT(
				" 改动的网格不在当前关卡：请打开其所在关卡后执行 Build > Build Texture Streaming，否则贴图 mip 会与新 LOD 错位。");
		}

		// LOD 变更可能让静态光照的烘焙结果过期；Lumen / 全动态光照无需此步
		LightingNote = TEXT(
			" 若关卡使用静态光照（烘焙光照），且本次改动了 LOD Group 或 LOD0，建议执行 Build > Build Lighting Only；不重建不会删除已有光照贴图，但可能出现光照过期。Lumen/全动态光照可忽略。");
	}

	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	SetStatus(FString::Printf(
		TEXT("批量 LOD 完成：成功 %d，失败/跳过 %d。日志已写入 Saved/NibsLODBatch。%s%s"),
		Success, Failed, *StreamingNote, *LightingNote));
}

bool SNibsLODBatchPanel::ApplyToMesh(UStaticMesh* Mesh, FString& OutStatus) const
{
	if (!Mesh)
	{
		OutStatus = TEXT("跳过：资产已卸载");
		return false;
	}

	if (Mesh->bDoFastBuild)
	{
		OutStatus = TEXT("跳过：FastBuild 网格");
		return false;
	}

	if (!Mesh->IsMeshDescriptionValid(0))
	{
		OutStatus = TEXT("跳过：LOD0 源数据无效");
		return false;
	}

	if (Mesh->NaniteSettings.bEnabled)
	{
		OutStatus = TEXT("跳过：Nanite 开启");
		return false;
	}

	if (HasCustomLODs(Mesh))
	{
		OutStatus = TEXT("跳过：已有自定义 LOD");
		return false;
	}

	const int32 NewCount = GetLodCount();
	if (NewCount < 1 || NewCount > 8)
	{
		OutStatus = TEXT("跳过：LOD 数必须在 1–8");
		return false;
	}

	const int32 OldCount = Mesh->GetNumSourceModels();
	if (OldCount <= 0)
	{
		OutStatus = TEXT("跳过：没有源模型");
		return false;
	}

	Mesh->Modify();
	Mesh->PreEditChange(nullptr);

	// 先应用 LOD Group：UStaticMesh::SetLODGroup 会把 LOD 数与减面比例重置为组默认值，
	// 因此必须在写入用户参数之前调用；组未变化时跳过，避免无谓地重置 LightMapResolution。
	TArray<FName> Groups;
	UStaticMesh::GetLODGroups(Groups);
	const FName Group = GetLODGroup();
	if (Groups.Contains(Group) && Mesh->LODGroup != Group)
	{
		Mesh->SetLODGroup(Group, false);
	}

	Mesh->SetNumSourceModels(NewCount);

	for (int32 Index = 1; Index < NewCount; ++Index)
	{
		FStaticMeshSourceModel& Model = Mesh->GetSourceModel(Index);
		Model.ReductionSettings.PercentTriangles = GetPercent(Index) / 100.f;
		Model.ReductionSettings.BaseLODModel = 0;
	}

	Mesh->bAutoComputeLODScreenSize = true;
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();

	bool bSaved = false;
	if (SaveAssetsCheck.IsValid() && SaveAssetsCheck->IsChecked())
	{
		if (UEditorAssetSubsystem* AssetSubsystem = GEditor ? GEditor->GetEditorSubsystem<UEditorAssetSubsystem>() : nullptr)
		{
			bSaved = AssetSubsystem->SaveLoadedAsset(Mesh, true);
		}
	}

	OutStatus = FString::Printf(
		TEXT("已生成 %d 级%s"),
		NewCount,
		bSaved ? TEXT("，已保存") : TEXT("，未保存"));
	return true;
}

bool SNibsLODBatchPanel::HasCustomLODs(const UStaticMesh* Mesh) const
{
	if (!Mesh)
	{
		return true;
	}

	for (int32 Index = 1; Index < Mesh->GetNumSourceModels(); ++Index)
	{
		if (Mesh->GetSourceModel(Index).IsMeshDescriptionValid())
		{
			return true;
		}
	}
	return false;
}

FString SNibsLODBatchPanel::MakeTriangleColumn(const FNibsLODRow& Row, int32 LODIndex) const
{
	if (LODIndex < 0)
	{
		return TrianglesLabel(Row.Triangles);
	}
	if (Row.Triangles.IsValidIndex(LODIndex))
	{
		return FString::FromInt(Row.Triangles[LODIndex]);
	}
	return TEXT("-");
}

int32 SNibsLODBatchPanel::GetLodCount() const
{
	int32 Value = 3;
	if (LodCountBox.IsValid())
	{
		Value = FCString::Atoi(*LodCountBox->GetText().ToString());
	}
	return FMath::Clamp(Value, 1, 8);
}

int32 SNibsLODBatchPanel::GetPercent(int32 LODIndex) const
{
	auto ReadBox = [](const TSharedPtr<SEditableTextBox>& Box, int32 DefaultValue)
	{
		if (!Box.IsValid())
		{
			return DefaultValue;
		}
		return FMath::Clamp(FCString::Atoi(*Box->GetText().ToString()), 1, 100);
	};

	switch (LODIndex)
	{
	case 1: return ReadBox(P1Box, 50);
	case 2: return ReadBox(P2Box, 20);
	case 3: return ReadBox(P3Box, 10);
	default: return 10;
	}
}

FName SNibsLODBatchPanel::GetLODGroup() const
{
	FString Group = GroupBox.IsValid() ? GroupBox->GetText().ToString().TrimStartAndEnd() : FString();
	if (Group.IsEmpty())
	{
		Group = TEXT("Props");
	}
	return FName(*Group);
}

void SNibsLODBatchPanel::WriteScanCsv() const
{
	TArray<FString> Lines;
	Lines.Add(TEXT("asset,lod_count,tris_lod0,tris_lod1,tris_lod2,tris_lod3,tris_lod4,tris_lod5,tris_lod6,tris_lod7,material_slots,eligible,status"));

	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (!Row.IsValid())
		{
			continue;
		}

		TArray<FString> Fields;
		Fields.Add(CsvField(Row->AssetPath));
		Fields.Add(FString::FromInt(Row->LODCount));
		for (int32 Index = 0; Index < 8; ++Index)
		{
			Fields.Add(Row->Triangles.IsValidIndex(Index) ? FString::FromInt(Row->Triangles[Index]) : FString());
		}
		Fields.Add(FString::FromInt(Row->MaterialSlots));
		Fields.Add(Row->bEligible ? TEXT("1") : TEXT("0"));
		Fields.Add(CsvField(Row->Status));
		Lines.Add(FString::Join(Fields, TEXT(",")));
	}

	const FString Path = FPaths::Combine(GetOutputDir(), FString::Printf(TEXT("lod_scan_%s.csv"), *GetTimestamp()));
	FFileHelper::SaveStringArrayToFile(Lines, *Path);
}

void SNibsLODBatchPanel::WriteApplyCsv(const TArray<FString>& Lines) const
{
	if (Lines.Num() == 0)
	{
		return;
	}
	const FString Path = FPaths::Combine(GetOutputDir(), FString::Printf(TEXT("lod_apply_%s.csv"), *GetTimestamp()));
	FFileHelper::SaveStringArrayToFile(Lines, *Path);
}

FString SNibsLODBatchPanel::GetOutputDir() const
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("NibsLODBatch"));
	FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*Directory);
	return Directory;
}

FString SNibsLODBatchPanel::GetTimestamp() const
{
	return FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
}

void SNibsLODBatchPanel::SetStatus(const FString& InStatus)
{
	StatusMessage = InStatus;
	UE_LOG(LogNibsLODBatch, Log, TEXT("%s"), *InStatus);
}

FText SNibsLODBatchPanel::GetStatsText() const
{
	int32 Eligible = 0;
	int32 Checked = 0;
	int32 TextureRisk = 0;
	int32 InvalidSizes = 0;
	int64 TotalTriangles = 0;
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (!Row.IsValid())
		{
			continue;
		}
		if (Row->bEligible)
		{
			++Eligible;
		}
		if (Row->bChecked && Row->bEligible)
		{
			++Checked;
		}
		TextureRisk += Row->HasTextureRisk() ? 1 : 0;
		InvalidSizes += Row->HasValidScreenSizes() ? 0 : 1;
		TotalTriangles += Row->GetLOD0Triangles();
	}

	return FText::FromString(FString::Printf(
		TEXT("已读取 %d 个模型，可处理 %d，勾选 %d；贴图流送风险 %d，屏幕尺寸异常 %d；LOD0 合计 %lld 三角面。"),
		Rows.Num(), Eligible, Checked, TextureRisk, InvalidSizes, TotalTriangles));
}

FText SNibsLODBatchPanel::GetStatusText() const
{
	return FText::FromString(StatusMessage);
}

FText SNibsLODBatchPanel::GetApplyButtonText() const
{
	int32 Count = 0;
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked && Row->bEligible)
		{
			++Count;
		}
	}
	return FText::FromString(FString::Printf(TEXT("批量生成 LOD (%d)"), Count));
}

bool SNibsLODBatchPanel::IsApplyEnabled() const
{
	for (const TSharedPtr<FNibsLODRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked && Row->bEligible)
		{
			return true;
		}
	}
	return false;
}

#endif // WITH_EDITOR
