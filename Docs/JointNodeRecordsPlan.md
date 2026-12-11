# Node records and the shared sync record

Status: decided (2026-12-10); R1 to R4 done (R4: the showcase copy with sequencer sections is not checked yet, see 5). Branch: `feature/joint-text-integration`.

This plan follows [JointFileLinkPlan.md](JointFileLinkPlan.md). It replaces that plan's node sources (5.2), the sync record (5.5), and `NodeTextIds`. Everything else of that plan stays.

It answers two questions:

- What does a Joint manager remember about the file it was applied from, and why?
- How do people who share the files and the assets through source control stay in sync?

## 1. Today

```text
JM_X.jdsl (+ the files it imports)  --format.Read, in memory-->  joint-text document  --Apply-->  JM_X.uasset
   source control                                                  (never stored, D6)             source control
```

| Where | What | Shared |
|---|---|---|
| The file and its dependencies | The source | Source control |
| `UJointEdGraph::FileLink` (root graph) | The link: file (relative), format class, format version, options, read only | Source control (in the asset) |
| `UJointEdGraph::NodeTextIds` (every graph) | Editor node guid → document id. Rewritten whole by every apply. The applier matches nodes by it. | Source control |
| `UJointEdGraph::NodeSources` (root graph) | Editor node guid → file, format, format version, position (file, line, column), document id. Written only for the nodes an apply created or changed. "Open Source" and `GetNodeSource` read it. | Source control |
| `Saved/JointText/SyncState.json` | For each link: the hash of the file and of each dependency at the last sync | Machine-local |

The compiled document is never stored, and doesn't need to be: a format turns the same file into the same document, and the applier finds each node by its id.

Problems:

| # | Problem |
|---|---|
| P1 | Two maps say the id of a node (`NodeTextIds` and `NodeSources.NodeId`), with different update rules. |
| P2 | Positions are stored, but only for the nodes an apply changed. Insert a line in the file, and the nodes below it keep their old lines: "Open Source" opens the wrong line. |
| P3 | A format can't keep data of its own on a node (ex, the row key of a spreadsheet, the id of an external tool, where a migrated node came from). Other text projects have nowhere to put it. |
| P4 | The sync record is machine-local. A fresh clone has none, the editor doesn't check the links when it starts, and a file committed without its re-saved asset goes unnoticed: a game cooks the asset, not the file. |
| P5 | Moving an asset made in the editor to a format that names nodes differently replaces every node (new objects, new guids), and breaks what points at them from outside. |

## 2. Principles

1. **The file is the source.** The compiled document is never stored (D6 stays).
2. **The asset stores only what the file can't give back:** the identity of the nodes (id ↔ guid), which file, format and version wrote each node (D8), the format's own data, and what the asset was last synced with.
3. **Whatever the file can give back is computed when asked**, never stored: source positions.
4. **What is shared lives in shared files.** Machine-local files are caches.
5. **The editor tells, it doesn't act on its own.** A drift found without a file change is reported, not applied.

## 3. Design

### 3.1 Node records (replaces `NodeTextIds`, `NodeSources`, `FJointNodeSource`)

```cpp
USTRUCT(BlueprintType)
struct FJointNodeOrigin                         // a file, format and version that wrote nodes
{
	FString File;                               // as a link stores it (relative to the project or a root)
	TSoftClassPtr<UJointFileFormat> Format;
	int32 FormatVersion = 0;
};

USTRUCT(BlueprintType)
struct FJointNodeRecord
{
	FString Id;                                 // the id of the node in the document: its identity
	int32 Origin = INDEX_NONE;                  // index in NodeOrigins; none: applied from text, not a file
	TMap<FString, FString> Meta;                // the format's own data (3.2); Joint doesn't read it
};

// UJointEdGraph, root graph only. Every graph's nodes, by editor node guid.
UPROPERTY() TMap<FGuid, FJointNodeRecord> NodeRecords;
UPROPERTY() TArray<FJointNodeOrigin> NodeOrigins;
```

- **One rule:** an apply writes the record of every node of its document (id, origin, meta), whether the node changed or not. The records of removed nodes go, and so do origins no record uses.
- A node made in the editor has no record. An export gives it `<Class>_<guid8>`, as today.
- The applier matches nodes by `guid`, then by the record's `Id`, then by the derived guid (unchanged).
- The origin keeps D8: every node says which file, format and version wrote it, also after the link changes. It is what the deferred partial scope (JointFileLinkPlan 12) needs.
- `GetNodeSource` becomes `GetNodeRecord` (Python, Blueprint, C++), with the position of 3.3.

### 3.2 `meta` in joint-text

```json
{ "id": "greet", "class": "/Script/Joint.JN_Foundation", "meta": { "row": "Greeting_01" } }
```

- An object of strings on any node. Joint keeps it in the record and writes it back on export, so it reaches the format's `Write`. The format interface doesn't change: the data travels in the document, through every tool.
- A changed `meta` is an `update` of the node, so `status` shows it.
- **Only data the format can make again from its file.** The file stays the source. Identity is not meta: it is the node's guid.

### 3.3 Source positions, when asked

- Positions are not stored. A format reports them on every `Read` (`FJointFormatResult::SourceMap`).
- The editor keeps the last `SourceMap` of each file for the session, with the hash of the text it was read from. "Open Source" and the node tooltip use it, and read the file again when its hash changed. Nothing is written to the asset.
- P2 can't happen: a position always comes from the file as it is.

### 3.4 The sync record on the link (shared)

```cpp
// FJointFileLink gains:
FString SyncedHash;                             // HashText of the file the asset was last synced with
TMap<FString, FString> SyncedDependencies;      // dependency (as stored) → its hash ("missing")
```

- **Written only by a save, never dirtying the asset.** An apply, an export and an in-sync `status` keep the sync for the session (in memory, by Joint manager). Just before a Joint manager is saved (`UPackage::PreSavePackageWithContextEvent`, any save: the editor, `Save`, the commandlet), the sync is written onto the link when the manager and its file still match it (the file's hash and the hash of the manager's document), and the record is cleared otherwise: the saved asset may differ from its file.
- In the editor, a linked asset is exported to its file just before it is saved (it was after the save, on the next tick), so the asset is saved with the record of the file as written, and an edit made in the editor doesn't leave the record one save behind.
- With `bSave`, an apply saves a Joint manager that already matched its file when its record is not stored yet (the commandlet's `apply` records the assets saved before the record existed). The write back of the canonical document happens before that save.
- `status` never writes it: a check must not change the asset. So a dependency change that doesn't change the document is checked again at each start (3.5, step 2), until the asset is next saved.
- A second asset registry tag, `JointFileSync` (`hash|dependency=hash|...`, absent without a record), so the records are checked without loading assets. `JointFileLink` stays `file|format`.
- `Saved/JointText/SyncState.json` stays, as a machine-local mirror of the saved records (and of the syncs made while the asset had no unsaved changes) for tools outside the engine (the VS Code extension reads it). The engine never reads it: the asset is the authority.
- `HashText` normalizes line ends, so checkouts with other line endings don't look like changes.

### 3.5 The check at startup

After the asset registry's first scan (an event, once; on the next tick; not in an unattended run), `UJointTextSyncSubsystem::CheckLinkedFiles`:

1. For each linked Joint manager (from the tags): hash its file and its recorded dependencies, and compare with the record. Equal: in sync. Nothing is loaded or compiled. A link whose root can't be used here is left to the missing roots notification.
2. Different, or no record: `Status` (dry run) for those Joint managers only.
3. Drift: one notification listing them, with **Apply** (the changed files only; the assets are not saved), **Show** (the File Links tab) and **Dismiss**. A missing file, a changed format or an error is listed, and resolved in the File Links tab. Nothing is applied on its own: an asset changing without anyone asking would be saved by accident, or not at all.

The same check without the editor: `JointScript.ps1 -Op status -Linked` (exit code 1 on drift), for CI and pre-commit hooks.

### 3.6 Working with source control

- **Commit a file and its asset together.** Applying a file changes the asset in memory; save it, and commit both. CI (or a hook) runs `status -Linked`.
- **Files merge as text.** Two people editing one file merge it like code.
- **An asset conflict** (binary): take either side, apply the merged file, save.
- **What only the asset holds:** the guids of nodes that were not made from their id (migrated nodes, 3.7), the positions, and the editor values. The asset is versioned with its file; it is not a build product.
- A file changed while the editor was closed (ex, a pull) is found by 3.5.

### 3.7 Moving an asset made in the editor to a format (adopt)

A format that names nodes its own way (ex, JointDSL's `convert`, which names nodes from their content) would replace every node of the asset (P5). Joint already has what is needed: a document node with a `guid` matches the node with that guid, and a new `id` only renames it.

- **The format records where each node came from while it converts** (it knows: it made each line from a node of the asset), and applies once a document with those guids. No matching is guessed.
- Gates: the converted file compiles to the same graph; the dry run of the guid document has no `create`, `remove` or `replace` of a node with an instance (nodes, fragments, the manager); then apply, write the text keys of the asset into the file, link.
- Editor-only nodes (comments, connectors, reroutes) have no guid of their own to match: they are made again, at the positions the conversion knew.
- For JointDSL (built 2026-12-10): `joint_dsl.py convert <export> --out <file>.jdsl --adopt <adopt document>` writes the file and the document with the guids; `Tools/AdoptAsset.ps1 -Asset <package> -Out <file>.jdsl [-DryRun]` runs the export, the conversion, the gates, the apply and the link (JointDslGrammar.md 4.2). Where each node came from is the pairing that proved the graphs the same (the manager's fragments, the links from start pin by pin, the fragments in order), checked against the names the converter gave; a node no link reaches is paired by order only when it has no twin. Comment boxes keep their guid when their text and the nodes they wrap match. Joint needed no change.

## 4. Data and compatibility

No compatibility code (decided 2026-12-10): node data and the file links are in early development, not in a release (`main` is 2.13.4), and the assets that have data are ours:

| Assets | Engine |
|---|---|
| CookingGame `DM_*` (7), `JM_DslExample` (mirror) | 5.8 |
| JointDSL `JM_DslExample` | 5.0 |
| CGJointLab `JM_JointLab_CatchUp`, `_Sequence`, `_Vote` | 5.8 |
| CGJointLab50 `JM_DslExample` (copy) | 5.0 |

`NodeTextIds` and `NodeSources` are removed without a `PostLoad` conversion. The assets are applied again from their files and saved, each in its engine. Nodes made from their id match their derived guid again; any other node is made again, which costs nothing here.

## 5. Phases

| Phase | Work | Done when |
|---|---|---|
| R1 | Node records and origins (3.1), `meta` (3.2) in the reader, writer, applier, schema and `joint_text.py`, positions when asked (3.3), `GetNodeRecord`, "Open Source" | Tests of 6; 5.8 and 5.0 suites pass; the assets of 4 applied again and in sync |
| R2 | The sync record on the link and in the tag (3.4), the mirror, the startup check (3.5) | Tests of 6; a fresh clone with a changed file shows the notification |
| R3 | Documents (7), the source control rules (3.6), the CI check in CookingGame | Documents reviewed |
| R4 | Adopt in JointDSL (3.7) | DM_* adopt as identity; a showcase copy keeps guids, positions, sequencer sections and translations. **Done 2026-12-10**: the dry run of the 7 DM_* plans no create or remove; the lab's `JM_JointLab_Sequence` was adopted (19 guids, positions and 6 text keys kept, nothing planned after linking) and restored. Not checked: the showcase copy with sequencer sections (`JM_4_JointMovieTrack`): the lab doesn't register the showcase's gameplay tags, so it can't be applied there. The nodes keep their objects, so the sections' node pointers have nothing to lose. |

## 6. Tests

- Records: renamed id (in place, same guid); removed node (record and unused origin go); sub graph nodes in the root records; an editor-made node has none.
- `meta`: round trip through apply and export; a change plans an `update`; unknown to Joint.
- Positions: insert a line above a node, "Open Source" (`GetNodeRecord`) gives the new line without an apply.
- Sync record: apply and save writes `SyncedHash` and the tag; a file changed on disk with the editor closed is drift at startup; a dependency change that doesn't change the document is in sync and leaves the asset clean; `status` and the startup check never mark an asset dirty; nothing is applied without asking.
- Adopt (R4): a fragment that a soft pointer of another asset points at keeps its object and guid; positions and text keys stay; the plan after linking is empty.

## 7. Documents to update

- `Docs/JointTextFormat.md`: `meta`, node records, the sync record, the source control rules.
- `Docs/JointAgentGuide.md`: committing a file with its asset; `status -Linked`.
- `Docs/JointFileLinkPlan.md` (and `.ko.md`): a pointer to this plan at 5.2, 5.5 and 5.7.
- JointDSL `Docs/JointDslGrammar.md` 4.2 (adopt), `Docs/JointDslAgentGuide.md` (moving an asset, source control).
- The VS Code extension: the mirror stays the same, nothing to change; later it may read the hash from the tag.

## 8. Decisions

| Id | Question | Decision |
|---|---|---|
| E1 | Keep two maps, or one record per node? | **One record** (2026-12-10). |
| E2 | Format data in the document or in the format interface? | **In the document** (`meta`, 2026-12-10). |
| E3 | Compatibility with assets saved with the old data? | **None** (2026-12-10): early development, the asset cost is zero. |
| E4 | Store source positions? | **No** (2026-12-10): computed when asked (3.3). |
| E5 | Where is the sync record kept? | **In the asset** (2026-12-10), on the link and its tag; `SyncState.json` becomes a mirror (3.4). |
| E6 | What does the editor do with a drift found at startup? | **Notify** (2026-12-10), with Apply and Show; never apply on its own (3.5). |
