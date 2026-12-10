# Joint file links: one interface for Joint managers and files

Status: phases 1–4 implemented (not committed; phase 3 waits for the manual check). 2-F is out of scope (D12). Branch: `feature/joint-text-integration` (after `aef31bf`).

This plan replaces the two ways Joint links a Joint manager to files outside the asset:

- the **Script Linker** (Joint 2.13): parsers import files into a Joint manager, and re-import them later;
- the **text system** (Joint Text API, PR #41): a Joint manager is kept in sync with one `joint-text` document.

The result is one interface, designed like the interface of an operating system: **a few simple operations, and strong guarantees behind every one of them**. Files of any language reach Joint through **formats**, small drivers that convert a file to a `joint-text` document and back. JointDSL is the first format outside Joint, and the reference for the design.

Nothing of the Script Linker is kept for compatibility. Its useful idea, pluggable parsers, becomes the format interface. Everything else is replaced or removed.

## Contents

1. [Background](#1-background)
2. [Goals and non-goals](#2-goals-and-non-goals)
3. [Principles](#3-principles)
4. [The interface](#4-the-interface)
5. [Inside the interface](#5-inside-the-interface)
6. [JointDSL, the reference format](#6-jointdsl-the-reference-format)
7. [What is removed or replaced](#7-what-is-removed-or-replaced)
8. [Phases](#8-phases)
9. [Tests](#9-tests)
10. [Risks](#10-risks)
11. [Decisions](#11-decisions)
12. [Deferred: sections and partial scope](#12-deferred-sections-and-partial-scope)
13. [Documents and users to update](#13-documents-and-users-to-update)
14. [Appendix: current code](#14-appendix-current-code)

## 1. Background

### 1.1 The Script Linker

```text
choose a file → choose a parser (+ options) → UJointScriptParser::HandleImporting
   └ splits the file into lines → ParseTextData for each line
        └ the parser creates nodes itself, ex) GetOrCreateBaseNodesById(File, "Row1")
        └ LinkNodeWithScript records node ↔ mapping key
→ MarkPackageDirty
```

- Link data is kept in two places:
  - Project config (`UJointScriptSettings::ScriptLinkData`, `Config/DefaultJointScriptSettings.ini`): for each file, the parser class, the parser options (the parser serialized as binary `SaveGame` data), and for each Joint manager a map of mapping key → node guids.
  - Each editor node: `UJointEdGraphNode::ExternalSourceEntry`, the file the node came from.
- The only parser that ships is the Joint Native CSV/TSV parser (`JSP_CSVTSVParser`, a Blueprint). It is experimental, and is removed with the rest (section 7).
- Weaknesses found in the code:
  - The file path is the absolute path from the file dialog. Re-import breaks on another machine or on CI.
  - All links of the project are in one config file: merge conflicts, and links don't follow renamed assets.
  - No validation before the change. A parser creates nodes line by line, so a failure leaves a partial import (only the editor transaction can undo it).
  - No compile after the import, and no dry run.
  - Re-import is implemented in the details panel customization (`Reimport_FJointScriptLinkerDataElement`), with no command line entry point.
  - The thumbnail overlay reads the whole config for every Joint manager thumbnail.

### 1.2 The text system

```text
read the document → check structure and values → plan (create/remove/update/link…) → apply → compile → save
   any failure: nothing changes
```

- Link data is in the asset: `UJointEdGraph::TextSource` (relative path), `bTextSourceReadOnly`, `NodeTextIds` (editor node guid → id). The asset registry tag `JointTextSource` exposes the link.
- `UJointTextSyncSubsystem` watches the linked files, applies a changed document, exports a saved asset, follows renames and deletes, and backs up unsaved changes.
- Tools: the `JointScript` commandlet, `JointScript.ps1`, `joint_text.py` (offline), `joint_scripting` (editor Python), a catalog and a JSON schema.
- Strengths: validation, atomic apply, compile gate, dry run, stable ids, guids and text keys, headless use, 24 automation tests.
- Weaknesses: one format (JSON); an API that grew per need (19 functions in `UJointScriptingLibrary`, 7 commandlet operations with 15 options) and has overlapping entry points (`ApplyTextToJointManager` and `ApplyTextFileToJointManager`, `GetTextFilePath` and `GetLinkedTextFilePath` and `GetDefaultTextFilePath`, `validate` and `apply -DryRun`); no editor UI.
- It is not released yet (merged into `dev`), so its API can still change without a compatibility cost.

### 1.3 JointDSL today

JointDSL (separate plugin, repository `Unreal-Joint-DSL`) is a language for Joint graphs: objects, templates, imports of shared vocabularies (`JointScripts/_dsl/*.jdsl`), screenplay lines. It is the most complete text front end of Joint, and the base this plan builds on (section 6).

It reaches Joint through the text system, with work-arounds for what the text system can't do:

```text
JM_A.jdsl ──joint_dsl.py compile──▶ JM_A.joint.json ──read only link──▶ JM_A (Joint manager)
   ▲ imports _dsl/*.jdsl
   └ UJointDslSubsystem watches .jdsl files and vocabularies, rebuilds JM_A.joint.json,
     then UJointTextSyncSubsystem sees the new document and applies it
```

- An intermediate `.joint.json` per file.
- A read only flag, so the editor never overwrites the compiled document.
- A second file watcher (`UJointDslSubsystem`) for the `.jdsl` files and the vocabularies they import.
- Its own commandlet (`JointDsl`) and wrapper (`JointDsl.ps1`) for `check`, `build` and `apply`, next to Joint's `JointScript`.

### 1.4 The problem

- The Script Linker and the text system don't know each other. A Joint manager can be linked to both, and then each system removes the nodes of the other.
- They overlap in purpose and in names (`JointScriptLinker`, `JointScriptParser`, `JointScriptSettings` next to `JointScriptingLibrary` and the `JointScript` commandlet).
- A language like JointDSL has no way to plug into Joint, so it rebuilds a watcher, a commandlet and a link mode around an intermediate file.

## 2. Goals and non-goals

Goals:

- **One small interface** to move a Joint manager to and from files: the same operations, with the same names and results, in C++, Blueprint, Python, the commandlet and the editor UI.
- **Strong guarantees behind every operation** (4.1), whoever calls it.
- **Formats** as the only extension point: a format converts a file to a `joint-text` document and back. Joint ships one format, `joint-text`.
- JointDSL becomes a format: no intermediate document, no second watcher, no second commandlet.

Non-goals:

- Compatibility with the Script Linker: no migration of its links, no support of its parser functions, no deprecation period.
- Changing the `joint-text` v1 document format on disk.
- Merging edits from both sides of a link (three-way merge).
- Runtime (non-editor) use of links.
- Sections (one file, several Joint managers) and partial scope (a file that owns part of a graph). They are sketched in section 12, and not scheduled.

## 3. Principles

1. **Few operations, each complete.** An operation does one thing fully, with all its checks. There is no second way to do the same thing, and no partial version that skips the checks.
2. **Guarantees live below the interface.** Validation, atomicity, compile checks, conflict protection and sync belong to the implementation. A caller can't forget them, and a format can't bypass them.
3. **One data model.** `joint-text` is the only thing Joint applies or exports. A format's job ends at the document.
4. **The simple case costs nothing.** Linking a `.joint.json` or a `.jdsl` file is one path on the asset. When only one format reads the extension, it is proposed, and then stored with the link.
5. **Everything comes from the asset and the files.** The link is on the asset, ids are in the document, dependencies are reported by the format. There is no project-wide table.
6. **The source of every node is exact.** A link names the exact format and format version that read its file, and every node records the link, format and version that wrote it. Several formats, or several versions of one format, can read the same kind of file. A link never changes its format or version silently.

## 4. The interface

### 4.1 Guarantees

Every operation of 4.2 gives these guarantees, through every entry point:

| Guarantee | Meaning |
|---|---|
| Checked before change | The whole input (format output, structure, classes, values, attach rules, references) is checked before anything changes. |
| Atomic | An operation that fails changes nothing: the asset, the link and the files stay as they were. |
| Compiled | A changed Joint manager is compiled. A compile error is a failure (and reverts the change). |
| Stable identity | Node ids, guids and text keys are kept across exports and applies; references from other assets keep working. Guids and text keys decided by an apply are written back to a file the link can write. |
| No silent overwrite | A file with changes the asset doesn't have is never overwritten; an asset with unsaved changes is backed up before a file is applied to it. |
| Previewable | Every changing operation has a dry run that returns the plan and compiles the result. A dry run leaves the asset, the files and the editor's undo history exactly as they were, byte for byte. |
| Same result everywhere | The editor, the commandlet and Python run the same code and return the same result structure. |
| Portable | Paths are stored relative to the project; nothing depends on the machine. |
| Exact source | A file is always read by the format class and version recorded on its link. Another format, or a new version of the format, is used only when asked. Every node records the link, format and version that wrote it. |

### 4.2 Operations

Fifteen operations, in five groups. In C++ and Blueprint they are static functions of `UJointScriptingLibrary`. Python and the commandlet use the same names.

| Group | Operation | Does |
|---|---|---|
| Asset | `CreateManager(PackagePath)` | Create an empty Joint manager asset. |
| | `Compile(Manager)` | Compile and return the messages. |
| | `Save(Manager)` | Save; refuses a Joint manager with compile errors. |
| Document | `ExportText(Manager)` | The Joint manager as a `joint-text` document (in memory). |
| | `ApplyText(Manager, Text, Options)` | Apply a `joint-text` document (in memory). |
| File | `Export(Manager, File, Options)` | Write the Joint manager to a file through its format. No `File`: its linked file. |
| | `Apply(Manager, File, Options)` | Apply a file through its format. No `File`: its linked file. |
| | `Validate(Manager, File)` | Check and compile a file against its Joint manager, without changing anything: `Apply` with `bDryRun` and `bCreateMissing`. Nothing is applied, saved, written or recorded (D11). |
| | `Status(Manager, File)` | Compare the Joint manager with a file (by default, see "Which file" below): in sync, drift, file missing, asset missing, format changed, or error. Changes nothing. |
| Link | `Link(Manager, File, Options)` | Link the Joint manager to a file, with a format. Without a format in the options, the only format whose extensions match is used; several matches are an `InvalidInput` error that lists them. The format class and its version are stored with the link. |
| | `Unlink(Manager)` | Remove the link. |
| | `GetLink(Manager)` | The link (`FJointFileLink`), or an empty one. |
| | `FindLinkedManagers(File)` | The Joint managers linked to a file, or all linked ones when `File` is empty. Uses the asset registry. |
| | `GetNodeSource(Manager, NodeGuid)` | The source of a node (`FJointNodeSource`, 5.2): file, format, format version, document id, and the position in the file when the format reported one. Takes the editor node guid or the node instance guid. |
| Catalog | `WriteCatalog(Directory)` | Write `joint-catalog.json` and `joint-text.schema.json`. |
| | `GetScriptsDirectory()` | The project's `JointScripts` directory (default documents and the catalog), or the one `-root` gives. |

Options:

```cpp
struct FJointApplyOptions
{
	bool bDryRun = false;
	bool bSave = false;
	bool bCreateMissing = false;       // create the Joint manager the document names
	bool bAllowAssetMismatch = false;  // apply a document whose `asset` names another Joint manager
	bool bAcceptFormatChange = false;  // read with a format version that isn't compatible with the link's (5.1)
	bool bWriteBack = true;            // after the apply, write the canonical document back to a writable file
};
struct FJointExportOptions
{
	bool bDryRun = false;
	bool bIncludeLayout = true;        // false: leave node layouts out (smaller diffs, decompiling)
	TSoftClassPtr<UJointFileFormat> Format;   // the format of a file that is not linked
	bool bOverwrite = false;           // write over a file with changes the Joint manager doesn't have, or that is not its document
};
struct FJointLinkOptions    { TSoftClassPtr<UJointFileFormat> Format; TMap<FName, FString> FormatOptions; bool bReadOnly = false; };
```

- `Export` to the linked file updates it (`Write` of the format, 5.1). `Export` to another file creates it. **Never overwrite silently:**
  - A file linked to another Joint manager is never written, even with `bOverwrite` (`Conflict`).
  - The linked file is refused (`Conflict`) when it changed since the last sync, isn't the pending sync, and differs from the Joint manager. The sync uses the same check on save.
  - An existing file that is not linked is written only when it is a `joint-text` document naming this Joint manager. Anything else is a `Conflict`.
  - `bOverwrite` (`-force`) writes over the last two.
- **The format of a file that is not linked:** `FJointExportOptions::Format`, else `joint-text` for a `.json` file, else the only format whose extensions match. No match, or several, is `InvalidInput` (several are listed). A `None` format is refused, and a `CreateOnly` format only creates. A linked file is written only by the format of its link: another `Format` is `InvalidInput` ("Link it again").
- After a saved apply, the write back uses `bOverwrite` only when the file still holds the text the apply read; otherwise it reports a `Conflict` ("changed during the apply").
- **Which file.** `Export`, `Apply` and `Status` use the given `File`; without one, the linked file; without a link, the default document `JointScripts/<package path>.joint.json` with the `joint-text` format (today's rule, ex) `/Game/Narrative/JM_A` → `JointScripts/Game/Narrative/JM_A.joint.json`). Unlinked documents keep working as today. A file that is not linked is read by the only format of its extension (`joint-text` for `.json`); no format or several are `InvalidInput`, and the file must then be linked with its format.
- `Apply` and `ApplyText` check and compile in every mode; compiling is not optional. `bDryRun` applies, compiles and restores in one transaction that leaves the undo history as it was. `Validate` is that dry run with `bCreateMissing`, as its own operation (D11).
- `Save` always compiles first and refuses a Joint manager with compile errors (D11).
- A dry run of a document whose Joint manager doesn't exist yet (`bCreateMissing`) is checked and compiled on a transient Joint manager. JointDSL's checks of new files rely on it.
- **Write back.** After a saved apply (`bSave`), the canonical document, with the guids and text keys the apply decided, is written back to a file the link can write (`bWriteBack`; `-noexport` turns it off). A read only format can't hold them: its ids are stable, and text keys are derived from the asset, the node id and the property path, so applying the same file again decides the same keys. An apply that isn't saved leaves the write to the save of the asset, through the sync (D11). The format that read the file must update files (`EJointFormatWrite::Full`): a format that only creates them (a DSL whose text is the source, like `.jdsl`) keeps the file as it is. This also holds for a Joint manager the apply just created (`bCreateMissing`), which isn't linked yet when the write back would run.
- `bCreateMissing` lets `Apply` create the Joint manager named by the document when it doesn't exist (`Manager` is then null and the document names the asset).
- `bAcceptFormatChange` lets `Apply` read the file with the current version of the linked format when it isn't compatible with the version recorded on the link (5.1), and records the new version (5.3). To change the format class itself, `Link` again.
- `Link` sets the read only mode from `FJointLinkOptions::bReadOnly` every time; it doesn't keep the previous mode (D11). Relinking the same file without a format keeps its format. `FormatOptions` are checked against the format (5.4); relinking the same file with the same format only updates them.
- `Status` only plans: it doesn't compile, and it succeeds whenever the comparison could be made, whatever the state. A file found in sync is recorded as synced.

One result type:

```cpp
USTRUCT(BlueprintType)
struct FJointScriptResult
{
	bool bSucceeded;
	FString Message;                     // one line summary, as today
	EJointScriptErrorCode ErrorCode;     // None, InvalidInput, Drift, FormatChanged, ApplyFailed, CompileFailed, SaveFailed, Conflict, Environment
	TArray<FJointScriptMessage> Messages;
	FString Plan;                        // JSON of the planned operations (apply, dry runs, status)
	EJointLinkState State;               // Status: InSync, Drift, MissingFile, MissingAsset, FormatChanged, Error
	UJointManager* Manager;              // the Joint manager the operation worked on (ex, the one Apply created)
	bool bCreated;                       // Apply created the Joint manager
	FString File;                        // the file read or written, absolute
	TArray<FString> Dependencies;        // Apply, Validate, Status: the other files the format read, absolute
};

USTRUCT(BlueprintType)
struct FJointScriptMessage
{
	EJointScriptSeverity Severity;       // Info, Warning, Error
	FString Message;
	FString File;  int32 Line; int32 Column;   // the source position, when a format reports one
	FGuid NodeGuid;                            // the node instance, when the check, the apply or the compile reports one (D11)
};
```

### 4.3 Entry points

| Entry point | Shape |
|---|---|
| C++ / Blueprint | `UJointScriptingLibrary::<Operation>` |
| Python | `joint_scripting.<operation>` (`export`, `apply`, `status`, `link`, `unlink`, …), raising `JointScriptError` with the result on failure. A document can be given as a dict (`apply(document_dict, …)` calls `ApplyText`). |
| Commandlet | `-run=JointScript -op=<operation>`: `create`, `compile`, `export`, `apply`, `validate`, `status`, `link`, `unlink`, `catalog`, with `-asset=`, `-path=` (files or folders), `-format=` (`link`, `export`), `-force` (`export`), `-dryrun`, `-create`, `-readonly`, `-allowmismatch`, `-acceptformat`, `-noexport`, `-nolayout`, `-root=`, and target selectors `-linked`, `-all`, `-under=`. Today's option names are kept (D9). Changing operations always save; `-path=` also names the file of a single asset (`export`, `link`) and the catalog directory. |
| `JointScript.ps1` | The commandlet, with the same names; refuses changing operations while an editor has the project open |
| Editor | Joint Script Management tab, import popup, asset menu, thumbnail overlay: all call the operations above (5.6) |
| Offline | `joint_text.py` (catalog lookup, document checks) — no engine, unchanged |

The commandlet report (`-report=`) keeps today's shape (`format`, `version`, `op`, `exitCode`, `results[]` with `asset`, `file`, `status`, `succeeded`, `errorCode`, `message`, `messages`, `operations`) at `version` 2: messages gain `file`, `line`, `column` and `nodeGuid`, `errorCode` is the `EJointScriptErrorCode` name, and results gain `state` and `format`. Its exit code comes from the error codes: 0 success, 1 invalid input, drift, format change or conflict, 2 apply, compile or save failure, 3 environment. A `status` that is not `inSync` exits with 1.

## 5. Inside the interface

### 5.1 Formats

`UJointScriptParser` is replaced by `UJointFileFormat`, the only extension point:

```cpp
UENUM() enum class EJointFormatWrite : uint8
{
	None,        // read only: a link to such a file is read only
	CreateOnly,  // can write a new file from a Joint manager (ex, decompile), not update a linked one
	Full,        // can update a linked file: the link goes both ways
};

UCLASS(Abstract, Blueprintable)
class JOINTEDITOR_API UJointFileFormat : public UObject
{
	/** File extensions this format reads, ex) ".jdsl". Only candidates when a file is linked: several formats can read the same extension. */
	UPROPERTY(EditDefaultsOnly) TArray<FString> Extensions;

	/** Raised by the format's author whenever the same file can be read into a different document. */
	UPROPERTY(EditDefaultsOnly) int32 FormatVersion = 1;

	/** Oldest version whose links this version reads without review. Equal to FormatVersion when a change must be reviewed. */
	UPROPERTY(EditDefaultsOnly) int32 CompatibleSinceVersion = 1;

	UPROPERTY(EditDefaultsOnly) EJointFormatWrite WriteSupport = EJointFormatWrite::None;

	/** Convert a file to a joint-text document. */
	UFUNCTION(BlueprintNativeEvent) FJointFormatResult Read(const FString& File);

	/** Write a joint-text document to a file. bNewFile: the file is being created rather than updated. */
	UFUNCTION(BlueprintNativeEvent) FJointFormatResult Write(const FString& Document, const FString& File, bool bNewFile);

	/** Whether a file whose extension matches is a document (ex, a vocabulary is not). Searches of folders skip the others. Default: true. */
	UFUNCTION(BlueprintNativeEvent) bool IsDocument(const FString& File) const;
};

USTRUCT(BlueprintType)
struct FJointFormatResult
{
	bool bSucceeded;
	EJointScriptErrorCode ErrorCode;        // when it failed; None: InvalidInput for Read, Environment for Write (ex, Environment: a missing tool)
	FString Document;                       // joint-text v1, from Read
	TArray<FJointScriptMessage> Messages;   // with source positions
	TArray<FString> Dependencies;           // other files the document was made from (imports, vocabularies)
	TMap<FString, FJointSourceLocation> SourceMap;   // optional: node id → file, line, column where the node is written
};
```

- **Options** are the format's `EditAnywhere` properties. A link stores the ones that differ from the class defaults (5.4).
- **Identity:** a format is its class plus its `FormatVersion`. Different parsers for the same kind of file are different classes; a changed parser of one class gets a new `FormatVersion`. Formats are found through the class registry (C++ and Blueprint subclasses), with no global registration and no extension table: several formats can read the same extension.
- **Choice when linking:** the format given to `Link`, else the only format whose `Extensions` match the file. Several matches are an error that lists them, and the editor shows them as a choice. After that, the link names the format; the extension is never looked at again.
- **Versions:** a link recorded with version V is read without review when V ≥ `CompatibleSinceVersion`, and its recorded version is updated. Raise `FormatVersion` only when reading can change; changes of `Write` (ex, the canonical layout) don't count. Raise `CompatibleSinceVersion` too when the change must be reviewed. Without this, a Joint update that raises the built-in format's version would stop every link of a project.
- **Dependencies:** a format lists the other files it read; the sync watches them and `Status` hashes them (5.5).
- A format can be written in C++, in Blueprint, or in C++ that calls a tool (JointDSL calls its Python compiler).
- A format never touches a Joint manager. Only the operations of 4.2 do.
- **Built-in format** `UJointFileFormat_JointText`: extension `.joint.json`, `WriteSupport = Full`. `Read` returns the file, `Write` writes the canonical form.

### 5.2 File link

> The node sources of this section were replaced by node records (one record per node: id, origin, meta), see [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 3.1.

Stored on the root graph of the Joint manager:

```cpp
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFileLink
{
	FString File;                                // relative to the project directory; empty: not linked
	TSoftClassPtr<UJointFileFormat> Format;      // the exact format class; always set on a link
	int32 FormatVersion = 0;                     // the version of the format the file was last applied with
	TMap<FName, FString> FormatOptions;          // options that differ from the format's defaults
	bool bReadOnly = false;                      // never write the file, even when the format can
};

// UJointEdGraph (root graph only)
UPROPERTY() FJointFileLink FileLink;
```

- One link per Joint manager; the linked file describes the whole Joint manager.
- A file is linked to at most one Joint manager. `Link` to a file that another Joint manager holds fails, unless that Joint manager no longer exists. A renamed or moved Joint manager keeps its link and its sync state (today's ownership transfer).
- A link always names its format class. A missing class (ex, a plugin was removed) is an `Environment` error: nothing is read or written until the class is back or the Joint manager is linked again.
- The link is written to (by `Export` and on save) only when the format's `WriteSupport` is `Full` and `bReadOnly` is false.
- The asset registry tag `JointFileLink` (`file|format`) exposes it, so `FindLinkedManagers` and the editor UI don't load assets.
- `TextSource` and `bTextSourceReadOnly` of existing assets become `FileLink` on load (5.7), with the built-in `joint-text` format.

Node sources:

```cpp
USTRUCT(BlueprintType)
struct FJointNodeSource
{
	FString File;                               // the link's file when the node was written
	TSoftClassPtr<UJointFileFormat> Format;
	int32 FormatVersion = 0;
	FJointSourceLocation Location;              // file, line, column, when the format reported it (SourceMap)
	FString NodeId;                             // the id of the node in the document
};

// UJointEdGraph (root graph only), next to NodeTextIds
UPROPERTY() TMap<FGuid, FJointNodeSource> NodeSources;   // editor node guid → source
```

- `Apply` records the source of every node it creates or changes. A node made in the editor has no source.
- The source stays with the node when the link changes later, so a graph shows which file, format and version made each node.
- The graph editor shows a node's source and opens the file at its position (5.6). It replaces `ExternalSourceEntry`.

### 5.3 Apply and export pipelines

```text
Apply:   the file (4.2, "Which file") and its format class → [class missing: stop, Environment]
         → [the link's version is not compatible and not bAcceptFormatChange: stop, FormatChanged]
         → format.Read(file) → [errors: stop] → check → plan
         → [dry run: compile, then stop; the asset, the files and the undo history stay byte-identical]
         → backup if the asset has unsaved changes → apply in one transaction → compile
         → [error: revert everything] → record node sources and the format version on the link
         → [bWriteBack and the link can be written: write the canonical document back]
         → (bSave) save → record the sync state

Export:  export the Joint manager to a document → [dry run: stop]
         → the link's format class and version, as for Apply
         → conflict check (4.2: linked to another Joint manager; changes not in the Joint manager; not its document) → format.Write(document, file)
         → record the sync state
```

- Everything after `Read` and before `Write` is today's `JointTextApplier`, `JointTextWriter` and `JointScriptingLibrary` code.
- Messages from the format point to the source file; messages from the check, the apply and the compile point to node ids. Both come back in the same result.

### 5.4 Format options

A link stores only the options that differ from the format's class defaults, as property name → exported text (`FProperty::ExportText`), as `props` do in `joint-text`. Before `Read` or `Write`, a format instance is created from its class and the options are imported onto it. Unknown or invalid options are an `InvalidInput` error. An option is a property that can be edited on an instance: `EditAnywhere`, and not `EditConst`, `DisableEditOnInstance` or deprecated. Linking the same file with the same format again only updates the options.

### 5.5 Sync

> The sync record moved into the asset (on the link and the `JointFileSync` tag), `SyncState.json` became a mirror, and the editor checks the links at startup: see [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 3.4 and 3.5.

`UJointTextSyncSubsystem` becomes the sync of all links, and calls the operations of 4.2:

- It watches the directories of the linked files **and of their dependencies** (the ones recorded with the last sync of each link; a new sync updates them through `FJointTextSync::OnSyncRecorded`).
- A changed file or dependency (a removed dependency too): `Apply` for each Joint manager that uses it, once per change event (one undo step, not saved). A watcher event is ignored only when the file and every recorded dependency still have their recorded hashes. A link whose recorded format version is not compatible (5.1) is not applied: the editor reports it (`FormatChanged`) and offers a dry run and `Apply` with `bAcceptFormatChange`.
- A saved Joint manager: `Export` to its linked file, when the link can be written.
- A saved Joint manager whose link can't be written (read only, or a `None` or `CreateOnly` format) and that differs from its file: a warning, and a copy of its document under `Saved/JointText/Exports` to port the edits to the source (today's behavior).
- `Saved/JointText/SyncState.json` records, for each link, the hash of the file and of each dependency (`"dependencies": {file: hash}`; a missing file hashes as `missing`). A write keeps the dependencies of the last read. `Status` reads the file through its format, so a dependency change that changes the document is drift; one that doesn't is in sync and records the new hashes.
- Renames, deletes and backups work as today.

### 5.6 Editor UI

| UI | Uses |
|---|---|
| Joint Script Management tab | `FindLinkedManagers`, `Status`; shows file, format, state, messages; buttons for `Apply` (with dry run preview), `Export`, `Link`, `Unlink` |
| Import popup and link dialog | Pick a file → choose its format among the formats that read the extension (preselected when there is one) → `Apply` with `bCreateMissing` and `Link` |
| Graph editor | A node's source (`GetNodeSource`): file, format and version in the tooltip; "Open Source" opens the file at the node's position |
| Joint manager asset menu | "Link to File…", "Export to File…" (`Export` with a format, ex) to create a `.jdsl` file) |
| Thumbnail overlay | The `JointFileLink` tag |
| Actions of other plugins | `FJointFileLinkActions` (`Public/Editor/FileLink/JointFileLinkActions.h`): a plugin registers an action with its places, and Joint shows it with its own widgets (below) |

Other plugins extend the file link UI with one API, not with widgets or tool menus of each place. An action (`FJointFileLinkAction`) has a name, its owner (the plugin), a label, a tooltip, an icon, an `Execute` and an optional `CanExecute`, and the places it is shown in (`EJointFileLinkActionPlace`):

| Place | Shown as | Context |
|---|---|---|
| `FileLinksTab` | A button in the actions bar of the File Links tab, in the group of its owner (Joint's group first) | `PackagePath` `/Game` |
| `ContentBrowserFolder` | An entry of the "Joint Files" section of the Content Browser folder menu | `PackagePath` of the folder |
| `LinkedManager` | An icon button of each row of the File Links tab (after Joint's, the tooltip names the owner), and an entry of the "Joint File Link" section of the asset menu; only for links of the action's `Format` (or a child class) when it has one | `Manager` (loaded), `Link` |

Register in `StartupModule`, `UnregisterOwner` in `ShutdownModule`; the open tab follows (`OnActionsChanged`). Joint registers its own Import File… the same way. JointDSL registers New Joint DSL File… (`FileLinksTab`, `ContentBrowserFolder`).

### 5.7 Text system data

> `NodeTextIds` and `NodeSources` were removed without a conversion (early development): see [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 4.

- `UJointEdGraph::PostLoad` converts `TextSource` and `bTextSourceReadOnly` to `FileLink`. It doesn't mark the package dirty; the next save writes the new data. Removed in phase 4.
- `JointTextSource` stays registered until phase 4, next to `JointFileLink`.
- Both are removed in phase 4 (done 2026-12-08).
- `joint-text` v1 documents don't change.

## 6. JointDSL, the reference format

JointDSL is the first format outside Joint, and the one the interface is designed and tested against. Joint doesn't depend on it: JointDSL depends on Joint and registers its format.

### 6.1 The format

`UJointDslFormat : UJointFileFormat`, in the JointDSL plugin:

| | JointDSL |
|---|---|
| `Extensions` | `.jdsl` |
| `FormatVersion` | The language version of the compiler. Raised when the same file can compile to a different document (ex, a changed default of a template). |
| `WriteSupport` | `CreateOnly`: a `.jdsl` file is authored by people, and writing it from the asset would lose its objects and templates. A `.jdsl` link is read only. |
| `Read` | `joint_dsl.py compile` through `FJointDslCompiler` (the one compiler, as today). Messages keep their `file:line:col`. Dependencies: the imported files and the vocabularies they import. `SourceMap`: the line that defines each node (the compiler already tracks definitions for `analyze`). |
| `Write` (`bNewFile` only) | `joint_dsl.py decompile`: a generic DSL file with the same ids and text keys, to move an existing Joint manager to the DSL. |
| Options | None. No compiled document is written next to the file (D6); `joint_dsl.py compile` prints it when it is needed for debugging. |

- A vocabulary (a file in a `_dsl` folder) is not a document: `Read` refuses it with a message, and `IsDocument` is false, so folder searches skip it.
- Dependencies are the files the imports found. A file that would be found first if it existed (another candidate folder of an import) is not watched.
- The catalog the compiler needs stays JointDSL's concern, as today.

### 6.2 What JointDSL no longer needs

| Today | After |
|---|---|
| `JM_A.joint.json` next to each `.jdsl` file | Removed (D6). `joint_dsl.py compile` prints the document for debugging. |
| Read only link to the compiled document | Link to the `.jdsl` file; read only because of `CreateOnly` |
| `UJointDslSubsystem` | Removed: the sync watches dependencies |
| `JointDsl` commandlet and `JointDsl.ps1` (`check`, `status`, `build`, `apply`, `link`) | Removed (D4). `check` → `JointScript -op validate`; `status`, `apply`, `link` → `JointScript` with `.jdsl` files; `build` goes with the compiled documents (D6). Operations that need no engine (compile, check, analyze, format, new, upgrade, decompile, …) stay in `joint_dsl.py`. |
| `UJointDslLibrary::ApplyFile` / `CheckFile` / `BuildFile` / `GetLinkedFiles` / `GetDocumentPath` | `Apply`, `Status`, `FindLinkedManagers`; `BuildFile` and `GetDocumentPath` go with the compiled documents (D6). The library keeps `CompileFile`, which `UJointDslFormat::Read` uses. |
| `joint_dsl.py`, VS Code extension, language features | Unchanged: they work on `.jdsl` files without the editor. |

### 6.3 Moving JointDSL users

A one-time script in the JointDSL plugin relinks Joint managers from their compiled document to their `.jdsl` file:

1. Find the Joint managers linked read only to a `.joint.json` that has a `.jdsl` file next to it.
2. Check that the `.jdsl` file compiles to what the asset holds (`Status` through the new format); stop on any difference.
3. `Link` the Joint manager to the `.jdsl` file, save it, and delete the compiled document.

In CookingGame this concerns the seven `DM_*` Joint managers.

The script and `UJointDslLibrary::RelinkCompiledDocument(s)` were removed on 2026-12-10, after the `DM_*` were relinked (2026-12-08).

### 6.4 What JointDSL asks of the interface

These needs shaped sections 4 and 5, and the JointDSL tests check them:

- Errors in the source language, with positions.
- Dependencies on other files, watched and hashed.
- A link that is read only because of its format, not because of a flag.
- Writing a new file from a Joint manager, separate from updating a linked one.
- A format that runs an external tool (Python), headless in the commandlet as in the editor.

### 6.5 What moves from JointDSL to Joint (D4)

What JointDSL does today that every format needs is done by Joint, so that JointDSL keeps only its language:

| JointDSL today | In Joint |
|---|---|
| `UJointDslSubsystem` watches `.jdsl` files and the `_dsl` vocabularies | The sync watches the linked files and the dependencies a format reports (5.5) |
| `JointDsl -op check`: compile, then plan against the asset | `Validate` (`Apply` with `bDryRun` and `bCreateMissing`, 4.2) |
| `JointDsl -op status`, `apply`, `link` on `.jdsl` paths and folders | `JointScript` on any file a format reads: `-path` folders are searched for the extensions of all formats, not only `*.joint.json` |
| The asset of a `.jdsl` file is the `asset` of its compiled document | A file given by path is read before its Joint manager is known: by its link when a Joint manager is linked to it, else by `-format=`, else by the only format of its extension; the document names the asset |
| `JointDsl.ps1` waits for the editor and reads the report | `JointScript.ps1` (unchanged) |
| Read only link to the generated document | A `.jdsl` link is read only because its format is `CreateOnly` (5.1) |

## 7. What is removed or replaced

No compatibility layer, no deprecation period. Each removal lands in the phase that adds its replacement.

| Part | Fate | Phase |
|---|---|---|
| `UJointScriptParser` | Replaced by `UJointFileFormat` | 2 |
| `HandleImporting`, `ParseTextData` | Removed. Replaced by `Read` (file → document) and the apply pipeline (document → nodes) | 2 |
| `CheckIsSupportedExtension`, `bCheckExtensionOnImport` | Replaced by `Extensions` (candidates when linking) | 2 |
| `CheckIsSupportedTextFormat`, `bCheckTextFormatOnImport` | Removed: `Read` reports what it can't read | 2 |
| `UJointScriptParserFactory`, `JointScriptParserActions` | Removed: formats are ordinary C++ or Blueprint classes | 2 |
| `UJointScriptSettings`, `FJointScriptLinker*` structures, `Config/DefaultJointScriptSettings.ini` data | Removed; the config section is ignored | 2 |
| `UJointEdGraphNode::ExternalSourceEntry`, `GetExternalSourceEntry`, `IsLinkedWithExternalSource` | Replaced by node sources (`NodeSources`, `GetNodeSource`; `UJointEdGraphNode::GetNodeSource()` for one node). The node's link indicator shows its node source. | 2 |
| Graph editor command "Unlink Script From Selected Nodes" | Removed | 2 |
| Script linkage functions of `UJointEditorFunctionLibrary` (`LinkNodeWithScript`, `LinkParserWithScript`, `UnlinkNodeFromScript`, `…Bulk`, `GetBaseNodesById`, `GetOrCreate…ById`, `GetFragmentNodesById`, `GetManagerFragmentNodesById`, `RemoveNodesByMappingKey`, `RemoveAllNodesLinkedWithScript`, `ClearIdKeyFromScriptLinkage`, `ClearNodeGuidFromScriptLinkage`, `GetNodeGuidsLinkedWithScript`, `GetAllNodeGuidsLinkedWithScript`, `ImportFileToJointManager`) | Removed. The node functions (`AddBaseNode`, `AddFragment`, `AddManagerFragment`, `RemoveNode`, `RemoveNodesByGuids`, `ResizeNode`, …) stay: the applier uses them | 2 |
| `FJointEdUtils` script functions (`ImportFileToJointManager`, `OpenJointScriptFileSelectionWindow`, …) | Removed or moved behind the operations | 2 |
| Re-import in the details customization (`Reimport_FJointScriptLinkerDataElement…`) | Removed | 2 |
| Joint Script Management tab, `SJointManagerImportingPopup`, thumbnail overlay | Removed in phase 2 (the overlay keeps only the Joint manager icon), rebuilt on the interface in phase 3 | 2, 3 |
| Joint Native `JSP_CSVTSVParser` | Removed (Joint Native repository) | 2 |
| `UJointScriptingLibrary` functions not in 4.2 (`ApplyTextFileToJointManager`, `ExportJointManagerToFile`, `GetTextFilePath`, `GetDefaultTextFilePath`, `GetDefaultTextFilePathForPackage`, `GetJointScriptsDirectory`, `LinkJointManagerToTextFile`, `SetLinkedTextFileReadOnly`, `IsLinkedTextFileReadOnly`, `GetLinkedTextFilePath`, `GetLinkedJointManagers`, `ReadDocumentFile`, `CreateTransientJointManager`) | Replaced by the operations of 4.2 (default paths become an argument default of `Export`/`Link`; the transient manager becomes internal) | 1, 2 |
| Commandlet `validate -compile`, `-out` | `validate` stays and always compiles (D11); `export -path=` writes where `-out` did. The other options keep their names. | 2 |
| Test `Joint.Editor.Scripting.ParserInstanceKeepsSavedOptions` | Replaced by the options test of 9.2 | 2 |
| `TextSource`, `bTextSourceReadOnly`, `JointTextSource` tag | Load conversion (5.7), removed | 4 |

Release notes list the removals and say that Script Linker links are dropped, not converted. The nodes that were imported stay in the assets.

### 7.1 Porting from the Joint Text API

For the users of 13: JointDSL, the VS Code extension, sjrk's projects and agent scripts.

| Today | After |
|---|---|
| `ExportJointManagerToText(M, Options, OutText)` | `ExportText(M, Options, OutText)`; `bIncludeLayout` in `FJointExportOptions` |
| `ExportJointManagerToFile(M, File, Options)` | `Export(M, File, Options)` |
| `ApplyTextToJointManager(M, Text, Options, OutPlan)` | `ApplyText(M, Text, Options)`; the plan is in the result |
| `ApplyTextFileToJointManager(M, File, Options, OutPlan)` | `Apply(M, File, Options)` |
| `FJointTextApplyOptions::bDryRun`, `bAllowAssetMismatch` | `FJointApplyOptions::bDryRun`, `bAllowAssetMismatch` |
| `FJointTextApplyOptions::bCompile` | Removed: an apply always compiles |
| `FJointTextExportOptions::bIncludeLayout` | `FJointExportOptions::bIncludeLayout` |
| `CreateJointManager`, `CompileJointManager`, `SaveJointManager` | `CreateManager`, `Compile`, `Save` |
| `CreateTransientJointManager` + `ApplyTextToJointManager` (to check a document without its asset) | `ApplyText`/`Apply` with `bDryRun` and `bCreateMissing` |
| `GetDefaultTextFilePath`, `GetDefaultTextFilePathForPackage`, `GetTextFilePath`, `GetLinkedTextFilePath` | `GetLink(M).File`; the "Which file" rule of 4.2 |
| `GetJointScriptsDirectory` | `GetScriptsDirectory` |
| `ExportCatalog(Directory)` | `WriteCatalog(Directory)` |
| `LinkJointManagerToTextFile(M, File, bExportIfMissing)` | `Link(M, File, Options)`; a missing file is written when the format can create it |
| `SetLinkedTextFileReadOnly`, `IsLinkedTextFileReadOnly` | `Link` again with `FJointLinkOptions::bReadOnly`; `GetLink(M).bReadOnly` |
| `SaveJointManager(M, bRequireCompileSuccess)` | `Save(M)`, which always compiles |
| `JointScriptErrorCodes::InvalidArgument`, `MissingGraph`, `TransientPackage`, `InvalidText`, `AssetMismatch`, `Unsupported`, `AssetExists` | `EJointScriptErrorCode::InvalidInput` |
| `JointScriptErrorCodes::FileReadFailed`, `FileWriteFailed` | `EJointScriptErrorCode::Environment` |
| `UnlinkJointManager` | `Unlink(M)` |
| `GetLinkedJointManagers` | `FindLinkedManagers("")` |
| `ReadDocumentFile` | Internal (`Read` of the `joint-text` format) |
| `FJointScriptResult::ErrorCode` (`FName`) | `EJointScriptErrorCode` |
| `UJointEdGraph::TextSource`, `bTextSourceReadOnly` | `FileLink` (converted on load) |
| Asset registry tag `JointTextSource` | `JointFileLink` (`JointTextSource` is no longer written) |
| Commandlet `validate [-compile]` | `validate` (always compiles) |
| Commandlet `export -out=`, `catalog -out=` | `export -path=`, `catalog -path=` |
| Report `version` 1 | `version` 2 (4.3) |
| Python `validate(document)` | `validate(document)`; also files and package paths |
| Python `linked_managers()` | `find_linked_managers()` |
| Python `linked_file(asset)`, `document_path(asset)`, `default_path(asset)` | `get_link(asset)`; `export(asset)` returns the file it wrote |
| Python `apply(…, rewrite=, compile=)` | `apply(…, write_back=)`; an apply always compiles |
| Python `save(asset, require_compile_success)` | `save(asset)` |
| Python `status(asset)` → `{in_sync, operations}` | `{state, in_sync, operations, messages}` |

## 8. Phases

Each phase is shippable. Its tests pass before the next phase starts.

### Phase 1: the link on the asset

- `FJointFileLink`, `UJointEdGraph::FileLink`, the `JointFileLink` tag, load conversion of `TextSource` (5.7).
- `UJointFileFormat` (with `FormatVersion`) and `UJointFileFormat_JointText` only; the format class and version stored on the link.
- The sync subsystem reads `FileLink`.
- Exit: all current tests pass; tests of 9.1.

### Phase 2: the interface, formats, JointDSL, removals

Steps (each builds and passes its tests):

- **2-A (done, not committed):** the operations, options, results and error codes of section 4 in C++/Blueprint, Python, the commandlet and `JointScript.ps1`; the tests and JointDSL ported to them.
- **2-B (done, 2026-12-07):** pipelines (5.3): conflict checks, node sources and `GetNodeSource`, format options (5.4), the format of a new unlinked file, and `Validate` (D11).
- **2-C (done, 2026-12-07):** dependencies and their hashes in the sync (5.5); the commandlet scans the extensions of every format; a file that is not linked is read by the format of its extension. Left for 2-E: JointDSL vocabulary files must not be scanned as documents.
- **2-D (done, 2026-12-07):** removal of the Script Linker (section 7), including `JSP_CSVTSVParser` (Joint Native) and the test `ParserInstanceKeepsSavedOptions`; the editor UI waits for phase 3.
- **2-E (done, 2026-12-07):** JointDSL as `UJointDslFormat`, its removals (D4, D6) and the relink script (6.3: `UJointDslLibrary::RelinkCompiledDocument(s)`, run headless by `Tools/relink_compiled_documents.py`, dry run unless `--apply`). Added to Joint: `FJointFormatResult::ErrorCode`, `UJointFileFormat::IsDocument` (folder searches skip vocabularies), and `FindLinkedManagers` completes the asset registry scan in commandlets. In CookingGame the dry run relinks all seven `DM_*`; `status -All` now also reads the sample `.jdsl` files of `JointScripts/JointScriptTesting`, which fail on the broken sample Blueprint classes (not part of this plan).
- **2-F (out of scope, D12):** the VS Code extension, the CookingGame documents, and relinking the `DM_*` Joint managers. Left to their owners: the relink script (6.3) is ready, and its dry run passes for the seven `DM_*`. The seven `DM_*` were relinked on 2026-12-08, before phase 4 removed the `TextSource` conversion (the user's choice); the VS Code extension and the other CookingGame documents stay with their owners.

Scope:

- First, port the current tests to the new operations without losing an assertion (9).
- The operations, options and result of section 4 in C++/Blueprint, Python and the commandlet; the pipelines of 5.3; format options (5.4); dependencies in the sync (5.5).
- All removals of section 7 marked phase 2, in the same change set as their replacements.
- JointDSL: `UJointDslFormat`, the relink script (6.3); removal of `UJointDslSubsystem`, the `JointDsl` commandlet and `JointDsl.ps1` (D4, 6.5) and of the compiled documents (D6).
- Exit: tests of 9.2 and 9.3; CookingGame `status -linked` reports every linked Joint manager in sync.

### Phase 3: editor UI

- Joint Script Management tab, import popup, asset menu and thumbnail overlay on the interface (5.6).
- Exit: tests of 9.4; a manual check with a `.joint.json` and a `.jdsl` link.
- **Implemented (2026-12-08, `Private/Editor/FileLink/`):**
  - The **File Links** sub tab of the Joint Management window (`SJointFileLinksTab`): the rows come from the asset registry (`FindLinkedManagers`) and refresh on asset registry events; Check (`Status`) and Check All show the state, messages, plan and dependencies; each row has Apply… (dry run preview, then one unsaved undo step), Export (asks before overwriting on a conflict), Link… (another file or format), Unlink (asks, then saves), Open and Find; Import File… at the top.
  - `SJointFileLinkDialog` for Link, Import and Export: a file (typed or picked), the formats that read its extension first (preselected when there is one; the link's format for its own file), Read only or Overwrite, Dry Run (Import, Export). Link and Import save the Joint manager.
  - Asset menu (section "Joint File Link"): Link to File…, Export to File… (one asset); Apply Linked File…, Open Linked File, Unlink File (linked assets).
  - Graph editor: the node's link indicator shows file, line, format and version; node menu "Open Source" opens the file at the node's position in the project's source code editor (`ISourceCodeAccessor::OpenFileAtLine`), else with the application of its type.
  - Thumbnail overlay: a link icon with file and format from the `JointFileLink` tag; it no longer loads the asset.
  - Needed by the import dialog: `FJointApplyOptions::Format` (the format of a file that isn't linked; commandlet `apply -format=`, Python `apply(..., format=)`).
  - Later (2026-12-08): the tab uses Joint's widgets (`SJointOutlineButton`: labeled buttons in the header and the actions bar, icon buttons in the rows, a state icon); the tool menu `JointEditor.FileLinks.Toolbar` is replaced by `FJointFileLinkActions` (5.6), which also fills the "Joint Files" section of the Content Browser folder menu and the asset menu of linked Joint managers. The "Joint File Link" section of the asset menu moved from the legacy `FJointManagerActions::GetActions` to a tool menu section of `ContentBrowser.AssetContextMenu.JointManager`: the Content Browser runs `GetActions` inside its own section, where `BeginSection` asserted (right click on a Joint manager stopped the editor). The section reads the links from the asset registry tags (or the loaded Joint managers) and loads the Joint managers only when an entry runs.

### Phase 4: clean up

- Remove the `TextSource` conversion and the `JointTextSource` tag, after the linked assets were saved once.
- **Done (2026-12-08):** `UJointEdGraph::TextSource_DEPRECATED`, `bTextSourceReadOnly_DEPRECATED`, the `PostLoad` conversion and the `JointTextSource` tag are removed; the test `Links.UpgradeTextSource` goes with them, and `Links.RegistryTag` checks that the old tag is no longer written. An asset saved with the old link and never saved since phase 1 loses its link: open and save it once with a phase 1–3 version first. In CookingGame the seven `DM_*` were relinked to their `.jdsl` files first (6.3), which saved them with `FileLink`.
- Update the documents of section 13.

## 9. Tests

In phase 2, the current `Joint.Editor.Scripting.*` tests are first ported to the operations of 4.2 mechanically, keeping every assertion, before any behavior changes. This keeps the regressions of PR #41: failures change nothing, a dry run compile keeps the undo history and the files byte for byte, ownership transfer, and the text key rules. Each guarantee of 4.1 has at least one test.

### 9.1 Phase 1

- `Links.UpgradeTextSource`: an asset with `TextSource` and `bTextSourceReadOnly` loads as a link with the same file and read only state.
- `Links.RegistryTag`: the tag describes the link of a saved asset.
- `Links.FormatStored`: a link made without a format stores the only matching format and its version; the extension is not used afterwards.
- `Links.AmbiguousExtension`: with two formats for one extension, `Link` without a format fails and lists both; with a format, it links that one.

### 9.2 Phase 2 (Joint)

A test format in `JointScriptingTestTypes.h` (one line per node, with an `include` line) stands in for an external language.

- `Interface.CheckedBeforeChange`: a format error, an unknown class, a bad value and a denied attachment each change nothing and report every error.
- `Interface.Atomic`: a compile error reverts the apply; the link and the file are unchanged.
- `Interface.StableIdentity`: ids, guids and text keys survive export → apply → export.
- `Interface.NoSilentOverwrite`: `Export` refuses a file changed since the last sync, a file that isn't a document of the Joint manager, and (even with `bOverwrite`) a file linked to another Joint manager.
- `Interface.Validate`: a compile error fails with `CompileFailed`; a valid document plans; the asset, the file, the package state, the node sources and the sync record are unchanged; a missing Joint manager is checked without being created.
- `Interface.DryRun`: every changing operation with `bDryRun` returns a plan, compiles, and leaves the asset, the files and the undo history byte-identical; with `bCreateMissing` it works without the asset.
- `Interface.WriteBack`: an apply writes the decided guids and text keys back to a writable file, not with `bWriteBack` off, and never to a read only one.
- `Interface.DefaultFile`: an unlinked Joint manager exports, applies and reports status with its default document.
- `Interface.SameResult`: the commandlet report and the library result of the same apply are equal.
- `Formats.ReadOnlyWhenCreateOnly`: a `CreateOnly` format is never written on save, and `Export` to a new file uses `Write` with `bNewFile`.
- `Formats.SourcePositions`: a format error keeps its file and line.
- `Formats.Dependencies`: changing an included file applies the link again; `Status` reports drift when only a dependency changed; a change that keeps the document is in sync; a removed dependency is a change.
- `Formats.UnlinkedFileFormat`: a file that is not linked is read by the only format of its extension; several or none are refused.
- `Formats.OptionsDiffOnly`: only changed options are stored, and they are restored before `Read`; a property that is not an option is refused. `Export` to an unlinked file follows the format rules of 4.2.
- `Formats.SameExtensionTwoFormats`: two Joint managers link files of the same extension with different formats; each is always read by its own.
- `Formats.VersionChangeNotSilent`: after a format raises `CompatibleSinceVersion` above a link's version, the sync doesn't apply, `Status` reports `FormatChanged`, and `Apply` with `bAcceptFormatChange` applies and records the version.
- `Formats.MissingFormatClass`: a link whose format class is missing reads and writes nothing, and reports `Environment`.
- `Formats.CompatibleVersion`: a raised `FormatVersion` with an unchanged `CompatibleSinceVersion` applies and updates the recorded version.
- `Links.OneManagerPerFile`: linking a file held by another Joint manager fails; renaming the holder keeps the link.
- `Sync.ReadOnlySaveCopy`: saving a Joint manager that differs from its read only file warns and writes the copy under `Saved/JointText/Exports`.
- `Sources.RecordedOnApply`: created and changed nodes record file, format, version and the `SourceMap` position; nodes made in the editor have none.

### 9.3 Phase 2 (JointDSL)

- A `.jdsl` link applies, reports compile errors with positions, and is read only.
- Changing a vocabulary applies every Joint manager whose file imports it.
- `Export` to a new `.jdsl` file decompiles; the file applies back to the same Joint manager.
- The relink script keeps ids, guids and text keys, and refuses a file that doesn't match its asset.

### 9.4 Phase 3

- `Ui.ListsWithoutLoading`: the File Links tab lists a saved link of an unloaded Joint manager from the asset registry, and the Joint manager is still unloaded after (done).
- `Ui.AssetMenu`: the legacy asset actions run inside an open section, and the tool menu has the "Joint File Link" section with its entries for a linked Joint manager (done).
- `Ui.PluginActions`: the actions of a plugin are listed by place, filtered by the format of a link (a child format matches), Joint's first; the same name replaces an action, `UnregisterOwner` removes them, and each change is announced (done).

## 10. Risks

| Risk | Effect | Mitigation |
|---|---|---|
| A format that runs an external tool (Python) is slow or missing | Apply fails or waits | `Read` reports a missing tool as an `Environment` error; the sync debounces changes, as today |
| A dependency outside the watched directories changes | Stale Joint manager in the editor | Dependencies are hashed, so `Status` still reports drift |
| Projects that used the CSV/TSV parser or custom parsers | Their links and parsers stop working | Release notes; the imported nodes stay in the assets; a custom parser becomes a format with `Read` |
| One large change set in phase 2 | Hard to review | Split into commits per area (interface, formats, removals, JointDSL), each building and passing tests |
| Removing `UJointDslSubsystem` before dependencies are watched | Vocabulary changes not applied | Same change set as dependency watching, behind the 9.3 tests |
| A Joint update raises the built-in format's version | Every link stops with `FormatChanged` | `CompatibleSinceVersion`; changes of `Write` never raise `FormatVersion` (5.1) |
| Users of the Joint Text API outside this repository | Broken builds and scripts | Porting table (7.1), report `version` 2, unchanged option names (D9); the result is shown through the commits of phase 2 (D10) |
| Porting the tests loses a regression check | A fixed bug returns | Tests are ported first, assertion by assertion (9) |

## 11. Decisions

| Id | Question | Decision |
|---|---|---|
| D1 | Migrate Script Linker links and the CSV/TSV parser? | **No.** Removed (section 7). |
| D2 | Which format does the design follow first? | **JointDSL** (section 6). |
| D3 | Keep legacy parser functions or names? | **No.** `UJointScriptParser` becomes `UJointFileFormat`; `HandleImporting`/`ParseTextData` are replaced by `Read` and the apply pipeline. |
| D8 | How is the format of a file decided? | **By the link, exactly:** format class + `FormatVersion`, stored when linking. The extension only proposes candidates. Several formats and versions can read the same kind of file, and a version change is never applied silently. Every node records its source. |
| D9 | Keep the command line names? | **Yes:** `-Path`, `-Asset`, `-DryRun`, `-Create`, `-Linked`, `-All`, `-Under`, `-NoExport`, `-NoLayout`, `-Root` stay; only `-Compile` and `-Out` go. `validate` stays as its own operation (D11). |
| D10 | When are sjrk and the other users of 7.1 told? | **After the work:** phase 2 proceeds first, and the result is shown through its commits, with the porting table (2026-12-07). |
| D11 | Behaviors decided while building 2-A (confirmed 2026-12-07) | `Save` always compiles. A dry run applies, compiles and restores in one transaction (undo history kept). `Link` sets the read only mode from its options every time. Write back only after a saved apply. `Status` only plans and records an in sync file. Messages keep `NodeGuid` (with `File`, `Line`, `Column`) instead of a node id. The commandlet's changing operations always save (no `-save`). Added at the review: `Validate`, which only checks and compiles (no apply, save, write or sync record). |
| D4 | Keep `JointDsl.ps1` and the `JointDsl` commandlet? | **No:** both are removed. What every format needs moves to Joint (6.5); operations that need no engine stay in `joint_dsl.py`. |
| D5 | Keep JointScriptLanguage (`.joint`, tree-sitter grammar)? | **Ignored** (2026-12-07): an old project, not used. JointDSL is the only language; nothing is taken from JointScriptLanguage, and this plan does no work on it. |
| D6 | Keep the compiled `.joint.json` of a `.jdsl` file? | **No:** not written at all, not even as an option. `joint_dsl.py compile` prints it for debugging. |
| D12 | What does this plan change outside Joint and JointDSL? (2026-12-07) | **Nothing:** the work is on Joint itself (and JointDSL as its reference format). The VS Code extension, the CookingGame documents and the CookingGame assets (`DM_*` relink) are updated by their owners, with the porting table (7.1) and the relink script (6.3). |
| D7 | Should Joint ship a public sample format, since JointDSL is private? | **Not now:** the test formats of the tests (9.1, 9.2) are the examples. |

## 12. Deferred: sections and partial scope

Not scheduled: JointDSL needs neither. The interface keeps room for them.

- **Sections** (one file, several Joint managers): a link gets a `Section`; a format lists sections; each Joint manager links to one section. A link stays one file section ↔ one Joint manager.
- **Partial scope** (a file that owns part of a graph): a link gets a `Scope`; a node records the link that created it; an apply changes only owned nodes, keeps links to other nodes, and refers to them by guid. A partial link is always read only.

## 13. Documents and users to update

Documents:

- `Docs/JointTextFormat.md`: links, formats, the interface.
- `Docs/JointAgentGuide.md`: the operations; the route table.
- `Tools/README.md`: commandlet operations and options.
- The online guide "Importing External Files As Joint Manager": replaced by a guide to file links and formats.
- JointDSL `README.md` (its language document was replaced by the design `Docs/JointDslGrammar.md` on 2026-12-10).

Users of the current API (updated in phase 2):

- JointDSL: `JointDslLibrary.cpp`, `JointDslCommandlet.cpp`, `JointDslCompiler.cpp`, `JointDslSubsystem.cpp`, `Tests/JointDslTests.cpp`.
- CookingGame: `.agent/CGGAME_ARCHITECTURE.md`, `Plugins/Developer/CGAgentToolkit/Docs/Catalog/external.md`.
- VS Code extension (`JointScriptVSCodeExtension`): `src/engine/runner.ts` and `commands.ts` call `JointScript.ps1` and `JointDsl.ps1` (`status`, `apply`, `link`, `unlink`, `catalog` with `-Path`, `-Asset`, `-DryRun`, `-Create`, `-Linked`, `-All`) and read the report. `.jdsl` files move to `JointScript.ps1` (D4), and the report to `version` 2.
- sjrk's projects: not known here; the porting table (7.1) is for them.

## 14. Appendix: current code

| Area | Files |
|---|---|
| Script Linker data | `Public/Editor/Script/JointScriptLinker.h`, `Private/Editor/Script/JointScriptLinker.cpp`, `Public/Editor/Script/JointScriptSettings.h` |
| Parsers | `Public/Asset/JointScriptParser.h`, `Private/Asset/JointScriptParser.cpp`, `Private/Asset/Factory/JointScriptParserFactory.cpp`, `Private/Asset/Action/JointScriptParserActions.cpp`, Joint Native `Content/ScriptParser/JSP_CSVTSVParser` |
| Script Linker API | `Public/JointEditorFunctionLibrary.h`, `Public/Editor/JointEdUtils.h` |
| Script Linker UI | `Private/Editor/Management/JointManagementTabs.cpp`, `Private/Editor/Slate/EditorWidget/SJointManagerImportingPopup.cpp`, `Private/Editor/Toolkit/JointEdGraphNodesCustomization.cpp`, `Private/Asset/Action/JointManagerActions.cpp` |
| Node source | `UJointEdGraphNode::ExternalSourceEntry` (`Public/Node/JointEdGraphNode.h`) |
| Text link data | `UJointEdGraph::TextSource`, `bTextSourceReadOnly`, `NodeTextIds` (`Public/Editor/Graph/JointEdGraph.h`) |
| Text pipeline | `Private/Editor/Text/` (`JointTextReader`, `JointTextApplier`, `JointTextWriter`, `JointPropertyCodec`, `JointCatalogExporter`) |
| Text sync | `Private/Editor/Text/JointTextSync.*`, `JointTextSyncSubsystem.*` |
| Text API and commandlet | `Public/Editor/Script/JointScriptingLibrary.h`, `Public/Editor/Script/JointScriptingTypes.h`, `Private/Commandlets/JointScriptCommandlet.cpp`, `Tools/JointScript.ps1`, `Content/Python/joint_scripting` |
| Tests | `Private/Tests/JointScriptingTests.cpp`, `JointTextApplyTests.cpp`, `JointTextSyncTests.cpp`, `JointScriptingTestTypes.h` |
| JointDSL (`Unreal-Joint-DSL`) | `Source/JointDSL/Public/JointDslLibrary.h`, `JointDslSubsystem.h`, `Private/JointDslCompiler.*`, `JointDslCommandlet.*`, `Tools/joint_dsl.py`, `Tools/JointDsl.ps1`, `Docs/` (the language document then; now the design `Docs/JointDslGrammar.md`) |
