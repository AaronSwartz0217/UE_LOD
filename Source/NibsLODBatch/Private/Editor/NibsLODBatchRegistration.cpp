#include "Editor/NibsLODBatchRegistration.h"

#if WITH_EDITOR

#include "Delegates/Delegate.h"
#include "Editor/SNibsLODBatchPanel.h"
#include "Framework/Docking/TabManager.h"
#include "NibsLODBatchLog.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"

namespace
{
	const FName LODBatchTabName(TEXT("NibsLODBatch"));
	const FName LODBatchMenuOwner(TEXT("NibsLODBatch"));
	FDelegateHandle MenuStartupHandle;

	TSharedRef<SDockTab> SpawnLODBatchTab(const FSpawnTabArgs& Args)
	{
		return SNew(SDockTab)
			.TabRole(ETabRole::NomadTab)
			[
				SNew(SNibsLODBatchPanel)
			];
	}

	void OpenLODBatchTab()
	{
		FGlobalTabmanager::Get()->TryInvokeTab(FTabId(LODBatchTabName));
	}

	void RegisterMenus()
	{
		UToolMenus* Menus = UToolMenus::Get();
		if (!Menus)
		{
			UE_LOG(LogNibsLODBatch, Warning, TEXT("[NibsT06] ToolMenus 不可用，菜单入口未注册，可从 Window 菜单打开标签页"));
			return;
		}

		FToolMenuOwnerScoped OwnerScoped(LODBatchMenuOwner);

		UToolMenu* ToolsMenu = Menus->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"));
		if (!ToolsMenu)
		{
			UE_LOG(LogNibsLODBatch, Warning, TEXT("[NibsT06] 未找到 Tools 菜单，跳过菜单注册"));
			return;
		}

		FToolMenuSection& Section = ToolsMenu->FindOrAddSection(TEXT("NibsTools"), FText::FromString(TEXT("NIBS")));
		Section.AddMenuEntry(
			TEXT("NibsLODBatchPanel"),
			FText::FromString(TEXT("NIBS 批量 LOD（T-06）")),
			FText::FromString(TEXT("批量读取 StaticMesh，生成 LOD、设置减面比例与 LOD Group，并输出审计 CSV")),
			FSlateIcon(),
			FUIAction(FExecuteAction::CreateStatic(&OpenLODBatchTab)));

		UE_LOG(LogNibsLODBatch, Log, TEXT("[NibsT06] 已注册面板：Tools > NIBS > NIBS 批量 LOD（T-06）"));
	}
}

void NibsLODBatch::RegisterPanel()
{
	FGlobalTabmanager::Get()
		->RegisterNomadTabSpawner(LODBatchTabName, FOnSpawnTab::CreateStatic(&SpawnLODBatchTab))
		.SetDisplayName(FText::FromString(TEXT("NIBS 批量 LOD")))
		.SetTooltipText(FText::FromString(TEXT("T-06 批量生成 StaticMesh LOD，输出扫描和执行日志")));

	if (UToolMenus* Menus = UToolMenus::Get())
	{
		MenuStartupHandle = UToolMenus::RegisterStartupCallback(
			FSimpleMulticastDelegate::FDelegate::CreateStatic(&RegisterMenus));
	}
	else
	{
		UE_LOG(LogNibsLODBatch, Warning, TEXT("[NibsT06] ToolMenus 不可用，菜单入口未注册，可从 Window 菜单打开标签页"));
	}
}

void NibsLODBatch::UnregisterPanel()
{
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(LODBatchTabName);
	if (MenuStartupHandle.IsValid())
	{
		UToolMenus::UnRegisterStartupCallback(MenuStartupHandle);
		MenuStartupHandle.Reset();
	}
	if (UToolMenus* Menus = UToolMenus::Get())
	{
		Menus->UnregisterOwnerByName(LODBatchMenuOwner);
	}
}

#endif // WITH_EDITOR
