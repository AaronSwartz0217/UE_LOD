#include "Editor/SNibsLODBatchPanel.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/StaticMeshComponent.h"
#include "ContentBrowserModule.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "IContentBrowserSingleton.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopedSlowTask.h"
#include "NibsLODBatchLog.h"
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

			if (ColumnName == TEXT("Triangles"))
			{
				return MakeCell(TrianglesLabel(Item->Triangles), TEXT("每级三角形数量"), FSlateColor::UseForeground());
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
		"已有自定义 LOD 的模型会跳过，避免覆盖美术手工 LOD。");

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
				.Text(FText::FromString(TEXT("NIBS 批量 LOD · F06")))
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

		+ SHeaderRow::Column(TEXT("Triangles"))
		.FillWidth(2.8f)
		.DefaultLabel(FText::FromString(TEXT("三角形")))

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
	else if (HasCustomLODs(Mesh))
	{
		Row->bEligible = false;
		Row->Status = TEXT("跳过：已有自定义 LOD");
	}
	else
	{
		Row->bEligible = true;
		Row->Status = TEXT("可处理");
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

	FScopedSlowTask SlowTask(Targets.Num(), FText::FromString(TEXT("批量生成 LOD")));
	SlowTask.MakeDialog();

	TArray<FString> LogLines;
	LogLines.Add(TEXT("asset,old_lod_count,new_lod_count,old_tris_lod0,new_tris_lod0,status"));

	int32 Success = 0;
	int32 Failed = 0;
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
		}
		Row->Status = Result;

		LogLines.Add(FString::Printf(
			TEXT("%s,%d,%d,%d,%d,%s"),
			*CsvField(Row->AssetPath), OldCount, NewCount, OldTriangles, NewTriangles, *CsvField(Result)));
	}

	WriteApplyCsv(LogLines);

	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	SetStatus(FString::Printf(TEXT("批量 LOD 完成：成功 %d，失败/跳过 %d。日志已写入 Saved/NibsLODBatch。"), Success, Failed));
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
	Mesh->SetNumSourceModels(NewCount);

	TArray<FName> Groups;
	UStaticMesh::GetLODGroups(Groups);
	const FName Group = GetLODGroup();
	if (Groups.Contains(Group))
	{
		Mesh->SetLODGroup(Group, false);
	}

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
		TotalTriangles += Row->GetLOD0Triangles();
	}

	return FText::FromString(FString::Printf(
		TEXT("已读取 %d 个模型，可处理 %d，勾选 %d；LOD0 合计 %lld 三角面。"),
		Rows.Num(), Eligible, Checked, TotalTriangles));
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
