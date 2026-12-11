//Copyright 2022~2024 DevGrain. All Rights Reserved.

using UnrealBuildTool;

public class JointEditor : ModuleRules
{
	public JointEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrecompileForTargets = PrecompileTargetsType.Any;

		//The path for the source files
		PrivateIncludePaths.AddRange(new[]
		{
			"JointEditor/Public/Asset",
			"JointEditor/Public/Asset/Action",
			"JointEditor/Public/Asset/Factory",

			"JointEditor/Public/Editor",
			"JointEditor/Public/Editor/Graph",
			"JointEditor/Public/Editor/SearchTree",
			"JointEditor/Public/Editor/Management",
			"JointEditor/Public/Editor/Setting",
			"JointEditor/Public/Editor/Slate",
			"JointEditor/Public/Editor/Style",
			"JointEditor/Public/Editor/SharedType",
			"JointEditor/Public/Editor/Toolkit",
			
			"JointEditor/Public/Node",
			"JointEditor/Public/Node/SubNode",
		});
		

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"UnrealEd",
			"Joint",
			
			"VoltCore",
			"Volt",

			"ApplicationCore",

			"EditorStyle",
			"EditorWidgets",

			"PropertyEditor",
			"ToolMenus",
			"ContentBrowser",
			"ContentBrowserData", //Folder menus before 5.1 (JointEngineCompat.h)
			"DesktopWidgets",
			"DesktopPlatform",

			"InputCore",
			"Projects",

			"Slate",
			"SlateCore",

			"RenderCore",

			"UMG",
			"UMGEditor",
			
			"LevelSequence",

			"KismetWidgets",
			"Kismet",
			"KismetCompiler",
			
			"GraphEditor",

			"ApplicationCore",

			"InputDevice",

			"EditorStyle",
			"AnimationBlueprintEditor",

			"DeveloperSettings",
			"AppFramework",
			
			"AssetTools",

			//For restarting the editor
			"SettingsEditor",
			
			// Gameplay abilities related
			"GameplayTags",
			"GameplayTasks",
			"GameplayAbilities",

			//Text scripting
			"Json",
			//Calls by name with JSON arguments (FJointScriptCall)
			"JsonUtilities",
			"DirectoryWatcher",
			"EditorSubsystem",
			//Opens linked files at a node's position
			"SourceCodeAccess",
			"MainFrame",
			//File roots: opens their settings pages
			"Settings",

			//Test
			"SessionServices",
			"MessageLog", 
			"WorkspaceMenuStructure",
			
			//Deprecated: Can be removed in future updates.
			"AIGraph",
			"AnimGraph", 
			
			"MovieScene",
			//"SceneOutliner",
			//"ConfigEditor"
		});

		if (Target.Version.MajorVersion >= 5)
		{
			PrivateDependencyModuleNames.Add("ToolWidgets");
		}
		
		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"BlueprintGraph",

			"AssetTools",
			"AssetRegistry",

			"ClassViewer",
			"Joint", 
			"EditorWidgets",
			"Sequencer", 
			
			"VoltCore",
		});
	}
}