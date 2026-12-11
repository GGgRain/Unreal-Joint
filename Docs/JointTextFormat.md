# Joint text format (`joint-text` v1)

A Joint text document describes one Joint manager asset and its graphs, nodes, fragments, properties and links. You can read and write this JSON format through the JointEditor module, the JointScript commandlet and [the tools](../Tools/README.md). To write graphs with scripts or coding agents, start with [the agent guide](JointAgentGuide.md).

The JSON schema of the structure is `JointScripts/_schema/joint-text.schema.json`. The node classes, their properties and their pins, and the registered gameplay tags (`gameplayTags`), are listed in `JointScripts/_schema/joint-catalog.json`. Both files are written by `JointScript -Op catalog`.

## Files

- A document is UTF-8 without BOM, and is named `<asset name>.joint.json`.
- The default location is `<Project>/JointScripts/<package path>.joint.json`. For example, `/Game/Narrative/JM_Greeting` is in `JointScripts/Game/Narrative/JM_Greeting.joint.json`. A linked asset uses the document it is linked to.
- The editor writes the canonical form: tab indentation, LF line ends, a final newline, and a fixed field order. A document in another layout is still valid, and the editor rewrites it in the canonical form on the next export.

## Document

```json
{
	"format": "joint-text",
	"version": 1,
	"asset": "/Game/Narrative/JM_Greeting",
	"props": { },
	"graphs": [ { "id": "root", "nodes": [ ], "links": [ ] } ]
}
```

| Field | Required | Meaning |
|---|---|---|
| `format` | yes | Always `"joint-text"`. |
| `version` | yes | Always `1`. |
| `asset` | yes | Package path of the Joint manager. Applying a document to another asset is refused, unless the apply allows it. |
| `props` | no | Properties of the Joint manager that differ from the class defaults. |
| `graphs` | yes | The root graph (`"id": "root"`) first, then the sub graphs of the composite nodes (see [Sub graphs](#sub-graphs)). |

An unknown field anywhere in the structure is an error, so a typo can't be silently ignored.

## Graph

| Field | Required | Meaning |
|---|---|---|
| `id` | yes | `root`, or the sub graph name that a composite node refers to. |
| `nodes` | yes | The top level nodes of the graph. |
| `links` | no | The connections between pins (see [Links](#links)). |

## Node

| Field | Meaning |
|---|---|
| `id` | Required. Unique in the whole document, fragments included. Authors choose readable ids (`greet`, `greet.line`). The ids are stored in the asset (the node records, below), so later exports keep them and later applies find the nodes. A node without a stored id gets `<Class>_<guid8>`. |
| `kind` | `node` (the default), `manager`, `connector`, `reroute`, `composite`, `tunnel`, `comment` or `unknown`. |
| `class` | Node instance class path, ex) `/Script/Joint.JN_Foundation` or `/Game/Nodes/DF_Foo.DF_Foo_C`. Required for `node`. |
| `guid` | Node instance guid. When missing, it is derived from the asset and the id (MD5 of `"<asset>\|<id>"`), so the same document always makes the same guid. |
| `edClass` | Editor node class. Written only when it differs from the class's default editor node. Changing it on an existing node is not applied (warning). |
| `graph` | Sub graph id of a `composite` node. Required on a composite node, and only on it. |
| `tunnel` | `entry` or `exit`: the side of its sub graph a `tunnel` node is. |
| `pins` | The pins of a `composite` node: `{ "in": [names], "out": [names] }`. |
| `comment` | The node comment, or the text of a `comment` node. |
| `wraps` | The top level node ids a `comment` node goes around, only on comment nodes. Exports list the nodes whose whole box is inside the comment box. A comment written with `wraps` and without `layout` is fitted around those nodes after they are placed, and follows them when they are placed again. |
| `meta` | Data of the format that wrote the node: an object of strings, ex) `{ "row": "Greeting_01" }`. Joint keeps it in the node's record and writes it back on export (so it reaches the format's `Write`), and never reads it. A document gives the whole meta of each node: none is the same as `{}`, and a change is an `update` of the node. Put in it only what the format can make again from its file. |
| `props` | Node instance properties that differ from the class defaults (see [Values](#values)). |
| `ed` | Editor node properties that differ from the editor class defaults, ex) `"SlateDetailLevel"`, or `"Direction"` of a connector. Like `layout`, a missing `ed` keeps the node's current values; `"ed": {}` resets them to the defaults. |
| `layout` | `{ "x", "y", "w", "h" }` graph position and size, for top level nodes only. `w` and `h` come together, and only when the node has a size. A new node without `w` and `h` is fitted to its content (most nodes have a fixed size the editor draws them at). A new node without a layout is placed by its links and size: right of the node that links to it, where it overlaps nothing; the other nodes stay. A new graph (only its entry is left) is arranged as a whole. Without an open graph editor the sizes are estimated from the fragments, and the editor fits and places those nodes again with their real size when it shows the graph (one undo step). **Arrange Nodes** (graph editor toolbar and node menu, `joint_scripting.arrange`, `UJointScriptingLibrary::ArrangeNodes`) arranges a whole graph or the selected nodes the same way, and only enlarges nodes. |
| `fragments` | The attached fragments. They begin together, in this order, and the first one with an answer selects the next node. To play them one after another, use a sequencing fragment. Only `node` and `manager` can have fragments. Fragments can have fragments. |

Node kinds:

| Kind | Meaning |
|---|---|
| `manager` | The entry node of the root graph. Exactly one, with `"id": "manager"`. Its fragments are the manager fragments. It has no `class` or `props`; the manager's properties are in the document's `props`. |
| `node` | A Joint node or fragment, with a `class`. A top level node must be a base node class, and an entry of `fragments` must be a fragment class (the catalog's `kind`). |
| `reroute`, `connector` | Editor-only routing nodes. Connectors jump across the graph (see [Connectors](#connectors)). Reroutes placed by the layout are not nodes of the document; they are a link's `via` points (see [Links](#links)). |
| `comment` | A comment box. |
| `composite`, `tunnel` | A node that holds a sub graph, and the entry and exit nodes of that sub graph (see [Sub graphs](#sub-graphs)). |
| `unknown` | An editor node the format doesn't know. It is kept as it is. |

## Links

```json
{ "from": "greet.branch", "fromPin": "Pass", "to": "lucky", "toPin": "In" }
```

- `from` is the node that owns the output pin, and `to` is the node that owns the input pin. Both are in the same graph.
- When the pin is provided by a fragment, the link names the fragment's id. The editor shows the pin on the top level node, but it still belongs to the fragment.
- When a node has several pins with the same name and direction, `#index` is appended in their order, ex) `Option#0`, `Option#1`.
- Default pins: a foundation node has `In` and `Out`, and the manager has `Start`. The catalog lists the pins each class has when it is placed (`classes[].pins`, `nodeKinds`). Nodes can add pins from their properties. A foundation node hides `Out` when a fragment provides outputs (ex, a select's `Out`, a branch's `True`); with `"ed": { "bMakeOutputPinAlways": true }` it keeps `Out` as well, for the way out when no fragment answers.
- Links are applied after the nodes, and a link to a missing pin fails the whole apply (it is reverted).
- `via`: `[[x, y], ...]` graph points the link passes through, written only with the layout. The apply puts a layout reroute (`bPlacedByLayout`) on each point. When the layout places nodes, it routes links that go back to the left or cross a node through two such reroutes, above or below the nodes in the way. A link without `via` keeps its current route; layout reroutes left on no link are removed. Reroutes placed by hand are ordinary `reroute` nodes.

## Connectors

Connectors replace a long wire with a jump. An output connector and the input connectors that share its `ed.ConnectorGuid` work as one wire: a link into any of the input connectors leads to the node the output connector links to.

```json
{ "id": "hub", "kind": "connector", "ed": { "ConnectorGuid": "6A1F2C3D-0000-4000-8000-00000000A001", "ConnectorName": "Hub" } },
{ "id": "hub.from.end", "kind": "connector", "ed": { "Direction": "EGPD_Input", "ConnectorGuid": "6A1F2C3D-0000-4000-8000-00000000A001" } }
```

```json
{ "from": "end", "fromPin": "Out", "to": "hub.from.end", "toPin": "In" },
{ "from": "hub", "fromPin": "Out", "to": "start", "toPin": "In" }
```

- The output connector has no `Direction` (it is the default) and one `Out` pin. An input connector has `"Direction": "EGPD_Input"` and one `In` pin.
- Give each output connector a new guid of your own; any unique guid works. Its input connectors repeat it. Several input connectors can share one output connector.
- `ConnectorName` is the label the graph editor shows on the output connector and its inputs. It is cosmetic.
- Connectors are loops' usual way back: the last node of a loop links to an input connector, and the output connector links to the first node.
- When the layout places nodes, a node nothing links to (an output connector) goes one column left of the node it links to, and an input connector goes right of the node that links to it.

## Sub graphs

A `composite` node holds a sub graph: the graph whose `id` is its `graph`. The sub graph has two `tunnel` nodes, its `entry` and its `exit`.
The composite node's `pins` are the pins of both sides: an `in` pin is an input of the composite node and an output of the entry, and an `out` pin is an input of the exit and an output of the composite node.

```json
{ "id": "branch", "kind": "composite", "graph": "Branch", "pins": { "in": ["In"], "out": ["Done", "Fail"] } }
```

```json
{
  "id": "Branch",
  "nodes": [
    { "id": "branch.entry", "kind": "tunnel", "tunnel": "entry" },
    { "id": "branch.exit", "kind": "tunnel", "tunnel": "exit" },
    { "id": "inside", "class": "/Script/Joint.JN_Foundation" }
  ],
  "links": [
    { "from": "branch.entry", "fromPin": "In", "to": "inside", "toPin": "In" },
    { "from": "inside", "fromPin": "Out", "to": "branch.exit", "toPin": "Done" }
  ]
}
```

- Every graph but `root` is the sub graph of exactly one composite node. A composite node can't refer to `root` or to the graph it is in. Sub graphs can hold composite nodes.
- Pin names are not empty, have no `#`, and don't repeat on a side.
- A new composite node makes its sub graph with its entry and exit. The document lists them with the ids it wants them to have (one tunnel per side). A tunnel can't be added to a graph that already exists, or removed from one.
- Removing a composite node removes its sub graph and every node in it.
- Changing a composite node's `graph` to an id that is not in the asset renames its sub graph (the graph's `id` changes with it). Two graphs can't swap names in one apply.
- Changing `pins` adds and removes the pins of the composite node and its tunnels. Pins that keep their name keep their links.

## Values

A property that is missing from `props` keeps, or goes back to, its class default. To reset a value, remove it. A property written with its class default value is the same as a missing one: it doesn't count as a change.

| Property type | JSON |
|---|---|
| bool | `true` / `false` |
| integer types | Whole decimal number without a decimal point or exponent. Quote 64-bit integers outside the safe JSON integer range. |
| float, double | number. Non-finite values are the strings `"inf"`, `"-inf"`, `"nan"`. |
| FString, FName | string |
| FText | see [Text](#text) |
| enum | the value name string, ex) `"Second"` (the catalog's `enums` list them) |
| FGameplayTag | tag string. FGameplayTagContainer: array of tag strings. Tags must be registered. |
| FGuid | guid string |
| node in the same manager (object, soft object, `FJointNodePointer.Node`) | `{ "$node": "<id>" }` |
| asset or class reference (object, soft object, class, soft class, FSoftObjectPath) | path string, or `null` |
| instanced object (`Instanced` property) | `{ "$class": "<class path>", ...its properties that differ from its defaults }`, or `null`. The catalog's `objects` list the classes. |
| struct | object of its fields. Missing fields keep their values (the default value inside arrays). `FJointNodePointer` is `{ "Node": { "$node": "<id>" } }`. |
| TArray, TSet | array. A static array (`fixedSize` in the catalog) has exactly that many elements. |
| TMap | object for string-like keys, else an array of `{ "key": ..., "value": ... }` |
| anything else | `{ "$export": "<Unreal export text>" }`, which also works for every type above |

Documents have the properties that the details panel lets you edit on a node: those with `EditAnywhere` or `EditInstanceOnly` (in Blueprint, variables that are Instance Editable), except `EditConst` (Read Only), `Transient` and `Deprecated` ones.

- A `VisibleAnywhere` property is never written. That suits connection-derived properties, which links describe.
- A property edited on the class only (`EditDefaultsOnly`, or a Blueprint variable that is not Instance Editable) is not written either: a node can't have its own value. Documents written before Joint 2.14 may still have such values. They are ignored with a warning; remove them. The catalog lists these properties in `classDefaultOnly`.
- Some older classes fill an editable property from their links. The links win: after the apply, the property has the nodes of the links, whatever the document says, and the apply warns about it. Write the link, and leave the property out.

A node pointer (`FJointNodePointer`) can accept only some exact classes. The catalog lists them in `allowedClasses` and `disallowedClasses`.

Each class of the catalog has a `view`: how the Tree style of the graph draws its nodes, from the class defaults, for the graph views outside the engine (the VS Code extension's).

| Field | From |
|---|---|
| `accent` | The accent of the row, `#RRGGBB`, as the editor makes it (`JointTreeNodeStyle::GetAccent`: the custom accent, else the iconic or the body color, normalized when the class asks). |
| `className` | The class name on the row (the simplified name when the class gives one). |
| `showClassName` | Whether the row shows it (`EdTreeNodeSetting.bShowClassName` and `bAllowDisplayClassFriendlyNameText`). |
| `collapsed` | Whether a new node starts collapsed (`EdTreeNodeSetting.bCollapsedByDefault`). A node's own state is `ed.bTreeCollapsed`. |
| `display` | The properties of the simple display (`PropertyDataForSimpleDisplayOnGraphNode`), in order: `{ "name", "pinned" }`. A pinned property is a row; the others are chips while the node sets them. |

## Text

| Form | Meaning |
|---|---|
| `"Hello"` | Authoring short form of `{"$text": "Hello"}`. |
| `{ "$text": "Hello", "ns": "Dialogue", "key": "1A2B..." }` | Localizable text. `ns` is the namespace without the package namespace, which the editor adds back. |
| `{ "$text": "Hello", "invariant": true }` | Culture invariant text. It has no key. |
| `{ "$table": "/Game/Tables/ST_Lines.ST_Lines", "key": "Greet" }` | String table entry. |

Keys follow the editor's rules, so localization stays stable:

1. The `key` in the document wins. Written without `ns`, the key the text already has keeps the text's namespace, so writing a text's key into a document changes nothing.
2. Without one, a text whose source changed keeps the key it had.
3. A new text without a key gets a key derived from the asset, the node id and the property path: the 32 digits of the MD5 of `"<package>|<id>|<path>"` (UTF-8, read as four little-endian uint32; `joint_text.deterministic_guid_digits`). The manager's id is `$manager`. The path is the property name, `.Field` for a struct field or a map entry by name, `[index]` for an array element or a map entry of a pair list. Tools can compute it and write it into their sources (ex, `joint_dsl.py keys`).

The editor's namespace and collision rules then apply as they do for edits in the editor. A key that collides inside the package fails the apply instead of being replaced with a random key. After the first save, the exported document carries the keys explicitly.

## Applying

- Nodes are matched by `guid`, then by `id`, then by the derived guid. A matched node is updated in place, so references to it from other assets keep working. A node whose `class` changed is replaced.
- Every apply writes the **record** of every node of its document on the asset: its id, the file, format and version it was read from (none when it was applied from text), and its `meta`. Nodes made in the editor have none. Positions in the file are not stored: `GetNodeRecord` (and the graph editor's **Open Source**) reads them from the file as it is now.
- Nodes that are not in the document are removed. Leaving out the manager node is an error: it can't be removed.
- The apply first checks the whole document: fields, classes, properties, value types, attach rules and node references. When anything is wrong, nothing is changed and every error is reported.
- Like the editor, attach rules are checked for the fragments that are attached or moved (new fragments, a new parent, a replaced class), not again for the attachments the asset already has. Rules are judged on the document's structure, so a rule that looks up the parent hierarchy sees the parents the fragment will have.
- A standalone apply groups the changes and compilation in one undo step. If an enclosing transaction is open, its owner rolls it back on failure.
- The manager is compiled after the apply. A compile error fails the apply (nothing is saved), and compile warnings are reported.
- A dry run reports the planned operations (`create`, `remove`, `replace`, `move`, `reorder`, `rename`, `update`, `link`, `unlink`), applies them and compiles in one transaction, then restores the asset. The asset, the files and the editor's undo history stay as they were.
- Applying a document that already matches the asset plans no operation.
- A linked asset records the file it was saved in sync with: the hash of the file and of its dependencies, on the link (`SyncedHash`, `SyncedDependencies`) and in the `JointFileSync` asset registry tag. An apply, an export or an in-sync `Status` doesn't write it: the next save of the asset does, when the asset still holds what the file holds, and clears it otherwise. The editor compares the records with the files when it starts, without loading the assets that are in sync.

## Source control

The file is the source; the asset is what the game cooks. Both are committed.

- **Commit a file and its saved asset together.** Applying a file changes the asset in memory: save the asset (the commandlet's `apply` saves it), and commit both. A file committed without its asset leaves the game with the old graph.
- **Files merge as text.** Two people editing one file merge it like code. Keep ids, guids and text keys while merging.
- **An asset conflict** is binary: take either side, apply the merged file, save, commit.
- **What only the asset holds:** the guids of nodes that were not made from their id, the editor values (ex, node positions) and the sync record. The asset is versioned with its file; it is not a build product.
- **Checks.** `JointScript.ps1 -Op status -Linked` compares every linked asset with its file and exits with 1 when one differs: run it in CI or a pre-commit hook. The editor makes the same check when it starts (a file changed by a pull) and lists the assets that differ, without applying them.
- Keep the files' line ends stable (`*.joint.json text eol=lf` in `.gitattributes`); the hashes ignore CRLF either way. Don't commit `Saved/JointText`: it is local to the machine.

## Editor API and commandlet

C++ tools that depend on the JointEditor module can include `Editor/Script/JointScriptingLibrary.h`. Every operation returns an `FJointScriptResult` with `bSucceeded`, an `EJointScriptErrorCode`, the messages and, for an apply or a status, the plan.

| Operation | Does |
|---|---|
| `CreateManager`, `Compile`, `Save` | Create an empty manager, compile it, compile and save it. |
| `ExportText`, `ApplyText` | Export a manager as a document, or apply a document, in memory. |
| `Export`, `Apply`, `Validate`, `Status` | The same with a file: the given file, else the linked file, else the default document. A linked file is read and written by the format on its link; another file by the only format of its extension (joint-text for `.json`). The files a format read with it (ex, imports) are its dependencies: the editor applies the link again when one changes. `Validate` checks and compiles without changing anything. `Status` compares without changing anything and reports `EJointLinkState`. `Export` never overwrites silently (`bOverwrite` to replace a file). |
| `Link`, `Unlink`, `GetLink`, `FindLinkedManagers`, `GetNodeRecord` | Link a manager to a file with its exact format and options, remove the link, read it, find the linked managers from the asset registry, and read a node's record: its id, the file, format and version that wrote it, its meta, and where it is written in the file now. |
| `WriteCatalog`, `GetScriptsDirectory` | Write the class catalog and the JSON schema; the `JointScripts` directory. |

`FJointApplyOptions` has `bDryRun`, `bSave`, `bCreateMissing`, `bAllowAssetMismatch`, `bAcceptFormatChange` and `bWriteBack`. A changed manager is always compiled. With `bSave`, an apply also saves a manager that already matched its linked file when its sync record is not stored yet.

The JointScript commandlet runs against a project from a terminal. For example, export one manager, check its edited document with compilation, and save the result.

```text
UnrealEditor-Cmd.exe MyProject.uproject -run=JointScript -op=export -asset=/Game/Narrative/JM_Greeting
UnrealEditor-Cmd.exe MyProject.uproject -run=JointScript -op=validate -asset=/Game/Narrative/JM_Greeting
UnrealEditor-Cmd.exe MyProject.uproject -run=JointScript -op=apply -asset=/Game/Narrative/JM_Greeting
```

Use `-op=create` and `-op=compile` for assets, `-op=status` to check for drift, and `-op=catalog` to write the class catalog and JSON schema under `JointScripts/_schema`. Use `-op=link -asset=<package>` to opt in to watching the document in the editor and exporting it on save, or `-op=unlink -asset=<package>` to remove the link.

Add `-readonly` to `-op=link` (or set `FJointLinkOptions::bReadOnly`) when the document is generated from another source, for example by a scripting language that compiles to joint-text. A read only document is applied to its asset but never written: saving an asset that differs from it warns, and leaves a copy under `Saved/JointText/Exports` to port the edits from. Such a language needs nothing else from Joint: it writes `.joint.json` files, and the link does the rest. Link it again without `-readonly` to make the document writable again.

A link records the exact format that reads the file (`-format=<class path>`, or the only format whose extensions match the file) and that format's version. When the format's version is no longer compatible with the version on the link, `apply` and `status` report `FormatChanged`; apply with `-acceptformat` after reviewing the file to record the new version.

 Close the editor for that project before running commandlet operations that save assets.

`-report=<file.json>` writes a JSON report. A file that is not linked is written as a joint-text document and must use the `.json` extension. The report’s `exitCode` is 0 for success, 1 for invalid input, drift or a format change, 2 for apply, compile or save failure, and 3 for argument or environment errors, and for a file under a file root that has no folder (`RootMissing`).
