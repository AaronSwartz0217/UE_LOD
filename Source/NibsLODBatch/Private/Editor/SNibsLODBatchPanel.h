#pragma once

#include "CoreMinimal.h"
#include "Editor/NibsLODBatchTypes.h"
#include "Input/Reply.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

#if WITH_EDITOR

class SEditableTextBox;
class SCheckBox;
class SHeaderRow;

/**
 * T-06 批量 LOD 面板。
 * 只处理没有自定义 LOD 的 StaticMesh，避免覆盖美术手工 LOD。
 */
class SNibsLODBatchPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SNibsLODBatchPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	TSharedRef<SHeaderRow> MakeHeaderRow();
	TSharedRef<SWidget> MakeToolbar();
	TSharedRef<SWidget> MakeSettings();
	TSharedRef<SWidget> MakePresets();
	TSharedRef<ITableRow> OnGenerateRow(TSharedPtr<FNibsLODRow> Item, const TSharedRef<STableViewBase>& OwnerTable);

	FReply OnScanContentBrowserClicked();
	FReply OnScanLevelAllClicked();
	FReply OnScanLevelSelectionClicked();
	FReply OnSelectAllClicked();
	FReply OnSelectNoneClicked();
	FReply OnApplyClicked();
	FReply OnOpenOutputDirClicked();

	void ScanContentBrowser();
	void ScanLevelAll();
	void ScanLevelSelection();
	void AddMesh(UStaticMesh* Mesh, TSet<FString>& Seen);
	void ApplyPreset(int32 InLodCount, int32 InP1, int32 InP2, int32 InP3);
	void ApplyChecked();

	bool ApplyToMesh(UStaticMesh* Mesh, FString& OutStatus) const;
	bool HasCustomLODs(const UStaticMesh* Mesh) const;
	FString MakeTriangleColumn(const FNibsLODRow& Row, int32 LODIndex) const;

	int32 GetLodCount() const;
	int32 GetPercent(int32 LODIndex) const;
	FName GetLODGroup() const;

	void WriteScanCsv() const;
	void WriteApplyCsv(const TArray<FString>& Lines) const;
	FString GetOutputDir() const;
	FString GetTimestamp() const;
	void SetStatus(const FString& InStatus);

	FText GetStatsText() const;
	FText GetStatusText() const;
	FText GetApplyButtonText() const;
	bool IsApplyEnabled() const;

	TArray<TSharedPtr<FNibsLODRow>> Rows;
	TSharedPtr<SListView<TSharedPtr<FNibsLODRow>>> RowListView;

	TSharedPtr<SEditableTextBox> LodCountBox;
	TSharedPtr<SEditableTextBox> P1Box;
	TSharedPtr<SEditableTextBox> P2Box;
	TSharedPtr<SEditableTextBox> P3Box;
	TSharedPtr<SEditableTextBox> GroupBox;
	TSharedPtr<SCheckBox> SaveAssetsCheck;

	FString StatusMessage;
	int32 LastScanned = 0;
};

#endif // WITH_EDITOR
