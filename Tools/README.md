# Joint text scripting tools

These tools read, write and check Joint manager graphs as text documents (`*.joint.json`, format `joint-text` v1), without the editor UI. They are meant for scripts and coding agents.

Start with the [agent guide](../Docs/JointAgentGuide.md). The format is specified in [JointTextFormat.md](../Docs/JointTextFormat.md).

| Tool | Runs on | Use it to |
|---|---|---|
| `joint_text.py` | Python 3, standard library only. No engine needed. | Look up node classes, write a new document, validate documents, normalize formatting |
| `JointScript.ps1` | PowerShell, runs the `JointScript` commandlet of the engine | Export assets to text, apply text to assets, check for drift, write the catalog |
| `joint_scripting` (`Content/Python`) | The editor's Python | Do the same from a script inside a running editor |

Documents live in `<Project>/JointScripts/`, at the asset's package path: `/Game/Narrative/JM_Greeting` → `JointScripts/Game/Narrative/JM_Greeting.joint.json`.
A linked asset uses its linked document instead (see below). The catalog of node classes is in `JointScripts/_schema/`.

## Linking an asset to its document (text first)

Link an asset when its document should be the source of truth: `JointScript.ps1 -Op link -Asset /Game/Narrative/JM_Greeting`, or `js.link(...)` in the editor.

- The link is stored in the asset, as a path relative to the project. Save the asset to keep it. The document must be inside the project.
- Linking exports the asset when the document doesn't exist. An existing document is neither overwritten nor applied. When it differs from the asset, linking warns about it.
- While the editor is open:
  - When a linked document changes on disk, the editor applies it to the asset. The apply is one undo step, and the asset is not saved.
  - If the asset has unsaved changes, its current state is first written to `Saved/JointText/Backup/`.
  - When a linked asset is saved, it is exported to its document. If the document has changes that are not in the asset, it is not overwritten, and the editor shows a notification instead.
- `Saved/JointText/SyncState.json` records what was last synced for each linked document. It is local to the machine. Don't commit it.
- With the editor closed, use `-Op apply -Linked` and `-Op status -Linked`.
- Keep the documents' line ends stable with `*.joint.json text eol=lf` in `.gitattributes`.

## Workflow for a new or changed graph

1. If node classes changed since the last catalog, write the catalog again: `JointScript.ps1 -Op catalog`.
2. Find the classes and their properties:
   ```
   python joint_text.py classes --kind fragment --filter text
   python joint_text.py describe DF_Text
   ```
3. Write the document. Start from `python joint_text.py new /Game/Narrative/JM_Greeting --out <file>`, or export an existing asset and edit it.
4. Check it without the engine: `python joint_text.py validate <file>`.
5. Check it with the engine. This also checks the attach and compile rules that node classes implement: `JointScript.ps1 -Op validate -Compile -Path <file>`.
6. Apply it: `JointScript.ps1 -Op apply -Path <file>`. Add `-Create` when the asset doesn't exist yet. The asset is saved only when the apply and the compile succeed. The document is then rewritten in its canonical form, which adds the decided guids and text keys.

## Writing documents

- Give every node an `id` that is unique in the document. `guid` and `layout` can be left out: guids are derived from the asset and the id, and nodes without a layout are placed automatically.
- A text value can be a plain string: `"Text": "Hello"`. The apply gives it a text key, and keeps that key when only the source string changes later.
- `props` only lists the values that differ from the class defaults.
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
JointScript.ps1 -Op export|apply|validate|status|catalog|link|unlink [-EngineRoot DIR] [-Project FILE]
                [-Asset PKG[]] [-Path FILE_OR_DIR[]] [-Linked] [-All] [-Under PKG[]]
                [-DryRun] [-Create] [-Compile] [-NoExport] [-NoLayout] [-ReadOnly] [-Out PATH] [-Root DIR] [-Report FILE] [-ShowLog]
```

| Op | Targets | Does |
|---|---|---|
| `export` | `-Asset`, or `-All` (every Joint manager, `-Under` limits the package roots) | Writes the documents. A file is not touched when its content is the same. |
| `apply` | `-Path` (files or folders), `-Asset` (their default document), or `-All` (every document) | Applies, compiles, saves the managers that succeeded, and rewrites their documents. `-DryRun` only plans. `-Create` creates missing assets. |
| `validate` | same as `apply` | Plans without changing anything. `-Compile` also applies in memory and compiles. Nothing is saved. |
| `status` | same as `apply` | Reports the documents whose asset differs from them (`drift`) or doesn't exist. |
| `catalog` | — | Writes `joint-catalog.json` and `joint-text.schema.json`. |
| `link` / `unlink` | `-Asset` (`-Path` for a single asset) | Links the assets to their documents, or removes the links, and saves the assets. `link -ReadOnly`: the documents are never written from the assets. |

`-Linked` targets the linked assets (export) or their documents (apply, validate, status). The document of an `-Asset` is its linked document when it is linked.

- `-EngineRoot` defaults to `$env:UE_ENGINE_ROOT`. `-Project` defaults to the first `.uproject` found from the current directory upward.
- `-Root` uses another folder instead of `JointScripts`. It is useful for tests and CI.
- `apply` without `-DryRun`, `link` and `unlink` are refused while an editor has the same project open, because both would save the same packages. In the editor, linked documents are applied when they change, and the editor's Python has the same operations.
- Exit codes: 0 = success, 1 = validation failure or drift, 2 = apply, compile or save failure, 3 = environment error.
- The JSON report goes to `-Report`, or by default to `Saved/JointScript/<op>-<time>.json`. It has one entry per document or asset, with `status`, `errorCode`, `messages` and the planned `operations`. The wrapper returns the report's `exitCode`. The engine replaces exit code 0 with 1 when anything else logged an error during the run, so don't rely on the raw process exit code.

The commandlet can also be run directly: `UnrealEditor-Cmd.exe <Project>.uproject -run=JointScript -op=<op> ...` with the same options in lower case (`-asset=`, `-path=`, `-linked`, `-all`, `-dryrun`, `-create`, `-compile`, `-noexport`, `-nolayout`, `-out=`, `-root=`, `-under=`, `-report=`).

## `joint_scripting` (editor Python)

```python
import joint_scripting as js

js.export("/Game/Narrative/JM_Greeting")              # writes the default document, returns its path
plan = js.validate(document_dict)                     # dry run, returns {"asset", "operations", "messages"}
js.apply("/Game/Narrative/JM_Greeting")               # applies the default document, saves, rewrites the document
js.apply(document_dict, create=True, save=False)
js.status("/Game/Narrative/JM_Greeting")              # {"in_sync", "operations"}
js.link("/Game/Narrative/JM_Greeting")                # links to the default document and saves; js.unlink(...)
js.linked_managers()                                  # {package: document} of the saved linked assets
js.catalog()
```

Failures raise `js.JointScriptError` with `code`, `messages` and `plan`. Each apply is one undo step.
