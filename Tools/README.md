# Joint text scripting tools

These tools read, write and check Joint manager graphs as text documents (`*.joint.json`, format `joint-text` v1), without the editor UI. They are meant for scripts and coding agents.

Start with the [agent guide](../Docs/JointAgentGuide.md). The format is specified in [JointTextFormat.md](../Docs/JointTextFormat.md).

| Tool | Runs on | Use it to |
|---|---|---|
| `joint_text.py` | Python 3, standard library only. No engine needed. | Look up node classes, write a new document, validate documents, normalize formatting |
| `JointScript.ps1` | PowerShell, runs the `JointScript` commandlet of the engine | Create and compile assets, export them to files, apply files to them, check for drift, link them, write the catalog |
| `joint_scripting` (`Content/Python`) | The editor's Python | Do the same from a script inside a running editor |

Documents live in `<Project>/JointScripts/`, at the asset's package path: `/Game/Narrative/JM_Greeting` → `JointScripts/Game/Narrative/JM_Greeting.joint.json`.
A linked asset uses its linked file instead (see below). The catalog of node classes is in `JointScripts/_schema/`.

## Linking an asset to its document (text first)

Link an asset when its document should be the source of truth: `JointScript.ps1 -Op link -Asset /Game/Narrative/JM_Greeting`, or `js.link(...)` in the editor.

- The link is stored in the asset with the exact format that reads the file and that format's version. Save the asset to keep it. The file is stored relative to the project, never as a path of one machine:
  - inside the project: `JointScripts/Game/Narrative/JM_Greeting.joint.json`;
  - inside a plugin: `{Plugin:MyPlugin}/Scripts/JM_Greeting.joint.json`;
  - inside a file root, a folder outside the project that the project declares in **Project Settings > Joint > Joint File Roots**: `{Dialogue}/Act1/JM_Intro.joint.json`. Each machine sets where the folder is in **Editor Preferences > Joint > Joint File Roots**, or the root's default folder is used. `-JointRoot Dialogue=D:\Dialogue` and the environment variable `JOINT_ROOT_DIALOGUE` set it for one run (build servers). The deepest root that contains the file is used.
  - A file outside all of them can't be linked.
- The format is the one given with `-Format` (a class path), or the only format whose extensions match the file. Several matches fail and list them. The extension is never used to choose the format again: a linked file is always read and written by the format on its link.
- When the format's version is no longer compatible with the version on the link, `apply` and `status` report `FormatChanged`. Review the file, then apply it with `-AcceptFormat` to record the new version.
- Linking writes the file from the asset when it doesn't exist and the format can create it. An existing document is neither overwritten nor applied. When it differs from the asset, linking warns about it.
- While the editor is open:
  - When a linked document changes on disk, the editor applies it to the asset. The apply is one undo step, and the asset is not saved.
  - If the asset has unsaved changes, its current state is first written to `Saved/JointText/Backup/`.
  - When a linked asset is saved, it is exported to its document first. If the document has changes that are not in the asset, it is not overwritten, and the editor shows a notification instead.
  - When the editor starts, the linked documents that changed since their assets were saved with them (ex, after a pull) are compared with their assets. The ones that differ are listed in one notification, with **Apply** and **Show**. Nothing is applied without asking.
- The asset records what it was saved in sync with: the hash of its document and of the files the format read with it (`FJointFileLink::SyncedHash`, `SyncedDependencies`, and the `JointFileSync` asset registry tag). The record is written only when the asset is saved and holds what its document holds, so it travels with the asset through source control. Commit a document and its saved asset together.
- `Saved/JointText/SyncState.json` mirrors those records for tools outside the engine (the VS Code extension reads it). It is local to the machine. Don't commit it.
- With the editor closed, use `-Op apply -Linked` and `-Op status -Linked`.
- Keep the documents' line ends stable with `*.joint.json text eol=lf` in `.gitattributes`.

## Workflow for a new or changed graph

1. If node classes or gameplay tags changed since the last catalog, write the catalog again: `JointScript.ps1 -Op catalog`.
2. Find the classes and their properties:
   ```
   python joint_text.py classes --kind fragment --filter text
   python joint_text.py describe DF_Text
   ```
3. Write the document. Start from `python joint_text.py new /Game/Narrative/JM_Greeting --out <file>`, or export an existing asset and edit it.
4. Check it without the engine: `python joint_text.py validate <file>`.
5. Check it with the engine. This also checks the attach and compile rules that node classes implement, and changes nothing: `JointScript.ps1 -Op validate -Path <file>`.
6. Apply it: `JointScript.ps1 -Op apply -Path <file>`. Add `-Create` when the asset doesn't exist yet. The asset is saved only when the apply and the compile succeed. The document is then rewritten in its canonical form, which adds the decided guids and text keys.

## Writing documents

- Give every node an `id` that is unique in the document. `guid` and `layout` can be left out: guids are derived from the asset and the id, and nodes without a layout are placed automatically.
- A text value can be a plain string: `"Text": "Hello"`. The apply gives it a text key, and keeps that key when only the source string changes later.
- `props` only lists the values that differ from the class defaults. `describe` shows each default after `=` (the catalog's `default`).
- `describe` shows the whole class and property comments: the catalog's `description` is their first line, `details` the whole comment when it has more. What a node does while it plays is usually after the first line.
- A link names the node that owns the pin. For a pin that a fragment provides, that is the fragment's id. `describe` and the catalog list the pins a node has when it is placed. Some nodes add pins from their properties.
- A node pointer property can accept only some exact classes. `describe` shows this as `accepts only`.
- The manager node `{"id": "manager", "kind": "manager"}` must stay in the root graph. The Joint manager's own properties go in the document's `props`.

## `joint_text.py`

```
python joint_text.py [--catalog FILE] validate FILE... [--json]
python joint_text.py [--catalog FILE] format FILE... [--check]
python joint_text.py [--catalog FILE] classes [--kind base|fragment] [--filter TEXT]
python joint_text.py [--catalog FILE] describe CLASS [--all] [--json]
python joint_text.py new ASSET [--out FILE] [--force]
```

The catalog is found by walking up from the document, or from the current directory. Exit codes: 0 = success, 1 = validation errors or files to format, 3 = environment error.

What only the engine can check: attach and compile rules that node classes implement in code, whether gameplay tags are registered, whether referenced assets exist, and pins that nodes create from their property values.

In Git Bash, set `MSYS_NO_PATHCONV=1`. Otherwise Git Bash converts package paths such as `/Game/...` into file paths.

## `JointScript.ps1`

```
JointScript.ps1 -Op create|compile|export|apply|validate|status|catalog|link|unlink [-EngineRoot DIR] [-Project FILE]
                [-Asset PKG[]] [-Path FILE_OR_DIR[]] [-Linked] [-All] [-Under PKG[]]
                [-DryRun] [-Create] [-AllowMismatch] [-AcceptFormat] [-NoExport] [-NoLayout] [-Format CLASS] [-ReadOnly] [-Force]
                [-Root DIR] [-Report FILE] [-ShowLog]
```

| Op | Targets | Does |
|---|---|---|
| `create` | `-Asset` | Creates empty Joint managers and saves them. |
| `compile` | `-Asset`, `-Linked`, or `-All` (every Joint manager, `-Under` limits the package roots) | Compiles and reports the compile messages. Nothing is saved. |
| `export` | same as `compile` (`-Path` for a single asset) | Writes the files. A linked file is written by its format; assets linked read only are skipped. A file is not touched when its content is the same. `-DryRun` only checks. Never overwrites silently: a file linked to another asset is refused; a linked file with changes the asset doesn't have, and an existing file that isn't a document of the asset, are refused unless `-Force`. `-Format` gives the format of a file that isn't linked (default: joint-text for `.json`, else the only format of the extension). |
| `apply` | `-Path` (files or folders: the files whose extensions a format reads), `-Asset` (their files), `-Linked`, or `-All` (every document under the root) | Applies, compiles, saves the managers that succeeded, and writes their canonical documents back. `-DryRun` applies, compiles and restores. `-Create` creates missing assets. `-NoExport` skips the write back. `-Format` gives the format of files that aren't linked (default: joint-text for `.json`, else the only format of the extension). |
| `validate` | same as `apply` | Checks and compiles each file against its asset, and changes nothing: nothing is applied, saved, written or recorded. A missing asset is checked against an empty one. Reports `valid` with the planned operations. |
| `status` | same as `apply` | Reports the state of each file against its asset: `inSync`, `drift`, `missingFile`, `assetMissing` or `formatChanged`. Anything but `inSync` exits with 1. |
| `catalog` | — (`-Path` for the directory) | Writes `joint-catalog.json` (node classes, structs, enums, registered gameplay tags) and `joint-text.schema.json`. |
| `link` / `unlink` | `-Asset` (`-Path` for a single asset) | Links the assets to their files, or removes the links, and saves the assets. `link -Format`: the format class. `link -ReadOnly`: the files are never written from the assets. |

`-Linked` targets the linked assets (compile, export) or their files (apply, status). The file of an `-Asset` is its linked file when it is linked, else its default document.

- `-EngineRoot` defaults to `$env:UE_ENGINE_ROOT`. `-Project` defaults to the first `.uproject` found from the current directory upward.
- `-Root` uses another folder instead of `JointScripts`. It is useful for tests and CI.
- `create`, `apply` without `-DryRun`, `link` and `unlink` are refused while an editor has the same project open, because both would save the same packages. In the editor, linked files are applied when they change, and the editor's Python has the same operations.
- `-JointRoot Name=Folder` (repeatable) sets the folder of a file root for the run. A file under a root that has no folder fails with `RootMissing`, and nothing is read or written.
- Exit codes: 0 = success, 1 = invalid input, drift or format change, 2 = apply, compile or save failure, 3 = environment error or a missing file root.
- The JSON report goes to `-Report`, or by default to `Saved/JointScript/<op>-<time>.json`. It has one entry per file or asset, with `file`, `storedPath` (the file as a link stores it) and its `root`, `status`, `errorCode` (the `EJointScriptErrorCode` name), `state` (status), the link's `format`, `messages` (with `file`, `line` and `column` when the format reports a position), the `dependencies` the format read, and the planned `operations`. The wrapper returns the report's `exitCode`. The engine replaces exit code 0 with 1 when anything else logged an error during the run, so don't rely on the raw process exit code.

The commandlet can also be run directly: `UnrealEditor-Cmd.exe <Project>.uproject -run=JointScript -op=<op> ...` with the same options in lower case (`-asset=`, `-path=`, `-linked`, `-all`, `-under=`, `-dryrun`, `-create`, `-allowmismatch`, `-acceptformat`, `-noexport`, `-nolayout`, `-format=`, `-readonly`, `-force`, `-root=`, `-report=`, `-JointRoot=<Name>=<Folder>`).

## Calls by name: every function of the scripting libraries

The operations above are shortcuts. Every function of the Joint scripting libraries is reached by name from the commandlet and from Python, with the same JSON contract (`FJointScriptCall`):
`UJointScriptingLibrary` (documents, links, file roots, catalog), `UJointEditorFunctionLibrary` (graph editing: nodes, fragments, pins, positions), and the libraries of other plugins
that mark their class `UCLASS(meta=(JointScriptable))`. A function added to one of them is reached everywhere at once (C++, Blueprint, Python, commandlet).

```
JointScript.ps1 -List [-Filter Root]                                   # functions, parameters (name, type, direction, default), descriptions
JointScript.ps1 -Call DeclareFileRoot -Arguments @{ Root = 'Dialogue'; DefaultFolder = '../Dialogue'; Description = 'The dialogue repository' }
JointScript.ps1 -Call ExportText -ArgumentsFile args.json
JointScript.ps1 -Batch steps.json [-Continue] [-NoSave]
```

A batch file is a JSON array of steps. `{"$ref": "<as>"}` is the return value of an earlier step, `{"$ref": "<as>.<output>"}` one of its outputs:

```json
[
  {"call": "CreateManager", "args": {"PackagePath": "/Game/Narrative/JM_New"}, "as": "manager"},
  {"call": "AddBaseNode", "args": {"TargetJointManager": {"$ref": "manager"}, "NodeClass": "JN_Foundation", "NodePosition": {"X": 300, "Y": 0}}, "as": "node"},
  {"call": "AddFragment", "args": {"TargetJointManager": {"$ref": "manager"}, "ParentEdNode": {"$ref": "node"}, "NodeClass": "DF_Break"}}
]
```

- Arguments are a JSON object by parameter name (case is ignored). A missing argument takes its default, or null for an object; an unknown one fails the call.
- Objects: a path (`/Game/X/JM_A`, or a sub-object path a call returned), `{"$object": path}`, or a node of a Joint manager by guid: `{"manager": "/Game/X/JM_A", "node": "<guid>"}`.
  Classes: a path (`/Script/Joint.JN_Foundation`, `/Game/Nodes/BP_Line` for a Blueprint) or a name (`JN_Foundation`).
- Returned objects are `{"$object": path, "class": name, "nodeGuid": guid}`, which can be passed back as they are.
- The Joint managers the calls changed are saved after the calls (saving compiles them), unless `-NoSave`. The report lists them under `saved`.
- A call that returns an `FJointScriptResult` exits with the code of that result; a wrong function or argument exits with 3.
- The commandlet directly: `-run=JointScript -call=<function> -argsfile=<file.json>`, `-batch=<file.json>`, `-list[=<text>]`, `-nosave`, `-continue`, `-report=<file.json>`.
  `-args=<json>` works too, but command lines often drop the quotes of JSON: prefer a file.

Functions for graph edits that a document is too large for, and for node classes (all reached by `-call`, `js.call`, C++ and Blueprint):

| Function | Does |
|---|---|
| `GetNodePins(Node)` | The pins of a node with the pins they are linked to, named as documents name them (`Out`, `Option#1`). A fragment's pins are its own. |
| `LinkNodes(From, FromPin, To, ToPin)`, `UnlinkNodes(...)` | Link or unlink an output pin and an input pin of the same graph, by pin name. The graph's rules decide, as in the editor. Already linked (or not linked) is a success. |
| `GetMissingNodeClasses([Manager])` | The node classes that nodes were saved with and that can't be loaded (removed, renamed or moved), with the managers and the node count. Loads every manager when none is given. |
| `RedirectNodeClass(OldClass, NewClass)` | A project redirect (Joint editor settings) for a renamed or moved class: the nodes keep their values and guids. Managers already loaded need a restart (or a new commandlet run). |
| `ReplaceNodeClass(Manager, OldClass, NewClass)` | Give the nodes of a class in one manager another class now: shared property values, guid, links and fragments are kept. Nodes of a class that can't be loaded get the defaults and a new guid. |

```json
[
  {"call": "GetMissingNodeClasses", "as": "missing"},
  {"call": "RedirectNodeClass", "args": {"OldClass": "/Script/MyModule.JN_OldLine", "NewClass": "JN_Line"}}
]
```

In Python: `js.call("AddBaseNode", TargetJointManager="/Game/X/JM_A", NodeClass="JN_Foundation", NodePosition={"X": 0, "Y": 0})` returns the outputs as a dict (nothing is saved:
`js.save(...)`), and `js.callable_functions()` lists the functions.

## `joint_scripting` (editor Python)

```python
import joint_scripting as js

js.export("/Game/Narrative/JM_Greeting")              # writes its linked file, else the default document; returns the path
js.validate("/Game/Narrative/JM_Greeting")            # check and compile its file (or a dict, JSON or file); changes nothing
plan = js.apply(document_dict, dry_run=True)          # returns {"asset", "operations", "messages", "created"}
js.apply("/Game/Narrative/JM_Greeting")               # applies its file, saves, writes the canonical document back
js.apply(document_dict, create=True, save=False)
js.status("/Game/Narrative/JM_Greeting")              # {"state", "in_sync", "operations", "messages"}
js.link("/Game/Narrative/JM_Greeting")                # links to the default document and saves; js.unlink(...)
js.get_link("/Game/Narrative/JM_Greeting")            # {"file", "format", "format_version", "format_options", "read_only"}
js.find_linked_managers()                             # {package: file} of the saved linked assets
js.get_node_record("/Game/Narrative/JM_Greeting", guid)  # {"id", "file", "format", "format_version", "line", "column", "meta"} or None
js.export(asset, "Docs/greeting.joint.json", overwrite=True)  # format=, overwrite= for files that aren't linked
js.catalog()
js.file_roots()                                       # [{"name", "folder", "source", "state", ...}]; js.resolve("{Dialogue}/a.jdsl")
js.declare_root("Dialogue", "../Dialogue", "The dialogue repository")  # project settings (commit Config/DefaultJointEditorSettings.ini)
js.set_root_folder("Dialogue", "D:/Dialogue")         # this machine; js.remove_root(...), js.add_root_alias("Dialogue", "OldName")
js.call("AddBaseNode", TargetJointManager=asset, NodeClass="JN_Foundation", NodePosition={"X": 0, "Y": 0})  # any library function by name
js.callable_functions()                               # what js.call and the commandlet's -call reach
```

Failures raise `js.JointScriptError` with `code` (the `EJointScriptErrorCode` name), `messages` and `plan`. Each apply is one undo step.
