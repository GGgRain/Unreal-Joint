//Copyright 2022~2024 DevGrain. All Rights Reserved.

//The file root parts of FJointFileLinkUI (Docs/JointFileRootsPlan.md, section 5), and the File Roots tab of the Joint Management window.

#include "JointFileLinkUI.h"
#include "Editor/JointEngineCompat.h"

#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "ISettingsModule.h"
#include "JointAdvancedWidgets.h"
#include "JointEditor.h"
#include "JointEditorStyle.h"
#include "JointManagement.h"
#include "SJointFileLinksTab.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "JointEdUtils.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Setting/JointFileRootSettings.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IMainFrameModule.h"
#include "Markdown/SJointMDSlate_Admonitions.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Misc/PackageName.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "JointFileRootUI"

namespace JointFileRootUIHelpers
{
	const FSlateBrush* GetEditorBrush(const FName Name)
	{
		return FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(Name);
	}

	/** A root name as links write it: {Name}. */
	FText Braced(const FString& Name)
	{
		return FText::FromString(FString::Printf(TEXT("{%s}"), *Name));
	}

	bool IsPluginRoot(const FString& Root)
	{
		return Root.StartsWith(FJointFileRoots::PluginPrefix, ESearchCase::IgnoreCase);
	}

	/** The part of a stored path under its root. */
	FString GetPathUnderRoot(const FString& StoredPath)
	{
		FString Root;
		FString Rest;
		return FJointFileRoots::SplitStoredPath(StoredPath, Root, Rest) ? Rest : StoredPath;
	}

	int32 CountFilesIn(const FString& Folder, const TArray<FString>& StoredPaths)
	{
		int32 Count = 0;
		for (const FString& StoredPath : StoredPaths)
		{
			if (IFileManager::Get().FileExists(*(Folder / GetPathUnderRoot(StoredPath)))) ++Count;
		}
		return Count;
	}

	/**
	 * The folder next to the picked one that holds the most linked files: its parent, or one of its sub folders.
	 * The usual mistake is to pick one level too deep or too high.
	 */
	FString FindMatchingFolder(const FString& Picked, const TArray<FString>& StoredPaths, int32& OutCount)
	{
		TArray<FString> Candidates;
		Candidates.Add(FPaths::GetPath(Picked));

		TArray<FString> SubFolders;
		IFileManager::Get().FindFiles(SubFolders, *(Picked / TEXT("*")), false, true);
		for (const FString& SubFolder : SubFolders) Candidates.Add(Picked / SubFolder);

		FString Best;
		OutCount = 0;
		for (const FString& Candidate : Candidates)
		{
			if (Candidate.IsEmpty()) continue;

			const int32 Count = CountFilesIn(Candidate, StoredPaths);
			if (Count > OutCount)
			{
				OutCount = Count;
				Best = Candidate;
			}
		}
		return Best;
	}

	bool PickFolder(const FText& Title, const FString& DefaultFolder, const TSharedPtr<SWidget>& ParentWidget, FString& OutFolder)
	{
		IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
		if (!DesktopPlatform) return false;

		const void* ParentHandle = ParentWidget.IsValid()
			? FSlateApplication::Get().FindBestParentWindowHandleForDialogs(ParentWidget)
			: FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr);

		if (!DesktopPlatform->OpenDirectoryDialog(ParentHandle, Title.ToString(), DefaultFolder, OutFolder)) return false;

		OutFolder = FPaths::ConvertRelativePathToFull(OutFolder);
		FPaths::NormalizeDirectoryName(OutFolder);
		return !OutFolder.IsEmpty();
	}

	void OpenSettings(const FName Container, const FName Section)
	{
		if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>("Settings"))
		{
			SettingsModule->ShowViewer(Container, TEXT("Joint"), Section);
		}
	}
}

FText FJointFileLinkUI::GetRootStateText(const EJointFileRootState State)
{
	switch (State)
	{
	case EJointFileRootState::Missing: return LOCTEXT("RootMissing", "Root missing");
	case EJointFileRootState::Unknown: return LOCTEXT("RootUnknown", "Unknown root");
	case EJointFileRootState::FolderMissing: return LOCTEXT("RootFolderMissing", "Root folder missing");
	default: return FText();
	}
}

TArray<FString> FJointFileLinkUI::GetLinkedPathsUnder(const FString& Root)
{
	const FString Canonical = FJointFileRoots::GetRoot(Root).Name;

	TArray<FString> StoredPaths;
	for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString()))
	{
		FString LinkRoot;
		FString Rest;
		if (!FJointFileRoots::SplitStoredPath(Linked.StoredFile, LinkRoot, Rest)) continue;
		if (FJointFileRoots::GetRoot(LinkRoot).Name.Equals(Canonical, ESearchCase::IgnoreCase)) StoredPaths.Add(Linked.StoredFile);
	}
	return StoredPaths;
}

bool FJointFileLinkUI::FixRoot(const FString& Root)
{
	using namespace JointFileRootUIHelpers;

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);

	if (IsPluginRoot(Info.Name))
	{
		FJointEdUtils::FireNotification(LOCTEXT("FixRootTitle", "Joint File Roots"),
			FText::Format(LOCTEXT("PluginRootDisabled", "The links under {0} need the plugin {1}. Enable it in Edit > Plugins."), Braced(Info.Name), FText::FromString(Info.Name.Mid(FJointFileRoots::PluginPrefix.Len()))),
			EJointMDAdmonitionType::Warning);
		return false;
	}

	if (Info.State == EJointFileRootState::Unknown)
	{
		FString Folder;
		if (!PickFolder(FText::Format(LOCTEXT("DeclarePickTitle", "Where is the folder of the root {0}?"), Braced(Root)), FPaths::ProjectDir(), nullptr, Folder)) return false;
		return DeclareRoot(Root, Folder);
	}

	return SetRootFolder(Info.Name);
}

bool FJointFileLinkUI::SetRootFolder(const FString& Root, const TSharedPtr<SWidget>& ParentWidget)
{
	using namespace JointFileRootUIHelpers;

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);
	const FText Title = FText::Format(LOCTEXT("SetFolderTitle", "Folder of the Root {0}"), Braced(Info.Name));

	FString Picked;
	if (!PickFolder(Title, Info.Folder.IsEmpty() ? FPaths::ProjectDir() : Info.Folder, ParentWidget, Picked)) return false;

	//The linked files tell whether the folder is the right one.
	const TArray<FString> StoredPaths = GetLinkedPathsUnder(Info.Name);
	FString Folder = Picked;

	if (StoredPaths.Num() > 0 && CountFilesIn(Picked, StoredPaths) == 0)
	{
		int32 MatchCount = 0;
		const FString Match = FindMatchingFolder(Picked, StoredPaths, MatchCount);

		if (!Match.IsEmpty())
		{
			const FText Question = FText::Format(
				LOCTEXT("SetFolderMatch", "None of the {0} files linked under {1} are in\n[{2}].\n\n[{3}] holds {4} of them. Use that folder instead?\n\nYes: use [{3}]\nNo: use [{2}] anyway"),
				FText::AsNumber(StoredPaths.Num()), Braced(Info.Name), FText::FromString(Picked), FText::FromString(Match), FText::AsNumber(MatchCount));

			switch (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNoCancel, Question, Title))
			{
			case EAppReturnType::Yes: Folder = Match; break;
			case EAppReturnType::No: break;
			default: return false;
			}
		}
		else
		{
			const FText Question = FText::Format(
				LOCTEXT("SetFolderNoMatch", "None of the {0} files linked under {1} are in\n[{2}], nor next to it.\n\nUse it anyway?"),
				FText::AsNumber(StoredPaths.Num()), Braced(Info.Name), FText::FromString(Picked));

			if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return false;
		}
	}

	FString Error;
	if (!FJointFileRoots::SetFolder(Info.Name, Folder, Error))
	{
		FJointEdUtils::FireNotification(Title, FText::FromString(Error), EJointMDAdmonitionType::Error);
		return false;
	}

	const FJointFileRootInfo Updated = FJointFileRoots::GetRoot(Info.Name);
	const int32 Found = CountFilesIn(Updated.Folder, StoredPaths);

	FText Message = FText::Format(LOCTEXT("SetFolderDone", "{0} is [{1}] on this machine. {2} of {3} linked files are there."),
		Braced(Info.Name), FText::FromString(Updated.Folder), FText::AsNumber(Found), FText::AsNumber(StoredPaths.Num()));

	if (Updated.FolderSource != TEXT("editor preferences"))
	{
		Message = FText::Format(LOCTEXT("SetFolderOverridden", "{0}\nThe folder in use still comes from the {1}, which comes before the editor preferences."), Message, FText::FromString(Updated.FolderSource));
	}

	FJointEdUtils::FireNotification(Title, Message, Found == StoredPaths.Num() ? EJointMDAdmonitionType::Info : EJointMDAdmonitionType::Warning);
	return true;
}

bool FJointFileLinkUI::DeclareRoot(const FString& Name, const FString& Folder, const bool bAskDefaultFolder)
{
	using namespace JointFileRootUIHelpers;

	const FText Title = FText::Format(LOCTEXT("DeclareTitle", "Declare the Root {0}"), Braced(Name));

	FJointFileRootDeclaration Declaration;
	if (const FJointFileRootDeclaration* Existing = GetDefault<UJointFileRootSettings>()->Roots.FindByPredicate([&Name](const FJointFileRootDeclaration& Root) { return Root.Name.ToString().Equals(Name, ESearchCase::IgnoreCase); }))
	{
		Declaration = *Existing;
	}
	Declaration.Name = FName(*Name);

	//The same place relative to the project works in every checkout of the same layout (a sibling repository): then nobody has to set it.
	const FString Relative = FJointFileRoots::MakeProjectRelativeFolder(Folder);
	if (bAskDefaultFolder && !Relative.IsEmpty() && Declaration.DefaultFolder.IsEmpty())
	{
		const FText Question = FText::Format(
			LOCTEXT("DeclareDefaultFolder", "Is the folder at the same place next to the project on every machine?\n\n[{0}]\n\nYes: every machine uses it without setting anything.\nNo: each machine sets its own folder."),
			FText::FromString(Relative));

		const EAppReturnType::Type Answer = JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNoCancel, Question, Title);
		if (Answer == EAppReturnType::Cancel) return false;
		if (Answer == EAppReturnType::Yes) Declaration.DefaultFolder = Relative;
	}

	FString Error;
	if (!FJointFileRoots::DeclareRoot(Declaration, Error))
	{
		FJointEdUtils::FireNotification(Title, FText::FromString(Error), EJointMDAdmonitionType::Error);
		return false;
	}

	//This machine's folder, unless the default already points there.
	if (Declaration.DefaultFolder.IsEmpty() || !FPaths::IsSamePath(FJointFileRoots::GetRoot(Name).Folder, Folder))
	{
		if (!FJointFileRoots::SetFolder(Name, Folder, Error))
		{
			FJointEdUtils::FireNotification(Title, FText::FromString(Error), EJointMDAdmonitionType::Error);
			return false;
		}
	}

	FJointEdUtils::FireNotification(Title,
		FText::Format(LOCTEXT("DeclareDone", "{0} is declared in Config/DefaultJointEditorSettings.ini: commit it, so your team's links can use the root.{1}"),
			Braced(Name),
			Declaration.DefaultFolder.IsEmpty() ? LOCTEXT("DeclareDoneEach", " Each machine sets its folder (Editor Preferences > Joint > Joint File Roots).") : FText::GetEmpty()),
		EJointMDAdmonitionType::Info, 8.f);
	return true;
}

bool FJointFileLinkUI::RemoveRoot(const FString& Root)
{
	using namespace JointFileRootUIHelpers;

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);
	const FText Title = FText::Format(LOCTEXT("RemoveTitle", "Remove the Root {0}"), Braced(Info.Name));
	const int32 LinkCount = GetLinkedPathsUnder(Info.Name).Num();

	const FText Question = LinkCount == 0
		? FText::Format(LOCTEXT("RemoveQuestionNoLinks", "Remove the root {0}?\n\nIt is removed from the project settings (commit Config/DefaultJointEditorSettings.ini), and its folder on this machine is cleared. No link uses it."), Braced(Info.Name))
		: FText::Format(LOCTEXT("RemoveQuestion", "Remove the root {0}?\n\nIt is removed from the project settings (commit Config/DefaultJointEditorSettings.ini), and its folder on this machine is cleared.\n\n{1} linked file(s) are under it. Their Joint managers stay linked, but the files can't be found until the root is declared again or redirected to another root (File Roots > Missing Roots)."),
			Braced(Info.Name), FText::AsNumber(LinkCount));

	if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return false;

	FString Error;
	if (!FJointFileRoots::RemoveRoot(Info.Name, Error))
	{
		FJointEdUtils::FireNotification(Title, FText::FromString(Error), EJointMDAdmonitionType::Error);
		return false;
	}

	FJointEdUtils::FireNotification(Title, FText::Format(LOCTEXT("RemoveDone", "{0} is removed. Commit Config/DefaultJointEditorSettings.ini."), Braced(Info.Name)), EJointMDAdmonitionType::Info);
	return true;
}

bool FJointFileLinkUI::RedirectRoot(const FString& From, const FString& To)
{
	using namespace JointFileRootUIHelpers;

	const FJointFileRootInfo Target = FJointFileRoots::GetRoot(To);
	const FText Title = FText::Format(LOCTEXT("RedirectTitle", "Redirect {0} to {1}"), Braced(From), Braced(Target.Name));

	//Whether the linked files are where the redirect sends them.
	const TArray<FString> StoredPaths = GetLinkedPathsUnder(From);
	const bool bTargetResolved = Target.State == EJointFileRootState::Ok;
	const int32 Found = bTargetResolved ? CountFilesIn(Target.Folder, StoredPaths) : 0;

	const FText Where = bTargetResolved
		? FText::Format(LOCTEXT("RedirectWhere", "On this machine they resolve under [{0}]: {1} of the {2} linked files are there."), FText::FromString(Target.Folder), FText::AsNumber(Found), FText::AsNumber(StoredPaths.Num()))
		: FText::Format(LOCTEXT("RedirectWhereMissing", "{0} has no folder on this machine yet, so the files can't be checked."), Braced(Target.Name));

	const FText Question = FText::Format(
		LOCTEXT("RedirectQuestion", "Redirect the links under {0} to the root {1}?\n\n{2}\n\n{0} is added to the aliases of {1} in the project settings (commit Config/DefaultJointEditorSettings.ini). The Joint managers don't change: their links keep {0}/..."),
		Braced(From), Braced(Target.Name), Where);

	if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return false;

	FString Error;
	if (!FJointFileRoots::AddAlias(Target.Name, From, Error))
	{
		FJointEdUtils::FireNotification(Title, FText::FromString(Error), EJointMDAdmonitionType::Error);
		return false;
	}

	FJointEdUtils::FireNotification(Title,
		FText::Format(LOCTEXT("RedirectDone", "{0} resolves under {1} now. Commit Config/DefaultJointEditorSettings.ini."), Braced(From), Braced(Target.Name)),
		!bTargetResolved || Found == StoredPaths.Num() ? EJointMDAdmonitionType::Info : EJointMDAdmonitionType::Warning);
	return true;
}

void FJointFileLinkUI::NotifyMissingRoots()
{
	if (!GetDefault<UJointFileRootUserSettings>()->bNotifyMissingRoots) return;

	//From the asset registry tags: nothing is loaded.
	TMap<FString, int32> Counts;
	for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString()))
	{
		if (Linked.RootState == EJointFileRootState::Ok) continue;
		Counts.FindOrAdd(FJointFileRoots::GetRoot(Linked.Root).Name)++;
	}
	if (Counts.Num() == 0) return;

	TArray<FString> Lines;
	FString FixableRoot;
	int32 FixableCount = 0;
	for (const TPair<FString, int32>& Pair : Counts)
	{
		const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Pair.Key);
		FString Line = FString::Printf(TEXT("{%s}: %s, used by %d Joint manager(s)."), *Info.Name, *GetRootStateText(Info.State).ToString(), Pair.Value);
		if (!Info.Description.IsEmpty()) Line += TEXT(" ") + Info.Description.ToString();
		Lines.Add(Line);

		if (!JointFileRootUIHelpers::IsPluginRoot(Info.Name))
		{
			FixableRoot = Info.Name;
			++FixableCount;
		}
	}

	FNotificationInfo Info(Counts.Num() == 1
		? LOCTEXT("MissingRootsTitleOne", "A Joint file root can't be used on this machine")
		: FText::Format(LOCTEXT("MissingRootsTitle", "{0} Joint file roots can't be used on this machine"), FText::AsNumber(Counts.Num())));
	Info.SubText = FText::FromString(FString::Join(Lines, TEXT("\n")) + TEXT("\nTheir files are neither read nor written until the root has a folder."));
	Info.bFireAndForget = false;
	Info.bUseLargeFont = false;
	Info.WidthOverride = 520.f;

	TSharedPtr<TWeakPtr<SNotificationItem>> Item = MakeShared<TWeakPtr<SNotificationItem>>();
	auto Close = [Item]()
	{
		if (const TSharedPtr<SNotificationItem> Pinned = Item->Pin())
		{
			Pinned->SetCompletionState(SNotificationItem::CS_None);
			Pinned->ExpireAndFadeout();
		}
	};

	if (FixableCount == 1)
	{
		Info.ButtonDetails.Add(FNotificationButtonInfo(LOCTEXT("MissingRootsSetFolder", "Set Folder..."), FText(),
			FSimpleDelegate::CreateLambda([Close, FixableRoot]() { Close(); FixRoot(FixableRoot); }), SNotificationItem::CS_None));
	}
	Info.ButtonDetails.Add(FNotificationButtonInfo(LOCTEXT("MissingRootsOpen", "File Roots..."), FText(),
		FSimpleDelegate::CreateLambda([Close]() { Close(); OpenRootsPanel(); }), SNotificationItem::CS_None));
	Info.ButtonDetails.Add(FNotificationButtonInfo(LOCTEXT("MissingRootsMute", "Don't Show Again"), LOCTEXT("MissingRootsMuteTooltip", "Turn it back on in Editor Preferences > Joint > Joint File Roots."),
		FSimpleDelegate::CreateLambda([Close]()
		{
			UJointFileRootUserSettings* Settings = GetMutableDefault<UJointFileRootUserSettings>();
			Settings->bNotifyMissingRoots = false;
			Settings->SaveConfig();
			Close();
		}), SNotificationItem::CS_None));
	Info.ButtonDetails.Add(FNotificationButtonInfo(LOCTEXT("MissingRootsDismiss", "Dismiss"), FText(), FSimpleDelegate::CreateLambda([Close]() { Close(); }), SNotificationItem::CS_None));

	*Item = FSlateNotificationManager::Get().AddNotification(Info);
	if (const TSharedPtr<SNotificationItem> Pinned = Item->Pin()) Pinned->SetCompletionState(SNotificationItem::CS_None);
}

namespace JointFileRootUIHelpers
{
	TSharedRef<SWidget> MakeIconButton(const FSlateBrush* Icon, const FText& ToolTip, FOnClicked OnClicked)
	{
		return SNew(SJointOutlineButton)
			.NormalColor(FLinearColor::Transparent)
			.HoverColor(FLinearColor(0.06f, 0.06f, 0.1f, 1))
			.OutlineNormalColor(FLinearColor::Transparent)
			.ContentPadding(FJointEditorStyle::Margin_Tiny)
			.ToolTipText(ToolTip)
			.OnClicked(OnClicked)
			[
				SNew(SImage).Image(Icon).DesiredSizeOverride(FVector2D(16, 16))
			];
	}
}

/** A root of the File Roots tab, with the number of links that use it. */
struct FJointFileRootRow
{
	FJointFileRootInfo Info;
	int32 LinkCount = 0;
	bool bDeclared = false;

	/** The Joint managers that link under the root (short names). */
	TArray<FString> Managers;
};

class SJointFileRootRow : public SMultiColumnTableRow<TSharedPtr<FJointFileRootRow>>
{
public:
	SLATE_BEGIN_ARGS(SJointFileRootRow) {}
		SLATE_ARGUMENT(TSharedPtr<FJointFileRootRow>, Row)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<STableViewBase>& InOwnerTable)
	{
		Row = InArgs._Row;
		SMultiColumnTableRow::Construct(FSuperRowType::FArguments().Padding(FJointEditorStyle::Margin_Tiny), InOwnerTable);
	}

	virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& ColumnName) override
	{
		using namespace JointFileRootUIHelpers;

		const FJointFileRootInfo& Info = Row->Info;
		auto Cell = [](const TSharedRef<SWidget>& CellContent) { return SNew(SBox).VAlign(VAlign_Center).Padding(FJointEditorStyle::Margin_Tiny)[CellContent]; };

		if (ColumnName == "Root")
		{
			FString ToolTip = Info.Description.ToString();
			if (Info.Aliases.Num() > 0) ToolTip += FString::Printf(TEXT("%sAlso: %s"), ToolTip.IsEmpty() ? TEXT("") : TEXT("\n"), *FString::Join(Info.Aliases, TEXT(", ")));
			if (Info.bReadOnly) ToolTip += FString::Printf(TEXT("%sRead only: its files are never written."), ToolTip.IsEmpty() ? TEXT("") : TEXT("\n"));

			return Cell(SNew(STextBlock)
				.Text(FText::FromString(Info.bReadOnly ? Info.Name + TEXT(" (read only)") : Info.Name))
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				.ToolTipText(FText::FromString(ToolTip)));
		}

		if (ColumnName == "Folder")
		{
			return Cell(SNew(STextBlock).Text(Info.Folder.IsEmpty() ? LOCTEXT("NotSet", "(not set)") : FText::FromString(Info.Folder)).ToolTipText(FText::FromString(Info.Folder)));
		}

		if (ColumnName == "From")
		{
			return Cell(SNew(STextBlock).Text(FText::FromString(Info.FolderSource)).ColorAndOpacity(FSlateColor::UseSubduedForeground()));
		}

		if (ColumnName == "Links")
		{
			return Cell(SNew(STextBlock).Text(FText::AsNumber(Row->LinkCount)));
		}

		if (ColumnName == "State")
		{
			const bool bOk = Info.State == EJointFileRootState::Ok;
			return Cell(SNew(STextBlock)
				.Text(bOk ? LOCTEXT("RootOk", "OK") : FJointFileLinkUI::GetRootStateText(Info.State))
				.ColorAndOpacity(bOk ? FLinearColor(0.3f, 0.85f, 0.4f) : FLinearColor(1.f, 0.45f, 0.3f)));
		}

		//Actions: set the folder of a declared root, remove it, open the folder. The built-in roots have neither.
		const TSharedRef<SHorizontalBox> ActionsBox = SNew(SHorizontalBox);
		const FString Name = Info.Name;

		if (Row->bDeclared)
		{
			ActionsBox->AddSlot().AutoWidth().Padding(1, 0)
			[
				JointFileRootUIHelpers::MakeIconButton(GetEditorBrush("Icons.FolderOpen"), LOCTEXT("SetFolderTooltip", "Set Folder...: where the root is on this machine."),
					FOnClicked::CreateLambda([Name]() { FJointFileLinkUI::SetRootFolder(Name); return FReply::Handled(); }))
			];
		}

		if (!Info.Folder.IsEmpty() && Info.State == EJointFileRootState::Ok)
		{
			const FString Folder = Info.Folder;
			ActionsBox->AddSlot().AutoWidth().Padding(1, 0)
			[
				JointFileRootUIHelpers::MakeIconButton(GetEditorBrush("Icons.BrowseContent"), LOCTEXT("ExploreTooltip", "Show the folder."),
					FOnClicked::CreateLambda([Folder]() { FPlatformProcess::ExploreFolder(*Folder); return FReply::Handled(); }))
			];
		}

		if (Row->bDeclared)
		{
			ActionsBox->AddSlot().AutoWidth().Padding(1, 0)
			[
				JointFileRootUIHelpers::MakeIconButton(GetEditorBrush("Icons.Delete"), LOCTEXT("RemoveTooltip", "Remove the root: its declaration in the project settings, and its folder on this machine. The links under it stay."),
					FOnClicked::CreateLambda([Name]() { FJointFileLinkUI::RemoveRoot(Name); return FReply::Handled(); }))
			];
		}

		return ActionsBox;
	}

private:
	TSharedPtr<FJointFileRootRow> Row;
};

/**
 * The File Roots tab: one row per root.
 */
class SJointFileRootsPanel : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointFileRootsPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		using namespace JointFileRootUIHelpers;

		RootsChangedHandle = FJointFileRoots::OnRootsChanged().AddSP(this, &SJointFileRootsPanel::Refresh);

		ChildSlot
		[
			SNew(SBorder)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Image.GraphBackground"))
			.BorderBackgroundColor(FJointEditorStyle::Color_Node_TabBackground)
			.Padding(FJointEditorStyle::Margin_Normal)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("PanelExplanation", "A link stores a root and the path under it, never a folder of one machine. The project declares its roots; each machine sets where they are. Files inside the project and inside plugins need no root."))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
					[
						MakeButton(GetEditorBrush("Icons.Plus"), LOCTEXT("AddRoot", "Add Root..."), LOCTEXT("AddRootTooltip", "Pick a folder outside the project and declare a root for it."),
							FOnClicked::CreateSP(this, &SJointFileRootsPanel::OnAddRoot))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
					[
						MakeButton(GetEditorBrush("Icons.Settings"), LOCTEXT("ProjectSettings", "Project Settings..."), LOCTEXT("ProjectSettingsTooltip", "Edit the declarations: names, descriptions, default folders, aliases, read only."),
							FOnClicked::CreateLambda([]() { OpenSettings(TEXT("Project"), TEXT("JointFileRootSettings")); return FReply::Handled(); }))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
					[
						MakeButton(GetEditorBrush("Icons.Settings"), LOCTEXT("EditorPreferences", "Editor Preferences..."), LOCTEXT("EditorPreferencesTooltip", "Edit the folders of this machine."),
							FOnClicked::CreateLambda([]() { OpenSettings(TEXT("Editor"), TEXT("JointFileRootUserSettings")); return FReply::Handled(); }))
					]
					+ SHorizontalBox::Slot().FillWidth(1)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeButton(GetEditorBrush("Icons.Refresh"), LOCTEXT("RefreshRoots", "Refresh"), LOCTEXT("RefreshRootsTooltip", "Read the roots and the links again."),
							FOnClicked::CreateLambda([this]() { Refresh(); return FReply::Handled(); }))
					]
				]
				+ SVerticalBox::Slot()
				.FillHeight(1)
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					SAssignNew(ListView, SListView<TSharedPtr<FJointFileRootRow>>)
					.ListItemsSource(&Rows)
					.SelectionMode(ESelectionMode::None)
					.OnGenerateRow(this, &SJointFileRootsPanel::OnGenerateRow)
					.HeaderRow
					(
						SNew(SHeaderRow)
						+ SHeaderRow::Column("Root").DefaultLabel(LOCTEXT("RootColumn", "Root")).FillWidth(0.18f)
						+ SHeaderRow::Column("Folder").DefaultLabel(LOCTEXT("FolderColumn", "Folder on This Machine")).FillWidth(0.42f)
						+ SHeaderRow::Column("From").DefaultLabel(LOCTEXT("FromColumn", "From")).FillWidth(0.14f)
						+ SHeaderRow::Column("Links").DefaultLabel(LOCTEXT("LinksColumn", "Links")).FixedWidth(50)
						+ SHeaderRow::Column("State").DefaultLabel(LOCTEXT("StateColumn", "State")).FillWidth(0.14f)
						+ SHeaderRow::Column("Actions").DefaultLabel(LOCTEXT("ActionsColumn", "")).FixedWidth(90)
					)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					//The roots that links of the project use, but that are not declared: redirect them to a root, or declare them.
					SNew(SBorder)
					.Visibility_Lambda([this]() { return MissingRoots.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
					.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
					.BorderBackgroundColor(FLinearColor(0.035f, 0.02f, 0.015f))
					.Padding(FJointEditorStyle::Margin_Normal)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(STextBlock)
							.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h3")
							.Text_Lambda([this]() { return FText::Format(LOCTEXT("MissingRootsHeader", "Missing Roots ({0})"), FText::AsNumber(MissingRoots.Num())); })
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(0, 4)
						[
							SNew(STextBlock)
							.Text(LOCTEXT("MissingRootsExplanation", "Roots that Joint managers of the project link into, but that the project doesn't declare: their files can't be found on other machines (or on this one). Redirect a root to a declared one when the files are there under another name, or declare it as a new root."))
							.ColorAndOpacity(FSlateColor::UseSubduedForeground())
							.AutoWrapText(true)
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(SBox)
							.MaxDesiredHeight(240)
							[
								SNew(SScrollBox)
								+ SScrollBox::Slot()
								[
									SAssignNew(MissingBox, SVerticalBox)
								]
							]
						]
					]
				]
			]
		];

		Refresh();
	}

	virtual ~SJointFileRootsPanel() override
	{
		FJointFileRoots::OnRootsChanged().Remove(RootsChangedHandle);
	}

private:

	static TSharedRef<SWidget> MakeButton(const FSlateBrush* Icon, const FText& Label, const FText& ToolTip, FOnClicked OnClicked)
	{
		return SNew(SJointOutlineButton)
			.ContentPadding(FJointEditorStyle::Margin_Normal)
			.ToolTipText(ToolTip)
			.OnClicked(OnClicked)
			[
				SNew(SHorizontalBox)
				.Visibility(EVisibility::HitTestInvisible)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FJointEditorStyle::Margin_Tiny)
				[
					SNew(SImage).Image(Icon).DesiredSizeOverride(FVector2D(16, 16))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FJointEditorStyle::Margin_Tiny)
				[
					SNew(STextBlock).Text(Label).TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				]
			];
	}

	void Refresh()
	{
		using namespace JointFileRootUIHelpers;

		TArray<FString> StoredPaths;
		TMap<FString, int32> Counts;
		TMap<FString, TArray<FString>> Managers;
		for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString()))
		{
			StoredPaths.Add(Linked.StoredFile);
			const FString Key = FJointFileRoots::GetRoot(Linked.Root.IsEmpty() ? FJointFileRoots::ProjectRoot : Linked.Root).Name.ToLower();
			Counts.FindOrAdd(Key)++;
			Managers.FindOrAdd(Key).Add(FPackageName::GetShortName(Linked.Asset));
		}

		const UJointFileRootSettings* Settings = GetDefault<UJointFileRootSettings>();

		Rows.Reset();
		MissingRoots.Reset();
		for (const FJointFileRootInfo& Info : FJointFileRoots::GetRoots(StoredPaths))
		{
			const bool bDeclared = Settings->Roots.ContainsByPredicate([&Info](const FJointFileRootDeclaration& Root) { return Root.Name.ToString().Equals(Info.Name, ESearchCase::IgnoreCase); });
			const bool bBuiltIn = Info.Name.Equals(FJointFileRoots::ProjectRoot, ESearchCase::IgnoreCase) || (IsPluginRoot(Info.Name) && Info.State != EJointFileRootState::Unknown);

			const TSharedPtr<FJointFileRootRow> Row = MakeShared<FJointFileRootRow>();
			Row->Info = Info;
			Row->LinkCount = Counts.FindRef(Info.Name.ToLower());
			Row->Managers = Managers.FindRef(Info.Name.ToLower());
			Row->bDeclared = bDeclared;

			//A root that links use and the project doesn't declare (a folder of this machine only, or none, or a disabled plugin).
			if (bDeclared || bBuiltIn) Rows.Add(Row);
			else MissingRoots.Add(Row);
		}

		//The roots a missing root can be redirected to.
		DeclaredRoots.Reset();
		for (const FJointFileRootDeclaration& Declaration : Settings->Roots)
		{
			if (!Declaration.Name.IsNone()) DeclaredRoots.Add(MakeShared<FString>(Declaration.Name.ToString()));
		}

		RebuildMissingRoots();
		if (ListView.IsValid()) ListView->RequestListRefresh();
	}

	void RebuildMissingRoots()
	{
		using namespace JointFileRootUIHelpers;

		if (!MissingBox.IsValid()) return;
		MissingBox->ClearChildren();

		for (const TSharedPtr<FJointFileRootRow>& Missing : MissingRoots)
		{
			const FString Name = Missing->Info.Name;
			const bool bPlugin = IsPluginRoot(Name);

			FString ManagersToolTip = FString::Join(Missing->Managers, TEXT("\n"));
			if (Missing->Managers.Num() > 20) ManagersToolTip = FString::Join(TArray<FString>(Missing->Managers.GetData(), 20), TEXT("\n")) + FString::Printf(TEXT("\n... and %d more"), Missing->Managers.Num() - 20);

			//Why it is missing: no folder anywhere, or only this machine's folder that the team doesn't have.
			const FText State = bPlugin
				? FText::Format(LOCTEXT("MissingPluginState", "The plugin {0} is not enabled"), FText::FromString(Name.Mid(FJointFileRoots::PluginPrefix.Len())))
				: Missing->Info.State == EJointFileRootState::Unknown
					? LOCTEXT("MissingUnknownState", "Not declared, no folder")
					: FText::Format(LOCTEXT("MissingLocalState", "Not declared; folder only on this machine (from the {0})"), FText::FromString(Missing->Info.FolderSource));

			const TSharedPtr<TSharedPtr<FString>> Target = MakeShared<TSharedPtr<FString>>(DeclaredRoots.Num() > 0 ? DeclaredRoots[0] : nullptr);

			const TSharedRef<SHorizontalBox> Line = SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 8, 0)
				[
					SNew(SBorder)
					.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
					.BorderBackgroundColor(FLinearColor(0.3f, 0.08f, 0.05f))
					.Padding(FMargin(6, 1))
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("{") + Name + TEXT("}"))).TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Black.h5")
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 8, 0)
				[
					SNew(STextBlock)
					.Text(FText::Format(LOCTEXT("MissingLinks", "{0} Joint manager(s)"), FText::AsNumber(Missing->LinkCount)))
					.ToolTipText(FText::FromString(ManagersToolTip))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(State).ColorAndOpacity(FLinearColor(1.f, 0.6f, 0.3f)).AutoWrapText(true)
				];

			if (bPlugin)
			{
				MissingBox->AddSlot().AutoHeight().Padding(0, 2)[Line];
				continue;
			}

			//Redirect to a declared root: the name becomes its alias.
			if (DeclaredRoots.Num() > 0)
			{
				Line->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(8, 0, 4, 0)
				[
					SNew(SComboBox<TSharedPtr<FString>>)
					.OptionsSource(&DeclaredRoots)
					.InitiallySelectedItem(*Target)
					.ToolTipText(LOCTEXT("RedirectTargetTooltip", "The declared root to redirect to."))
					.OnGenerateWidget_Lambda([](const TSharedPtr<FString>& Item) { return SNew(STextBlock).Text(FText::FromString(TEXT("{") + *Item + TEXT("}"))); })
					.OnSelectionChanged_Lambda([Target](const TSharedPtr<FString>& Item, ESelectInfo::Type) { if (Item.IsValid()) *Target = Item; })
					[
						SNew(STextBlock).Text_Lambda([Target]() { return Target->IsValid() ? FText::FromString(TEXT("{") + **Target + TEXT("}")) : FText(); })
					]
				];

				Line->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 4, 0)
				[
					MakeButton(GetEditorBrush("Icons.ArrowRight"), LOCTEXT("Redirect", "Redirect"),
						LOCTEXT("RedirectTooltip", "Resolve the links under this root under the chosen declared root: the name becomes its alias. The Joint managers don't change."),
						FOnClicked::CreateLambda([Name, Target]()
						{
							if (Target->IsValid()) FJointFileLinkUI::RedirectRoot(Name, **Target);
							return FReply::Handled();
						}))
				];
			}

			//Declare it: with this machine's folder when it has one, else a folder picked now.
			const FString LocalFolder = Missing->Info.Folder;
			Line->AddSlot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				MakeButton(GetEditorBrush("Icons.Plus"), LOCTEXT("NewRoot", "New Root..."),
					LocalFolder.IsEmpty()
						? LOCTEXT("NewRootPickTooltip", "Declare a root of this name in the project settings, with a folder you pick.")
						: FText::Format(LOCTEXT("NewRootLocalTooltip", "Declare a root of this name in the project settings, with this machine's folder [{0}]."), FText::FromString(LocalFolder)),
					FOnClicked::CreateLambda([Name, LocalFolder]()
					{
						if (LocalFolder.IsEmpty()) FJointFileLinkUI::FixRoot(Name);
						else FJointFileLinkUI::DeclareRoot(Name, LocalFolder);
						return FReply::Handled();
					}))
			];

			MissingBox->AddSlot().AutoHeight().Padding(0, 2)[Line];
		}
	}

	FReply OnAddRoot()
	{
		FString Folder;
		if (!JointFileRootUIHelpers::PickFolder(LOCTEXT("AddRootPick", "Folder of the new root"), FPaths::ProjectDir(), SharedThis(this), Folder)) return FReply::Handled();

		FJointFileLinkUI::DeclareRoot(FJointFileRoots::SuggestRootName(Folder), Folder);
		return FReply::Handled();
	}

	TSharedRef<ITableRow> OnGenerateRow(TSharedPtr<FJointFileRootRow> Row, const TSharedRef<STableViewBase>& OwnerTable)
	{
		return SNew(SJointFileRootRow, OwnerTable).Row(Row);
	}

private:

	TArray<TSharedPtr<FJointFileRootRow>> Rows;
	TSharedPtr<SListView<TSharedPtr<FJointFileRootRow>>> ListView;

	//The roots that links use and the project doesn't declare, and the declared roots they can be redirected to.
	TArray<TSharedPtr<FJointFileRootRow>> MissingRoots;
	TArray<TSharedPtr<FString>> DeclaredRoots;
	TSharedPtr<SVerticalBox> MissingBox;
	FDelegateHandle RootsChangedHandle;
};

void FJointFileLinkUI::OpenRootsPanel()
{
	if (FJointEditorModule* Module = FModuleManager::GetModulePtr<FJointEditorModule>("JointEditor"))
	{
		if (Module->JointManagementTabHandler.IsValid()) Module->JointManagementTabHandler->InvokeSubTab(FJointManagementTab_FileRoots::TabId);
	}
}

void FJointFileLinkUI::OpenFileLinksTab()
{
	if (FJointEditorModule* Module = FModuleManager::GetModulePtr<FJointEditorModule>("JointEditor"))
	{
		if (Module->JointManagementTabHandler.IsValid()) Module->JointManagementTabHandler->InvokeSubTab(TEXT("TAB_JointFileLinks"));
	}
}

const FName FJointManagementTab_FileRoots::TabId("TAB_JointFileRoots");

TSharedRef<IJointManagementSubTab> FJointManagementTab_FileRoots::MakeInstance()
{
	return MakeShareable(new FJointManagementTab_FileRoots);
}

void FJointManagementTab_FileRoots::RegisterTabSpawner(const TSharedPtr<FTabManager>& TabManager)
{
	//The same group as File Links.
	TSharedPtr<FWorkspaceItem> JointEditorGroup = GetParentTabHandler().Pin()->GetActiveGroupFor("JointEditor");

	if (!JointEditorGroup)
	{
		JointEditorGroup = TabManager->AddLocalWorkspaceMenuCategory(LOCTEXT("JointEditorGroupName", "Joint Editor"));
		GetParentTabHandler().Pin()->AddActiveGroup("JointEditor", JointEditorGroup);
	}

	TabManager->RegisterTabSpawner(TabId, FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&)
		{
			return SNew(SDockTab)
				.TabRole(ETabRole::PanelTab)
				.Label(LOCTEXT("RootsTabTitle", "File Roots"))
				[
					SNew(SJointFileRootsPanel)
				];
		}))
		.SetDisplayName(LOCTEXT("RootsTabTitle", "File Roots"))
		.SetTooltipText(LOCTEXT("RootsTabTooltip", "The folders outside the project that file links point into, and where they are on this machine."))
		.SetGroup(JointEditorGroup.ToSharedRef())
		.SetIcon(FSlateIcon(FJointEditorStyle::GetUEEditorSlateStyleSetName(), "Icons.FolderOpen"));
}

const FName FJointManagementTab_FileRoots::GetTabId()
{
	return TabId;
}

#undef LOCTEXT_NAMESPACE
