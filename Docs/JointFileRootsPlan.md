# Joint file roots: links to files outside the project

Status: phase 1 implemented (2026-12-08): resolving and storing, settings, `-JointRoot` and `JOINT_ROOT_<NAME>`, `RootMissing`, the scripting functions and the report fields. Phase 2 implemented (2026-12-08): the File Roots tab of the Joint Management window, the missing-roots notification, Set Folder with its check of the linked files, the link dialog's "Stored as" line and Add Root, Remove and the Missing Roots section (roots that links use and the project doesn't declare: Redirect to a declared root as an alias, or New Root), the File Links tab's root tags, root state, root filter and File Roots button, and the sync subsystem's refresh on root changes. Phases 3-4 are not started. Follows [Joint file links](JointFileLinkPlan.md) (2.14.0).

Joint 2.14.0 stores a link as a path relative to the project, and refuses files outside the project. That is the right default: the link works in every checkout and has nothing machine-specific in it. But some files belong outside the project:

- a writers' folder on a shared drive or NAS,
- a sibling repository (a dialogue or quest repository next to the game repository),
- large source data that nobody wants in the game repository,
- files that ship with a plugin, wherever the plugin is installed.

This plan adds **named roots**. A link stores a root name and a path under it, `{Dialogue}/Act1/Intro.joint.json`. The project declares which roots exist; each machine says where they are. The asset never holds a machine-specific path.

## Contents

1. [Goals and non-goals](#1-goals-and-non-goals)
2. [What people do with it](#2-what-people-do-with-it)
3. [The model](#3-the-model)
4. [Resolving a path](#4-resolving-a-path)
5. [Editor experience](#5-editor-experience)
6. [Headless use](#6-headless-use)
7. [Local links](#7-local-links)
8. [Compatibility](#8-compatibility)
9. [Changes in the code](#9-changes-in-the-code)
10. [Phases](#10-phases)
11. [Tests](#11-tests)
12. [Risks](#12-risks)
13. [Open decisions](#13-open-decisions)

## 1. Goals and non-goals

Goals:

- Link files outside the project without putting machine-specific paths in assets.
- **Nothing changes for a project that doesn't use roots.** No new step, no new setting to read, no change in any asset.
- A missing root is visible and fixed in one place, for every link that uses it. Never a silent break, never one warning per asset.
- The editor picks the root. People pick files, not root names.
- Every entry point (editor, Python, Blueprint, C++, commandlet, PowerShell) resolves paths the same way.
- 2.14.0 assets load and keep working without being saved again.

Non-goals:

- Following files moved outside the editor (a separate plan: relinking by content, rename detection).
- Links to URLs or files in source control that are not checked out.
- Changing the `joint-text` format.

## 2. What people do with it

Each scenario is a requirement. Section 5 must make each one short.

| # | Who | What they do | What they should see |
|---|---|---|---|
| S1 | A solo developer, files in the project | Link a file as in 2.14.0 | Nothing new. The link is stored exactly as in 2.14.0. |
| S2 | A lead sets up a shared dialogue folder | Picks a file in `D:\Dialogue` in the link dialog | The dialog says the file is outside the project, and offers **Add a root for this folder**, with a name proposed from the folder (`Dialogue`). One click, then the link is made. |
| S3 | A teammate clones the project | Opens the editor | One notification: "1 root used by 14 Joint managers has no folder on this machine." **Set Folder...** opens a folder picker. After that, the 14 links work. No asset is touched. |
| S4 | A build server | Runs the commandlet | Passes `-JointRoot=Dialogue=E:\ci\dialogue`, or sets `JOINT_ROOT_DIALOGUE`. A missing root is an `Environment` error that names the root and how to set it. |
| S5 | A plugin author | Keeps linked files inside the plugin | Links are stored under `{Plugin:MyPlugin}`, and keep working wherever the plugin is installed (project, engine, marketplace). |
| S6 | Someone tries a file once | Links a file in `Downloads` | Offered **Link on this machine only**. The asset is not changed, nobody else sees the link (section 7). |
| S7 | The shared folder moves | The lead changes the root's folder | Every link of the root follows. No asset is saved. |
| S8 | A root is renamed | The lead renames `Dialogue` to `Story` | The old name keeps working as an alias. Assets can be rewritten later, in one batch, if wanted. |

## 3. The model

### 3.1 Roots

A root has a name and a folder. Three kinds:

| Kind | Name | Folder | Declared by |
|---|---|---|---|
| Built-in | `Project` | The project directory | Joint |
| Plugin | `Plugin:<Name>` | The base directory of the plugin | Joint, for every enabled plugin |
| Project root | Any other name | Per machine, with a project default | The project settings (shared) |

Names are case-insensitive, made of letters, digits and `_`. `Project` and `Plugin:` are reserved.

### 3.2 Declaring roots (shared, in source control)

`UJointFileRootSettings` (`config=JointEditorSettings, defaultconfig`, next to `UJointEditorSettings`), in **Project Settings > Plugins > Joint File Roots**:

```cpp
USTRUCT()
struct FJointFileRootDeclaration
{
	FName Name;                    // "Dialogue"
	FText Description;             // "Writers' shared folder. Ask the narrative lead for access."
	FString DefaultFolder;         // optional; relative to the project (ex, ../Dialogue) or absolute
	TArray<FName> Aliases;         // old names that still resolve to this root
	bool bReadOnly = false;        // links under this root are read only
};

UPROPERTY(Config, EditAnywhere) TArray<FJointFileRootDeclaration> Roots;
```

- The declaration is what a teammate needs when the root is missing: its name, what it is, who to ask. The description is shown in the missing-root notification and dialog.
- `DefaultFolder` covers the common team layout where the folder sits at the same place relative to the project in every checkout (a sibling repository: `../Dialogue`). Then nobody has to set anything.
- `bReadOnly` makes every link under the root read only: for a writers' folder that the engine must never write, or a folder of generated files.

### 3.3 Where each machine's folders are (not in source control)

`UJointFileRootUserSettings` (`config=EditorPerProjectUserSettings`), in **Editor Preferences > Plugins > Joint File Roots**:

```cpp
UPROPERTY(Config, EditAnywhere) TMap<FName, FDirectoryPath> Folders;   // root name -> folder on this machine
```

### 3.4 The link

`FJointFileLink::File` keeps its type (`FString`). Its value is:

- `Act1/Intro.joint.json`: under `{Project}`, **unchanged from 2.14.0**. Links under the project are always written this way, never as `{Project}/...`, so no 2.14.0 asset gets a diff.
- `{Dialogue}/Act1/Intro.joint.json`: under a project root.
- `{Plugin:MyPlugin}/Scripts/Intro.joint.json`: under a plugin.

The asset registry tag `JointFileLink` (`file|format`) carries the same string, so lists, thumbnails and conflict checks still don't load assets.

## 4. Resolving a path

One function turns a stored path into a file, and one turns a file into a stored path. Everything else calls them.

```cpp
struct FJointFileRoots
{
	// "{Dialogue}/a.joint.json" -> "D:/Dialogue/a.joint.json"
	static FJointResolvedPath Resolve(const FString& StoredPath);

	// "D:/Dialogue/a.joint.json" -> "{Dialogue}/a.joint.json"; fails outside every root
	static bool MakeStoredPath(const FString& File, FString& OutStoredPath, FName& OutRoot);

	static TArray<FJointFileRootInfo> GetRoots();   // every root, its folder, where it came from, whether it exists
};

struct FJointResolvedPath
{
	FString File;             // absolute, normalized; empty when the root is missing
	FName Root;               // NAME_None for {Project}
	EJointRootState State;    // Ok, RootMissing (no folder), FolderMissing (folder set, not on disk), UnknownRoot (not declared)
	FString FolderSource;     // "command line", "environment", "editor preferences", "project default"
};
```

### 4.1 Where a root's folder comes from

First match wins:

1. Command line: `-JointRoot=Dialogue=E:\ci\dialogue` (repeatable).
2. Environment variable: `JOINT_ROOT_DIALOGUE`.
3. Editor preferences of this machine (3.3).
4. The project default (`DefaultFolder`, 3.2).

The editor shows which one is used (`FolderSource`), so "why does it point there?" has an answer.

### 4.2 Choosing a root for a file

`MakeStoredPath` picks the root whose folder contains the file and is **the deepest**. A plugin inside the project is therefore `{Plugin:X}`, not `{Project}/Plugins/X/...`, and a declared root inside the project wins over `{Project}`. The comparison uses normalized absolute paths, case-insensitive on Windows and macOS.

A file outside every root fails, and the editor offers the choices of 5.2.

### 4.3 Identity

Two links point to the same file when their **resolved** paths are equal. A link whose root is missing compares by its stored string. This keeps the rule "a file is linked to at most one Joint manager" when two roots overlap, or when an alias is used.

## 5. Editor experience

### 5.1 Principles

- **Pick files, not roots.** The root is chosen for you, and shown.
- **Show the stored form before it is stored.** Every dialog that links shows the line that will be written to the asset.
- **One problem, one place.** A missing root is reported once, with every Joint manager it affects, and fixed once.
- **Never block on setup.** Adding a root happens inside the link dialog, not before it.

### 5.2 The link dialog

After a file is picked, one line under the path tells what will be stored:

```text
File:        D:\Dialogue\Act1\Intro.joint.json        [Browse...]
Stored as:   {Dialogue} / Act1/Intro.joint.json        (root folder: D:\Dialogue, from editor preferences)
```

When no root contains the file, the line becomes a choice, with the recommended one first:

```text
This file is outside the project and outside every Joint file root.

  ( ) Add a root for this folder
        Name: [Dialogue]   Folder: [D:\Dialogue]  (parent folders: D:\ ...)
        Declared in the project settings, so teammates are told to set it.
  ( ) Link on this machine only
        The Joint manager is not changed. Nobody else sees this link.
```

- The proposed name is the folder's name, made valid. The proposed folder is the file's folder, and a drop-down offers its parents, because a root is usually higher than the first file.
- **Add a root** writes the declaration to the project settings (`DefaultJointEditorSettings.ini`, a file to commit) and the folder to this machine's preferences. If the project directory and the folder share a parent, it proposes a relative `DefaultFolder` (`../Dialogue`) so the common sibling layout needs no setup on other machines.
- A root declared `bReadOnly` checks and locks **Read only** in the dialog, with the reason.

### 5.3 The File Links tab

- **File** column: the root as a small tag (`Dialogue`), then the path under it. Links under the project show no tag, as today. The tooltip is the resolved file and where the root's folder comes from.
- A **Root** filter, next to the existing state filter.
- New states: **Root missing** (no folder on this machine), **Root folder missing** (the folder doesn't exist), **Unknown root** (not declared, for example the declaration was removed). These rows show one button: **Set Folder...** (or **Declare Root...** for an unknown root).
- A **Roots** button in the header opens the roots panel (5.5).

### 5.4 When a root is missing

- **At startup**, after the asset registry has loaded, Joint reads the `JointFileLink` tags (no asset is loaded) and counts the links per missing root. One notification for all of them:

  ```text
  1 Joint file root has no folder on this machine.
  Dialogue: used by 14 Joint managers. "Writers' shared folder. Ask the narrative lead for access."
  [Set Folder...]  [Open File Links]  [Don't show again for this project]
  ```

- **Set Folder...** opens a folder picker. The chosen folder is checked: if it contains none of the linked files, the editor says so before saving it ("None of the 14 linked files are in this folder. Use it anyway?"). This catches the most common mistake, picking the parent or a child of the right folder; the editor proposes the folder that would match, when one does.
- While a root is missing, its links do nothing: no apply, no export, no write on save. A save of such a Joint manager is not blocked, and the Message Log says once that its file was not written.
- **Open Source**, **Apply** and the other commands on such a link open the same **Set Folder...** prompt instead of failing.

### 5.5 The roots panel

A panel of the Joint Management window (and the settings pages behind it):

| Root | Folder on this machine | From | Links | State |
|---|---|---|---|---|
| Project | C:\...\CookingGame | built-in | 120 | OK |
| Dialogue | D:\Dialogue | editor preferences | 14 | OK |
| Plugin:JointNative | C:\...\Plugins\JointNative | built-in | 3 | OK |
| Quests | (not set) | | 6 | Missing |

- Edit a folder (this machine), add or remove a declaration (the project), rename a root (5.6).
- **Links** opens the File Links tab filtered to the root.

### 5.6 Renaming a root

Renaming keeps the old name as an alias, so every asset keeps resolving and nothing has to be saved. **Rewrite Links...** (optional) loads the Joint managers of the root, rewrites their links to the new name and saves them, in one batch with a preview, like a dry run. The alias can be removed after that; the panel says how many links still use it.

### 5.7 Changing a root's folder

Every link of the root follows at once. The sync watches the new folder, and every linked file is checked (`Status`) as on startup. Changes are reported, not applied silently: the folder may hold another version of the files.

### 5.8 Watching roots on network drives

The directory watcher is not reliable on every network file system. For a root whose folder is on a network drive, the sync also checks the hashes of its linked files **when the editor window gets focus again** (an event, not a timer), so a file changed by a writer on another machine is noticed when you come back to the editor.

## 6. Headless use

- **Commandlet and PowerShell**: `-JointRoot=<Name>=<Folder>` (repeatable) and `JOINT_ROOT_<NAME>` (4.1). `JointScript.ps1` passes `-JointRoot` through. A link under a missing root is an `Environment` error, `JointRootMissing`, whose message names the root, its description and the three ways to set it.
- **Report** (version 2 stays; fields are added): every file entry gets `storedPath` and `root` next to `file`.
- **Scripting library**: `GetFileRoots`, `ResolveStoredPath`, `MakeStoredPath`, `SetFileRootFolder` (this machine's preferences), `RemoveFileRoot` (the declaration and this machine's folder; the links stay), `AddFileRootAlias` (redirect a root name to a declared root). Python (`joint_scripting`) and Blueprint get them through the library, as the other operations.
- **Paths given to operations**: `Link`, `Apply`, `Export` and the commandlet's `-Path` accept a file (as today) or a stored path (`{Dialogue}/a.joint.json`).
- `Tools/joint_text.py` works on files and needs no change.

## 7. Local links

A link made with **Link on this machine only** (S6):

- is stored in `Saved/JointText/LocalLinks.json` (Joint manager path → absolute file, format, options, mode), not in the asset. The asset and its registry tag are not changed, so nobody else sees it and nothing is committed;
- works like a link on this machine: sync, apply, export, node sources, File Links tab (with a **Local** tag and the tooltip "Only on this machine");
- can be turned into a shared link later (**Share Link...**), which runs the root choice of 5.2;
- is shadowed by a shared link: if the asset gets a link from source control, the local one is ignored and the tab says so.

## 8. Compatibility

- **2.14.0 assets**: their relative paths are `{Project}` paths. Nothing is converted and nothing is saved.
- **Older Joint reading new links**: a 2.14.0 editor reads `{Dialogue}/a.joint.json` as a path under the project, finds no file, and shows the link as missing. Nothing is written or lost. Release note: everyone on a team must update to use roots.
- **Sync state** (`Saved/JointText/SyncState.json`): records are keyed by the stored path instead of the project-relative path. Keys of 2.14.0 are already stored paths for `{Project}`, so they stay valid.
- **Node sources** store the stored path too. Today a source outside the project is stored absolute (`JointTextSync.cpp` 661-663); with roots it becomes a stored path, or the absolute path for a local link.

## 9. Changes in the code

| Area | Change |
|---|---|
| New `Editor/FileLink/JointFileRoots.h/.cpp` | `FJointFileRoots` (section 4), root states, the reading of 4.1 |
| New settings | `UJointFileRootSettings` (project), `UJointFileRootUserSettings` (this machine) |
| `JointTextSync.cpp` | `ToAbsolute` (49) and `GetLinkedFile` call `Resolve`; `SetLink` (341) calls `MakeStoredPath` instead of refusing files outside the project; `ToStateKey` (240) uses the stored path; `FindConflictingLink` compares resolved paths (4.3); `RecordNodeSources` (661) stores the stored path |
| `JointTextSyncSubsystem.cpp` | Watch root folders like `JointScripts`, one recursive watch per root that has links (249); focus check for network roots (5.8); local links (7) |
| `JointScriptingLibrary` | The functions of section 6; operations accept stored paths |
| `JointScriptCommandlet.cpp` | `-JointRoot`; report fields; `JointRootMissing` |
| `EJointScriptErrorCode` | `JointRootMissing` (an `Environment` error) |
| `SJointFileLinksTab.cpp`, `JointFileLinkUI.cpp` | Root tag, filter, states and buttons (5.3); the dialog (5.2); **Open Source** through `Resolve` (91) |
| New roots panel | 5.5 |
| Startup notification | 5.4 |
| `Tools/JointScript.ps1` | Pass `-JointRoot` |
| Docs | `JointTextFormat.md` (links), `JointAgentGuide.md` (stored paths), `Tools/README.md` |

## 10. Phases

Each phase builds, passes its tests and can ship alone.

1. **Resolve and store.** `FJointFileRoots`, both settings, built-in and plugin roots, `-JointRoot` and the environment variable, every path through `Resolve` and `MakeStoredPath`, the error code, the report fields, the scripting functions. Linking a file under a declared root works from scripts and the commandlet. The editor shows the stored path as text.
2. **Editor.** The link dialog (5.2), the tab (5.3), the startup notification and **Set Folder...** with its check (5.4), the roots panel (5.5), aliases (5.6).
3. **Watching.** Root folders watched; the focus check for network roots (5.8).
4. **Local links** (7).

## 11. Tests

Phase 1:

- A 2.14.0 link resolves under the project, and saving the asset doesn't change its `File`.
- A file under a declared root is stored as `{Root}/...`; the deepest root wins (a plugin in the project, a root in the project).
- The order of 4.1: command line over environment over preferences over the default.
- A missing root: every operation fails with `JointRootMissing`, and nothing is written.
- An alias resolves to its root.
- Two roots that overlap: one file can't be linked to two Joint managers through them (4.3).
- A read only root makes its links read only.
- `-Path` with a stored path.

Phase 2:

- The dialog proposes the root, the name and the parent folders; **Add a root** writes both settings.
- **Set Folder...** with a folder that holds none of the files warns, and proposes the matching folder.
- The startup notification counts links per root from the registry tags without loading assets.

Phase 3:

- A change in a root folder is applied like a change in `JointScripts`.
- Changing a root's folder reports the files that differ.

Phase 4:

- A local link syncs, is not in the asset or its tag, and is shadowed by a shared link.

## 12. Risks

| Risk | Effect | Mitigation |
|---|---|---|
| Someone sets a root to the wrong folder | Links apply the wrong files | **Set Folder...** checks that the linked files are there (5.4); a folder change is reported, not applied (5.7) |
| A root on a slow network drive | Slow startup or apply | The startup count reads tags only; files are read only when used; the focus check reads hashes of linked files only |
| A teammate on 2.14.0 | Links of roots show as missing | Nothing is lost; release note: update together |
| Too many roots | Hard to see where files are | The roots panel lists each root with its link count; `{Project}` stays the default |
| A root removed from the project settings | Its links have an unknown root | **Unknown root** state with **Declare Root...**; nothing is deleted |

## 13. Open decisions

| Id | Question | Recommendation |
|---|---|---|
| R1 | Write `{Project}/...` for links under the project? | **No.** Keep the 2.14.0 form, so no asset changes. |
| R2 | Where are local links stored? | **`Saved/`, not the asset** (section 7). The alternative, an absolute path in the asset with a warning, puts machine paths into source control: the problem this plan removes. |
| R3 | Built-in `Plugin:<Name>` roots? | **Yes.** They cost little and make plugin content portable. |
| R4 | Allow a root folder inside another root? | **Yes**, the deepest wins (4.2). |
| R5 | Should a missing root block saving a Joint manager? | **No.** The save goes on; the file is not written, and the Message Log says so once. |
| R6 | Should the commandlet read the editor preferences of the machine? | **Yes**, after the command line and the environment, so a developer's own commandlet runs need no flags. |
