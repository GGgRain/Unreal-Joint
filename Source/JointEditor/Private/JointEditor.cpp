//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEditor.h"

#include "AssetToolsModule.h"
#include "JointEdGraphNodesCustomization.h"

#include "JointEditorCommands.h"
#include "JointEditorStyle.h"

#include "JointFragmentActions.h"
#include "JointManagerActions.h"
#include "JointBuildPresetActions.h"
#include "JointNodePresetActions.h"
#include "JointScriptParserActions.h"

#include "JointGraphPinSlateFactory.h"
#include "JointGraphNodeSlateFactory.h"

#include "EdGraphUtilities.h"
#include "ISequencerModule.h"
#include "JointEditorSettings.h"
#include "JointManagement.h"
#include "JointManagementTabs.h"
#include "JointManager.h"
#include "JointNodePreset.h"
#include "Node/JointNodeBase.h"
#include "Node/JointFragment.h"
#include "SharedType/JointSharedTypes.h"
#include "Debug/JointDebugger.h"
#include "EditorTools/SJointBulkSearchReplace.h"

#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Widgets/Docking/SDockTab.h"

#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"
#include "Asset/Thumbnail/JointManagerThumbnailRenderer.h"
#include "Sequencer/JointMovieTrackEditor.h"
#include "UObject/CoreRedirects.h"
#include "Editor/Text/JointTextSync.h"

#define LOCTEXT_NAMESPACE "JointEditorModule"

TSharedPtr<FExtensibilityManager> FJointEditorModule::GetMenuExtensibilityManager()
{
	return MenuExtensibilityManager;
}

TSharedPtr<FExtensibilityManager> FJointEditorModule::GetToolBarExtensibilityManager()
{
	return ToolBarExtensibilityManager;
}


void FJointEditorModule::StartupModule()
{
	FJointEditorCommands::Register();
	FJointDebuggerCommands::Register();

	RegisterModuleCommand();

	JointTextSourceTagHandle = FJointTextSync::RegisterAssetRegistryTags();

	FJointEditorStyle::ResetToDefault();

	RegisterAssetTools();
	RegisterMenuExtensions();
	RegisterSequencerTrack();
	CacheClassLayoutNames();
	UnregisterClassLayout(); // Remove Default Layout;
	RegisterClassLayout();
	
	//Joint 2.9f: JointCoreRedirects
	AppendActiveJointRedirects();

	JointManagementTabHandler = FJointManagementTabHandler::MakeInstance();

	JointManagementTabHandler->AddSubTab(FJointManagementTab_JointEditorUtilityTab::MakeInstance());
	JointManagementTabHandler->AddSubTab(FJointManagementTab_JointEditorScriptLinkerTab::MakeInstance());
	JointManagementTabHandler->AddSubTab(FJointManagementTab_NodeClassManagementTab::MakeInstance());

	JointNodeStyleFactory = MakeShareable(new FJointGraphNodeSlateFactory);
	JointGraphPinFactory = MakeShareable(new FJointGraphPinSlateFactory);

	FEdGraphUtilities::RegisterVisualNodeFactory(JointNodeStyleFactory);
	FEdGraphUtilities::RegisterVisualPinFactory(JointGraphPinFactory);

	RegisterDebugger();

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(JointToolTabNames::JointManagementTab,
	                                                  FOnSpawnTab::CreateRaw(
		                                                  this, &FJointEditorModule::OnSpawnJointManagementTab))
		.SetDisplayName(LOCTEXT("JointManagementDisplayName", "Joint Management"))
		.SetMenuType(ETabSpawnerMenuType::Enabled)
		.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
		.SetIcon(FSlateIcon(FJointEditorStyle::GetStyleSetName(), "JointUI.Image.Joint3d"));

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(JointToolTabNames::JointBulkSearchReplaceTab,
	                                                  FOnSpawnTab::CreateRaw(
		                                                  this, &FJointEditorModule::OnSpawnJointBulkSearchReplaceTab))
		.SetDisplayName(LOCTEXT("JointBulkSearchReplaceDisplayName", "Joint Bulk Search & Replace"))
		.SetMenuType(ETabSpawnerMenuType::Enabled)
		.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
		.SetIcon(FSlateIcon(FJointEditorStyle::GetStyleSetName(), "JointUI.Image.Joint3d"));

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(JointToolTabNames::JointCompilerTab,
	                                                  FOnSpawnTab::CreateRaw(
		                                                  this, &FJointEditorModule::OnSpawnJointCompilerTab))
		.SetDisplayName(LOCTEXT("JointCompilerDisplayName", "Joint Compiler"))
		.SetMenuType(ETabSpawnerMenuType::Hidden);
}

void FJointEditorModule::ShutdownModule()
{
	FJointTextSync::UnregisterAssetRegistryTags(JointTextSourceTagHandle);

	FlushClassCaches();

	UnregisterAssetTools();
	UnregisterMenuExtensions();
	UnregisterSequencerTrack();
	UnregisterClassLayout();
	UnregisterDebugger();

	FEdGraphUtilities::UnregisterVisualNodeFactory(JointNodeStyleFactory);
	FEdGraphUtilities::UnregisterVisualPinFactory(JointGraphPinFactory);

	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(JointToolTabNames::JointManagementTab);
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(JointToolTabNames::JointBulkSearchReplaceTab);
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(JointToolTabNames::JointCompilerTab);

	MenuExtensibilityManager.Reset();
	RegisteredAssetTypeActions.Reset();
	ToolBarExtensibilityManager.Reset();
	JointNodeStyleFactory.Reset();
	JointGraphPinFactory.Reset();
	JointManagementTabHandler.Reset();
}

bool FJointEditorModule::SupportsDynamicReloading()
{
	return true;
}

void FJointEditorModule::RegisterAssetTools()
{
	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

	EAssetTypeCategories::Type AssetCategory = AssetTools.RegisterAdvancedAssetCategory(
		FName(TEXT("Joint")), FText::FromName(TEXT("Joint")));

	RegisterAssetTypeAction(AssetTools, MakeShareable(new FJointManagerActions(AssetCategory)));
	RegisterAssetTypeAction(AssetTools, MakeShareable(new FJointFragmentActions(AssetCategory)));
	RegisterAssetTypeAction(AssetTools, MakeShareable(new FJointBuildPresetActions(AssetCategory)));
	RegisterAssetTypeAction(AssetTools, MakeShareable(new FJointScriptParserActions(AssetCategory)));
	RegisterAssetTypeAction(AssetTools, MakeShareable(new FJointNodePresetActions(AssetCategory)));
}

void FJointEditorModule::RegisterSequencerTrack()
{
	ISequencerModule& SequencerModule = FModuleManager::Get().LoadModuleChecked<ISequencerModule>( "Sequencer" );

	JointNativeMovieTrackCreateEditorHandle = SequencerModule.RegisterTrackEditor( FOnCreateTrackEditor::CreateStatic( &FJointMovieTrackEditor::CreateTrackEditor ) );
}

void FJointEditorModule::UnregisterSequencerTrack()
{
	if (ISequencerModule* SequencerModule = FModuleManager::GetModulePtr<ISequencerModule>("Sequencer"))
	{
		SequencerModule->UnRegisterTrackEditor(JointNativeMovieTrackCreateEditorHandle);
	}
	JointNativeMovieTrackCreateEditorHandle.Reset();
}

void FJointEditorModule::RegisterAssetTypeAction(IAssetTools& AssetTools, TSharedRef<IAssetTypeActions> Action)
{
	AssetTools.RegisterAssetTypeActions(Action);
	RegisteredAssetTypeActions.Add(Action);
}

void FJointEditorModule::RegisterModuleCommand()
{
	FJointEditorCommands::Get().PluginCommands->MapAction(
		FJointEditorCommands::Get().OpenJointManagementTab
		, FExecuteAction::CreateStatic(&FJointEditorModule::OpenJointManagementTab)
	);

	FJointEditorCommands::Get().PluginCommands->MapAction(
		FJointEditorCommands::Get().OpenJointBulkSearchReplaceTab
		, FExecuteAction::CreateStatic(&FJointEditorModule::OpenJointBulkSearchReplaceTab)
	);

	FJointEditorCommands::Get().PluginCommands->MapAction(
		FJointEditorCommands::Get().OpenJointCompilerTab
		, FExecuteAction::CreateStatic(&FJointEditorModule::OpenJointCompilerTab)
	);
}

void FJointEditorModule::AppendActiveJointRedirects()
{
	if (UJointEditorSettings* Settings = UJointEditorSettings::Get())
	{
		TArray<FCoreRedirect> Redirects;

		for (const FJointCoreRedirect& CoreRedirect : Settings->JointCoreRedirects)
		{
			FCoreRedirect RawCoreRedirect(
				ECoreRedirectFlags::Type_Class,
				FJointCoreRedirectObjectName::ConvertToCoreRedirectObjectName(CoreRedirect.OldName),
				FJointCoreRedirectObjectName::ConvertToCoreRedirectObjectName(CoreRedirect.NewName));

			Redirects.Add(RawCoreRedirect);
		}

		FCoreRedirects::AddRedirectList(TArrayView<FCoreRedirect>(Redirects), "JointCoreRedirect");
	}
}

void FJointEditorModule::OpenJointManagementTab()
{
	FGlobalTabmanager::Get()->TryInvokeTab(JointToolTabNames::JointManagementTab);
}

void FJointEditorModule::OpenJointBulkSearchReplaceTab()
{
	FGlobalTabmanager::Get()->TryInvokeTab(JointToolTabNames::JointBulkSearchReplaceTab);
}

void FJointEditorModule::OpenJointCompilerTab()
{
	FGlobalTabmanager::Get()->TryInvokeTab(JointToolTabNames::JointCompilerTab);
}

TSharedRef<SDockTab> FJointEditorModule::OnSpawnJointManagementTab(const FSpawnTabArgs& SpawnTabArgs)
{
	return JointManagementTabHandler->SpawnJointManagementTab();
}

TSharedRef<SDockTab> FJointEditorModule::OnSpawnJointBulkSearchReplaceTab(const FSpawnTabArgs& SpawnTabArgs)
{
	auto NomadTab = SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		.Label(LOCTEXT("JointBulkSearchReplaceTabTitle", "Joint Bulk Search & Replace"));

	auto TabManager = FGlobalTabmanager::Get()->NewTabManager(NomadTab);
	TabManager->SetOnPersistLayout(
		FTabManager::FOnPersistLayout::CreateStatic(
			[](const TSharedRef<FTabManager::FLayout>& InLayout)
			{
				if (InLayout->GetPrimaryArea().Pin().IsValid())
				{
					FLayoutSaveRestore::SaveToConfig(GEditorLayoutIni, InLayout);
				}
			}
		)
	);

	NomadTab->SetTabIcon(FJointEditorStyle::Get().GetBrush("ClassIcon.JointManager"));

	NomadTab->SetOnTabClosed(
		SDockTab::FOnTabClosedCallback::CreateStatic(
			[](TSharedRef<SDockTab> Self, TWeakPtr<FTabManager> TabManager)
			{
				TSharedPtr<FTabManager> OwningTabManager = TabManager.Pin();
				if (OwningTabManager.IsValid())
				{
					FLayoutSaveRestore::SaveToConfig(GEditorLayoutIni, OwningTabManager->PersistLayout());
					OwningTabManager->CloseAllAreas();
				}
			}
			, TWeakPtr<FTabManager>(TabManager)
		)
	);

	FJointEditorModule& EditorModule = FModuleManager::GetModuleChecked<FJointEditorModule>("JointEditor");

	auto MainWidget = SNew(SJointBulkSearchReplace)
		.TabManager(TabManager);

	NomadTab->SetContent(MainWidget);
	return NomadTab;
}

TSharedRef<SDockTab> FJointEditorModule::OnSpawnJointCompilerTab(const FSpawnTabArgs& SpawnTabArgs)
{
	auto NomadTab = SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		.Label(LOCTEXT("JointCompilerTabTitle", "Joint Compiler"));

	auto TabManager = FGlobalTabmanager::Get()->NewTabManager(NomadTab);
	TabManager->SetOnPersistLayout(
		FTabManager::FOnPersistLayout::CreateStatic(
			[](const TSharedRef<FTabManager::FLayout>& InLayout)
			{
				if (InLayout->GetPrimaryArea().Pin().IsValid())
				{
					FLayoutSaveRestore::SaveToConfig(GEditorLayoutIni, InLayout);
				}
			}
		)
	);

	NomadTab->SetTabIcon(FJointEditorStyle::Get().GetBrush("ClassIcon.JointManager"));

	NomadTab->SetOnTabClosed(
		SDockTab::FOnTabClosedCallback::CreateStatic(
			[](TSharedRef<SDockTab> Self, TWeakPtr<FTabManager> TabManager)
			{
				TSharedPtr<FTabManager> OwningTabManager = TabManager.Pin();
				if (OwningTabManager.IsValid())
				{
					FLayoutSaveRestore::SaveToConfig(GEditorLayoutIni, OwningTabManager->PersistLayout());
					OwningTabManager->CloseAllAreas();
				}
			}
			, TWeakPtr<FTabManager>(TabManager)
		)
	);

	FJointEditorModule& EditorModule = FModuleManager::GetModuleChecked<FJointEditorModule>("JointEditor");

	//auto MainWidget = SNew(SJointManagement).TabManager(TabManager);

	//NomadTab->SetContent(MainWidget);
	return NomadTab;
}

void FJointEditorModule::UnregisterAssetTools()
{
	FAssetToolsModule* AssetToolsModule = FModuleManager::GetModulePtr<FAssetToolsModule>("AssetTools");

	if (AssetToolsModule != nullptr)
	{
		IAssetTools& AssetTools = AssetToolsModule->Get();

		for (auto Action : RegisteredAssetTypeActions) { AssetTools.UnregisterAssetTypeActions(Action); }
	}
}

void FJointEditorModule::RegisterClassLayout()
{
	CacheClassLayoutNames();
	FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");

	//Class Detail Customization

	PropertyModule.RegisterCustomClassLayout(JointNodeBaseLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointNodeInstanceCustomizationBase::MakeInstance));

	PropertyModule.RegisterCustomClassLayout(JointEdGraphNodeLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointEdGraphNodesCustomizationBase::MakeInstance));

	PropertyModule.RegisterCustomClassLayout(JointEdGraphLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointEdGraphCustomization::MakeInstance));

	PropertyModule.RegisterCustomClassLayout(JointManagerLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointManagerCustomization::MakeInstance));


	PropertyModule.RegisterCustomClassLayout(JointBuildPresetLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointBuildPresetCustomization::MakeInstance));
	
	PropertyModule.RegisterCustomClassLayout(JointNodePresetLayoutName
	                                         , FOnGetDetailCustomizationInstance::CreateStatic(
		                                         &FJointNodePresetCustomization::MakeInstance));
	

	PropertyModule.RegisterCustomPropertyTypeLayout(JointNodePointerLayoutName,
	                                                FOnGetPropertyTypeCustomizationInstance::CreateStatic(
		                                                &FJointNodePointerStructCustomization::MakeInstance));
	
	PropertyModule.RegisterCustomPropertyTypeLayout(JointScriptLinkerFileEntryLayoutName,
	                                                FOnGetPropertyTypeCustomizationInstance::CreateStatic(
		                                                &FJointScriptLinkerFileEntryCustomization::MakeInstance));
	
	
	PropertyModule.RegisterCustomPropertyTypeLayout(JointScriptLinkerDataElementLayoutName,
	                                                FOnGetPropertyTypeCustomizationInstance::CreateStatic(
		                                                &FJointScriptLinkerDataElementCustomization::MakeInstance));
		                                                
	
	PropertyModule.RegisterCustomPropertyTypeLayout(JointScriptLinkerMappingLayoutName,
	                                                FOnGetPropertyTypeCustomizationInstance::CreateStatic(
		                                                &FJointScriptLinkerMappingCustomization::MakeInstance));
	
	
	PropertyModule.RegisterCustomPropertyTypeLayout(JointScriptLinkerDataLayoutName,
	                                                FOnGetPropertyTypeCustomizationInstance::CreateStatic(
		                                                &FJointScriptLinkerDataCustomization::MakeInstance));
	
	PropertyModule.NotifyCustomizationModuleChanged();
		                                                
}

void FJointEditorModule::CacheClassLayoutNames()
{
	if (bClassLayoutNamesCached)
	{
		return;
	}

	// Never resolve these reflection objects again from ShutdownModule. Depending on
	// engine shutdown/module reload order, their UObject storage may already be gone.
	JointNodeBaseLayoutName = UJointNodeBase::StaticClass()->GetFName();
	JointEdGraphNodeLayoutName = UJointEdGraphNode::StaticClass()->GetFName();
	JointEdGraphLayoutName = UJointEdGraph::StaticClass()->GetFName();
	JointManagerLayoutName = UJointManager::StaticClass()->GetFName();
	JointBuildPresetLayoutName = UJointBuildPreset::StaticClass()->GetFName();
	JointNodePresetLayoutName = UJointNodePreset::StaticClass()->GetFName();
	JointNodePointerLayoutName = FJointNodePointer::StaticStruct()->GetFName();
	JointScriptLinkerFileEntryLayoutName = FJointScriptLinkerFileEntry::StaticStruct()->GetFName();
	JointScriptLinkerDataElementLayoutName = FJointScriptLinkerDataElement::StaticStruct()->GetFName();
	JointScriptLinkerMappingLayoutName = FJointScriptLinkerMapping::StaticStruct()->GetFName();
	JointScriptLinkerDataLayoutName = FJointScriptLinkerData::StaticStruct()->GetFName();
	bClassLayoutNamesCached = true;
}

void FJointEditorModule::UnregisterClassLayout()
{
	if (!bClassLayoutNamesCached)
	{
		return;
	}

	// Loading an editor module while modules are already shutting down is unsafe.
	FPropertyEditorModule* PropertyModule = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor");
	if (!PropertyModule)
	{
		return;
	}

	//Class Detail Customization
	PropertyModule->UnregisterCustomClassLayout(JointNodeBaseLayoutName);

	PropertyModule->UnregisterCustomClassLayout(JointEdGraphNodeLayoutName);

	PropertyModule->UnregisterCustomClassLayout(JointEdGraphLayoutName);

	PropertyModule->UnregisterCustomClassLayout(JointManagerLayoutName);

	PropertyModule->UnregisterCustomClassLayout(JointBuildPresetLayoutName);

	PropertyModule->UnregisterCustomClassLayout(JointNodePresetLayoutName);

	PropertyModule->UnregisterCustomPropertyTypeLayout(JointNodePointerLayoutName);
	
	PropertyModule->UnregisterCustomPropertyTypeLayout(JointScriptLinkerFileEntryLayoutName);
	
	PropertyModule->UnregisterCustomPropertyTypeLayout(JointScriptLinkerDataElementLayoutName);
	
	PropertyModule->UnregisterCustomPropertyTypeLayout(JointScriptLinkerMappingLayoutName);
	
	PropertyModule->UnregisterCustomPropertyTypeLayout(JointScriptLinkerDataLayoutName);
}



void FJointEditorModule::StoreClassCaches()
{
	if (!ClassCache.IsValid())
	{
		ClassCache = MakeShareable(new FJointGraphNodeClassHelper(UJointNodeBase::StaticClass()));
		FJointGraphNodeClassHelper::AddObservedBlueprintClasses(UJointFragment::StaticClass());
		ClassCache->UpdateAvailableBlueprintClasses();
	}


	if (!EdClassCache.IsValid())
	{
		EdClassCache = MakeShareable(new FJointGraphNodeClassHelper(UJointEdGraphNode::StaticClass()));
		FJointGraphNodeClassHelper::AddObservedBlueprintClasses(UJointEdGraphNode::StaticClass());
		EdClassCache->UpdateAvailableBlueprintClasses();
	}
}

void FJointEditorModule::FlushClassCaches()
{
	ClassCache.Reset();
	EdClassCache.Reset();
}

void FJointEditorModule::RegisterMenuExtensions()
{
	MenuExtensibilityManager = MakeShareable(new FExtensibilityManager);
	ToolBarExtensibilityManager = MakeShareable(new FExtensibilityManager);
}

void FJointEditorModule::UnregisterMenuExtensions()
{
	MenuExtensibilityManager.Reset();
	ToolBarExtensibilityManager.Reset();
}

void FJointEditorModule::RegisterDebugger()
{
	UnregisterDebugger();

	JointDebugger = NewObject<UJointDebugger>();

	JointDebugger->AddToRoot();
}

void FJointEditorModule::UnregisterDebugger()
{
	if (JointDebugger != nullptr && JointDebugger->IsValidLowLevel())
	{
		JointDebugger->RemoveFromRoot();

		JointDebugger = nullptr;
	}
}

TSharedPtr<FJointGraphNodeClassHelper> FJointEditorModule::GetEdClassCache()
{
	return EdClassCache;
}

TSharedPtr<FJointGraphNodeClassHelper> FJointEditorModule::GetClassCache()
{
	return ClassCache;
}

FJointEditorModule* FJointEditorModule::Get()
{
	IModuleInterface& EditorModule = FModuleManager::Get().LoadModuleChecked("JointEditor");

	FJointEditorModule* CastedModule = static_cast<FJointEditorModule*>(&EditorModule);

	return CastedModule;
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FJointEditorModule, JointEditor)
