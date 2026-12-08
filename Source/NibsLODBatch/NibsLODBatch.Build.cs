using UnrealBuildTool;

public class NibsLODBatch : ModuleRules
{
	public NibsLODBatch(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"UnrealEd",
			"Slate",
			"SlateCore",
			"ToolMenus",
			"ContentBrowser",
			"AssetRegistry",
			"InputCore",
			"ApplicationCore",
			// 贴图只读审计需要 GMaxRHIFeatureLevel
			"RHI"
		});
	}
}
