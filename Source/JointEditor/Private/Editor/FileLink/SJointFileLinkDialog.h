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

	TArray<TSharedPtr<FFormatItem>> Formats;
	TSharedPtr<FFormatItem> SelectedFormat;
	TSharedPtr<SComboBox<TSharedPtr<FFormatItem>>> FormatCombo;

	FText Status;
};
