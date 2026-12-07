//Copyright 2022~2024 DevGrain. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Framework/Commands/Commands.h"

class FJointEditorStyle;
class FUICommandInfo;


class JOINTEDITOR_API FJointEditorCommands : public TCommands<FJointEditorCommands>
{
public:
	FJointEditorCommands();

public:
	virtual void RegisterCommands() override;

public:
	
	TSharedPtr<FUICommandInfo> CompileJoint;

public:
	
	TSharedPtr<FUICommandInfo> SetShowNormalConnection;
	TSharedPtr<FUICommandInfo> SetShowRecursiveConnection;
	TSharedPtr<FUICommandInfo> SetShowContextTextRawEditorBox;

	TSharedPtr<FUICommandInfo> OpenJointManagementTab;
	TSharedPtr<FUICommandInfo> OpenJointCompilerTab;
	TSharedPtr<FUICommandInfo> OpenJointBulkSearchReplaceTab;

	TSharedPtr<FUICommandInfo> OpenSearchTab;
	TSharedPtr<FUICommandInfo> OpenReplaceTab;

public:

	TSharedPtr<FUICommandInfo> JumpToSelection;

public:
	
	TSharedPtr<FUICommandInfo> QuickPickSelection;
	TSharedPtr<FUICommandInfo> EscapeNodePickingMode;

public:
	
	TSharedPtr<FUICommandInfo> RemoveAllBreakpoints;
	TSharedPtr<FUICommandInfo> EnableAllBreakpoints;
	TSharedPtr<FUICommandInfo> DisableAllBreakpoints;
	TSharedPtr<FUICommandInfo> ToggleDebuggerExecution;

public:

	TSharedPtr<FUICommandInfo> DissolveSubNodesIntoParentNode;
	TSharedPtr<FUICommandInfo> DissolveExactSubNodeIntoParentNode;
	TSharedPtr<FUICommandInfo> DissolveOnlySubNodesIntoParentNode;

	TSharedPtr<FUICommandInfo> SolidifySubNodesFromParentNode;
	
public:
	
	TSharedPtr<FUICommandInfo> CreateNodePresetFromSelectedBaseNode;

	/** Open the file of the selected node's source (UJointEdGraphNode::GetNodeSource) at its position. */
	TSharedPtr<FUICommandInfo> OpenNodeSource;

	/** Arrange the selected nodes, or every node of the graph, by their links and sizes (FJointGraphArranger). */
	TSharedPtr<FUICommandInfo> ArrangeNodes;

public:

	TSharedPtr<FUICommandInfo> ShowIndividualVisibilityButtonForSimpleDisplayProperty;

public:
	
	TSharedPtr<FUICommandInfo> CreateFoundation;

public:

	TSharedPtr<FUICommandInfo> DeleteEntry;

private:
	
	TSharedPtr<FUICommandList> PluginCommands;
	
	// only these classes can access the command list directly
	friend class FJointEditorToolkit;
	friend class FJointEditorToolbar;
	friend class FJointEditorModule;
	
};

class JOINTEDITOR_API FJointDebuggerCommands : public TCommands<FJointDebuggerCommands>
{
public:
	FJointDebuggerCommands();

public:
	virtual void RegisterCommands() override;

public:
	TSharedPtr<FUICommandInfo> ForwardInto;
	TSharedPtr<FUICommandInfo> ForwardOver;
	TSharedPtr<FUICommandInfo> StepOut;

	TSharedPtr<FUICommandInfo> PausePlaySession;
	TSharedPtr<FUICommandInfo> ResumePlaySession;
	TSharedPtr<FUICommandInfo> StopPlaySession;

};
