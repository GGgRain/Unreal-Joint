//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "SJointFileLinkDialog.h"

#include "DesktopPlatformModule.h"
#include "Editor.h"
#include "IDesktopPlatform.h"
#include "JointEditorStyle.h"
#include "JointFileLinkUI.h"
#include "JointManager.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextSync.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "Interfaces/IMainFrameModule.h"
#include "Misc/Paths.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SJointFileLinkDialog"

void SJointFileLinkDialog::Open(const EMode Mode, UJointManager* Manager)
{
	if (Mode != EMode::Import && !Manager) return;

	const FText Title = Mode == EMode::Import ? LOCTEXT("ImportTitle", "Import a File as a Joint Manager")
		: FText::Format(Mode == EMode::Link ? LOCTEXT("LinkTitle", "Link {0} to a File") : LOCTEXT("ExportTitle", "Export {0} to a File"), FText::FromString(Manager->GetName()));

	const TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(Title)
		.ClientSize(FVector2D(640, 360))
		.SupportsMinimize(false)
		.SupportsMaximize(false);

	Window->SetContent(SNew(SJointFileLinkDialog).Mode(Mode).Manager(Manager).Window(Window));

	TSharedPtr<SWindow> Parent;
	if (FModuleManager::Get().IsModuleLoaded("MainFrame")) Parent = FModuleManager::LoadModuleChecked<IMainFrameModule>("MainFrame").GetParentWindow();

	FSlateApplication::Get().AddModalWindow(Window, Parent);
}

void SJointFileLinkDialog::Construct(const FArguments& InArgs)
{
	Mode = InArgs._Mode;
	Manager = InArgs._Manager;
	Window = InArgs._Window;

	//The first file: the linked file, else the default document; for an import, the scripts folder.
	if (UJointManager* Target = Manager.Get())
	{
		const FJointFileLink Link = UJointScriptingLibrary::GetLink(Target);
		File = Link.IsLinked() ? FJointTextSync::GetLinkedFile(Target) : FJointTextSync::GetDefaultFile(Target->GetPackage()->GetName());
		bReadOnly = Link.bReadOnly;
	}
	else
	{
		File = UJointScriptingLibrary::GetScriptsDirectory() / TEXT("");
	}

	RefreshFormats();

	const FText Explanation =
		Mode == EMode::Link ? LOCTEXT("LinkExplanation", "The Joint manager is linked to the file with the format, and saved. An existing file is neither applied nor written over (the dialog tells when it differs); a missing file is written when the format can create it.")
		: Mode == EMode::Import ? LOCTEXT("ImportExplanation", "The file is applied to the Joint manager its document names (created when it doesn't exist), then the Joint manager is linked to the file and saved.")
		: LOCTEXT("ExportExplanation", "The Joint manager is written to the file with the format. An existing file is written over only when it is a document of this Joint manager, or with Overwrite; a file linked to another Joint manager never is.");

	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(8)
		[
			SNew(STextBlock).Text(Explanation).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8, 4)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(SBox).WidthOverride(60)[SNew(STextBlock).Text(LOCTEXT("FileLabel", "File"))]
			]
			+ SHorizontalBox::Slot().FillWidth(1)
			[
				SNew(SEditableTextBox)
				.Text_Lambda([this]() { return FText::FromString(File); })
				.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type) { SetFile(Text.ToString()); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
			[
				SNew(SButton)
				.ToolTipText(Mode == EMode::Export ? LOCTEXT("BrowseSaveTooltip", "Choose where to write the file.") : LOCTEXT("BrowseOpenTooltip", "Choose a file."))
				.OnClicked(this, &SJointFileLinkDialog::OnBrowse)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 4, 0)
					[
						SNew(SImage).Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("Icons.FolderOpen")).DesiredSizeOverride(FVector2D(16, 16))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(STextBlock).Text(LOCTEXT("Browse", "Browse..."))
					]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8, 4)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(SBox).WidthOverride(60)[SNew(STextBlock).Text(LOCTEXT("FormatLabel", "Format"))]
			]
			+ SHorizontalBox::Slot().FillWidth(1)
			[
				SAssignNew(FormatCombo, SComboBox<TSharedPtr<FFormatItem>>)
				.OptionsSource(&Formats)
				.OnGenerateWidget_Lambda([](const TSharedPtr<FFormatItem>& Item)
				{
					const FText Name = FJointFileLinkUI::GetFormatName(Item->Class.Get());
					return SNew(STextBlock).Text(Item->bMatches ? Name : FText::Format(LOCTEXT("OtherExtension", "{0} (another extension)"), Name));
				})
				.OnSelectionChanged_Lambda([this](const TSharedPtr<FFormatItem>& Item, ESelectInfo::Type) { SelectedFormat = Item; Status = FText(); })
				[
					SNew(STextBlock).Text(this, &SJointFileLinkDialog::GetSelectedFormatText)
				]
			]
		];

	if (Mode != EMode::Export)
	{
		Box->AddSlot().AutoHeight().Padding(8, 4)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this]() { return bReadOnly ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this](const ECheckBoxState State) { bReadOnly = State == ECheckBoxState::Checked; })
			.ToolTipText(LOCTEXT("ReadOnlyTooltip", "Never write the file from the Joint manager. A format that can't update files makes the link read only anyway."))
			[
				SNew(STextBlock).Text(LOCTEXT("ReadOnly", "Read only"))
			]
		];
	}
	else
	{
		Box->AddSlot().AutoHeight().Padding(8, 4)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this]() { return bOverwrite ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this](const ECheckBoxState State) { bOverwrite = State == ECheckBoxState::Checked; })
			.ToolTipText(LOCTEXT("OverwriteTooltip", "Write over a file that has changes the Joint manager doesn't have, or that is not a document of this Joint manager."))
			[
				SNew(STextBlock).Text(LOCTEXT("Overwrite", "Overwrite"))
			]
		];
	}

	Box->AddSlot().FillHeight(1).Padding(8, 4)
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot()
		[
			SNew(STextBlock).Text_Lambda([this]() { return Status; }).AutoWrapText(true)
		]
	];

	TSharedRef<SHorizontalBox> Buttons = SNew(SHorizontalBox) + SHorizontalBox::Slot().FillWidth(1);

	if (Mode != EMode::Link)
	{
		Buttons->AddSlot().AutoWidth().Padding(4, 0)
		[
			SNew(SButton).Text(LOCTEXT("Preview", "Dry Run")).ToolTipText(LOCTEXT("PreviewTooltip", "Check without changing anything."))
			.IsEnabled(this, &SJointFileLinkDialog::CanConfirm).OnClicked(this, &SJointFileLinkDialog::OnPreview)
		];
	}

	Buttons->AddSlot().AutoWidth().Padding(4, 0)
	[
		SNew(SButton).Text(this, &SJointFileLinkDialog::GetConfirmText).IsEnabled(this, &SJointFileLinkDialog::CanConfirm).OnClicked(this, &SJointFileLinkDialog::OnConfirm)
	];
	Buttons->AddSlot().AutoWidth().Padding(4, 0)
	[
		SNew(SButton).Text(LOCTEXT("Cancel", "Cancel")).OnClicked(this, &SJointFileLinkDialog::OnCancel)
	];

	Box->AddSlot().AutoHeight().Padding(8)[Buttons];

	ChildSlot[Box];
}

void SJointFileLinkDialog::SetFile(const FString& InFile)
{
	File = InFile.TrimStartAndEnd();
	Status = FText();
	RefreshFormats();
}

void SJointFileLinkDialog::RefreshFormats()
{
	const TWeakObjectPtr<UClass> Previous = SelectedFormat.IsValid() ? SelectedFormat->Class : nullptr;

	Formats.Reset();
	SelectedFormat.Reset();

	for (UClass* FormatClass : UJointFileFormat::GetFormatClasses())
	{
		const UJointFileFormat* Format = FormatClass->GetDefaultObject<UJointFileFormat>();
		if (Mode == EMode::Export && Format->WriteSupport == EJointFormatWrite::None) continue;

		const TSharedPtr<FFormatItem> Item = MakeShared<FFormatItem>();
		Item->Class = FormatClass;
		Item->bMatches = Format->MatchesFile(File);
		Formats.Add(Item);
	}

	Formats.StableSort([](const TSharedPtr<FFormatItem>& A, const TSharedPtr<FFormatItem>& B) { return A->bMatches && !B->bMatches; });

	const TArray<TSharedPtr<FFormatItem>> Matching = Formats.FilterByPredicate([](const TSharedPtr<FFormatItem>& Item) { return Item->bMatches; });

	//The format the user chose is kept while it still reads the file; the only matching format is preselected.
	if (const TSharedPtr<FFormatItem>* Kept = Matching.FindByPredicate([&Previous](const TSharedPtr<FFormatItem>& Item) { return Item->Class == Previous; }))
	{
		SelectedFormat = *Kept;
	}
	else if (Matching.Num() == 1)
	{
		SelectedFormat = Matching[0];
	}

	//The link of the Joint manager names its format.
	if (Mode == EMode::Link && Manager.IsValid())
	{
		const FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager.Get());
		if (Link.IsLinked() && FPaths::IsSamePath(FJointTextSync::GetLinkedFile(Manager.Get()), File))
		{
			if (const TSharedPtr<FFormatItem>* Linked = Formats.FindByPredicate([&Link](const TSharedPtr<FFormatItem>& Item) { return Item->Class.Get() == Link.Format.Get(); }))
			{
				SelectedFormat = *Linked;
			}
		}
	}

	if (FormatCombo.IsValid())
	{
		FormatCombo->RefreshOptions();
		FormatCombo->SetSelectedItem(SelectedFormat);
	}
}

FReply SJointFileLinkDialog::OnBrowse()
{
	IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
	if (!DesktopPlatform) return FReply::Handled();

	//The dialog is a modal window: the file dialog is its child, else it can open behind it.
	const void* ParentHandle = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared());
	const FString Directory = FPaths::DirectoryExists(File) ? File : FPaths::GetPath(File);
	const FString Filter = FJointFileLinkUI::GetFileFilter(Mode == EMode::Export);

	TArray<FString> Picked;
	const bool bPicked = Mode == EMode::Export
		? DesktopPlatform->SaveFileDialog(ParentHandle, LOCTEXT("SaveTitle", "Export to").ToString(), Directory, FPaths::GetCleanFilename(File), Filter, EFileDialogFlags::None, Picked)
		: DesktopPlatform->OpenFileDialog(ParentHandle, LOCTEXT("OpenTitle", "Choose a file").ToString(), Directory, FString(), Filter, EFileDialogFlags::None, Picked);

	if (bPicked && Picked.Num() > 0) SetFile(FPaths::ConvertRelativePathToFull(Picked[0]));

	return FReply::Handled();
}

FReply SJointFileLinkDialog::OnPreview()
{
	UClass* Format = GetSelectedFormat();

	if (Mode == EMode::Import)
	{
		FJointApplyOptions Options;
		Options.bDryRun = true;
		Options.bCreateMissing = true;
		Options.Format = Format;

		const FJointScriptResult Result = UJointScriptingLibrary::Apply(nullptr, File, Options);
		FString Text = FJointFileLinkUI::Describe(Result);
		if (Result.bSucceeded) Text += TEXT("\n\n") + FJointFileLinkUI::DescribePlan(Result.Plan);
		Status = FText::FromString(Text);
	}
	else if (Mode == EMode::Export && Manager.IsValid())
	{
		FJointExportOptions Options;
		Options.bDryRun = true;
		Options.bOverwrite = bOverwrite;
		Options.Format = Format;
		ShowResult(UJointScriptingLibrary::Export(Manager.Get(), File, Options));
	}

	return FReply::Handled();
}

FReply SJointFileLinkDialog::OnConfirm()
{
	UClass* Format = GetSelectedFormat();
	const FText Title = GetConfirmText();

	if (Mode == EMode::Link)
	{
		UJointManager* Target = Manager.Get();
		if (!Target) return OnCancel();

		FJointLinkOptions Options;
		Options.Format = Format;
		Options.bReadOnly = bReadOnly;

		FJointScriptResult Result = UJointScriptingLibrary::Link(Target, File, Options);
		if (!Result.bSucceeded)
		{
			ShowResult(Result);
			return FReply::Handled();
		}

		const FJointScriptResult Saved = UJointScriptingLibrary::Save(Target);
		if (!Saved.bSucceeded) Result = Saved;

		FJointFileLinkUI::Notify(Title, Result);
		Close();
	}
	else if (Mode == EMode::Import)
	{
		FJointApplyOptions ApplyOptions;
		ApplyOptions.bCreateMissing = true;
		ApplyOptions.bWriteBack = false;
		ApplyOptions.Format = Format;

		const FJointScriptResult Applied = UJointScriptingLibrary::Apply(nullptr, File, ApplyOptions);
		if (!Applied.bSucceeded || !Applied.Manager)
		{
			ShowResult(Applied);
			return FReply::Handled();
		}

		FJointLinkOptions LinkOptions;
		LinkOptions.Format = Format;
		LinkOptions.bReadOnly = bReadOnly;

		FJointScriptResult Result = UJointScriptingLibrary::Link(Applied.Manager, File, LinkOptions);
		if (Result.bSucceeded) Result = UJointScriptingLibrary::Save(Applied.Manager);
		if (Result.bSucceeded) Result.Message = Applied.Message + TEXT(" ") + Result.Message;

		if (!Result.bSucceeded)
		{
			ShowResult(Result);
			return FReply::Handled();
		}

		if (GEditor) GEditor->SyncBrowserToObjects(TArray<UObject*>{Applied.Manager});

		FJointFileLinkUI::Notify(Title, Result);
		Close();
	}
	else
	{
		UJointManager* Target = Manager.Get();
		if (!Target) return OnCancel();

		FJointExportOptions Options;
		Options.bOverwrite = bOverwrite;
		Options.Format = Format;

		const FJointScriptResult Result = UJointScriptingLibrary::Export(Target, File, Options);
		if (!Result.bSucceeded)
		{
			ShowResult(Result);
			return FReply::Handled();
		}

		FJointFileLinkUI::Notify(Title, Result);
		Close();
	}

	return FReply::Handled();
}

FReply SJointFileLinkDialog::OnCancel()
{
	Close();
	return FReply::Handled();
}

UClass* SJointFileLinkDialog::GetSelectedFormat() const
{
	return SelectedFormat.IsValid() ? SelectedFormat->Class.Get() : nullptr;
}

FText SJointFileLinkDialog::GetSelectedFormatText() const
{
	if (SelectedFormat.IsValid()) return FJointFileLinkUI::GetFormatName(SelectedFormat->Class.Get());

	const int32 Matching = Formats.FilterByPredicate([](const TSharedPtr<FFormatItem>& Item) { return Item->bMatches; }).Num();
	return Matching > 1 ? LOCTEXT("ChooseFormat", "Several formats read this file: choose one") : LOCTEXT("NoMatchingFormat", "No format reads this extension: choose one");
}

FText SJointFileLinkDialog::GetConfirmText() const
{
	return Mode == EMode::Link ? LOCTEXT("Link", "Link") : Mode == EMode::Import ? LOCTEXT("Import", "Import") : LOCTEXT("Export", "Export");
}

bool SJointFileLinkDialog::CanConfirm() const
{
	return SelectedFormat.IsValid() && !File.IsEmpty() && !FPaths::DirectoryExists(File) && (Mode != EMode::Import || IFileManager::Get().FileExists(*File));
}

void SJointFileLinkDialog::ShowResult(const FJointScriptResult& Result)
{
	Status = FText::FromString(FJointFileLinkUI::Describe(Result));
}

void SJointFileLinkDialog::Close()
{
	if (const TSharedPtr<SWindow> Pinned = Window.Pin()) Pinned->RequestDestroyWindow();
}

#undef LOCTEXT_NAMESPACE
