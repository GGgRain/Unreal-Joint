//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Input/SComboBox.h"

class SWindow;
class UJointManager;
struct FJointScriptResult;

/**
 * Pick a file and the format that reads it, then:
 * - Link: link a Joint manager to the file (Link), and save it.
 * - Import: apply the file to the Joint manager it names, creating it (Apply with bCreateMissing), link it to the file, and save it.
 * - Export: write a Joint manager to the file with the format (Export), ex) a new .jdsl file.
 * The formats offered are the ones whose extensions match the file first, preselected when there is only one.
 * Link and Import show how the link will store the file (relative to the project, or {Root}/...). A file outside the project and every root
 * can be linked by adding a root for its folder in the same dialog.
 */
class SJointFileLinkDialog : public SCompoundWidget
{
public:

	enum class EMode : uint8
	{
		Link,
		Import,
		Export
	};

	SLATE_BEGIN_ARGS(SJointFileLinkDialog) {}
		SLATE_ARGUMENT(EMode, Mode)
		SLATE_ARGUMENT(TWeakObjectPtr<UJointManager>, Manager)
		SLATE_ARGUMENT(TWeakPtr<SWindow>, Window)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Open the dialog as a modal window. Manager: the Joint manager of Link and Export. */
	static void Open(EMode Mode, UJointManager* Manager);

private:

	struct FFormatItem
	{
		TWeakObjectPtr<UClass> Class;
		bool bMatches = false;
	};

	void SetFile(const FString& InFile);
	void RefreshFormats();

	/** How the link will store the file, or the choices to add a root when no root contains it. */
	void RefreshStoredPath();

	/** The new root can be added: a valid name that no other root uses for another folder. Empty when it can. */
	FText GetNewRootProblem() const;

	FReply OnBrowse();
	FReply OnPreview();
	FReply OnConfirm();
	FReply OnCancel();

	UClass* GetSelectedFormat() const;
	FText GetSelectedFormatText() const;
	FText GetConfirmText() const;
	bool CanConfirm() const;

	void ShowResult(const FJointScriptResult& Result);
	void Close();

private:

	EMode Mode = EMode::Link;
	TWeakObjectPtr<UJointManager> Manager;
	TWeakPtr<SWindow> Window;

	FString File;
	bool bReadOnly = false;
	bool bOverwrite = false;

	//The stored form of the file (Link and Import).
	FString StoredPath;
	FString StoredRoot;
	bool bRootReadOnly = false;

	//No root contains the file: the root to add for it.
	bool bOutsideRoots = false;
	FString NewRootName;
	TArray<TSharedPtr<FString>> RootFolderOptions;
	TSharedPtr<FString> SelectedRootFolder;
	TSharedPtr<SComboBox<TSharedPtr<FString>>> RootFolderCombo;

	TArray<TSharedPtr<FFormatItem>> Formats;
	TSharedPtr<FFormatItem> SelectedFormat;
	TSharedPtr<SComboBox<TSharedPtr<FFormatItem>>> FormatCombo;

	FText Status;
};
