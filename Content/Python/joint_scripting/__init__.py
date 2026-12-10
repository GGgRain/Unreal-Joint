"""Joint scripting helpers for the editor's Python (Unreal adds Plugins/Joint/Content/Python to sys.path).

Thin wrappers over unreal.JointScriptingLibrary that take package paths, return plain dicts and raise JointScriptError on failure.

    import joint_scripting as js

    js.export("/Game/Narrative/JM_Greeting")                 # its linked file, else <Project>/JointScripts/Game/Narrative/JM_Greeting.joint.json
    js.validate("/Game/Narrative/JM_Greeting")               # check and compile its file; changes nothing
    plan = js.apply("/Game/Narrative/JM_Greeting", dry_run=True)
    js.apply("/Game/Narrative/JM_Greeting")                  # apply its file, compile, save, write the canonical document back
    js.apply(document_dict, create=True)                     # the target is the document's "asset"
    js.link("/Game/Narrative/JM_Greeting")                   # the editor keeps the asset and its file in sync
    js.status("/Game/Narrative/JM_Greeting")                 # {"state": "inSync", ...}
    js.catalog()                                             # JointScripts/_schema

A linked file is always read and written by the format recorded on its link.
A path can be given under a file root: "{Dialogue}/Act1/Intro.joint.json" (see file_roots()).

Every apply is one undo step. Wrap several calls in unreal.ScopedEditorTransaction to make them a single step;
a failed apply inside an outer transaction can't undo itself, so undo the outer transaction then.
"""

import json
import os

import unreal

_lib = unreal.JointScriptingLibrary


def _enum_name(value):
    """PascalCase name of an unreal enum value (ex, EJointScriptErrorCode.INVALID_INPUT -> InvalidInput)."""
    return "".join(part.capitalize() for part in value.name.split("_"))


def _camel(name):
    return name[:1].lower() + name[1:]


class JointScriptError(RuntimeError):
    """A failed scripting call. code is the EJointScriptErrorCode name (ex, "InvalidInput"), messages the detailed messages, plan the planned operations."""

    def __init__(self, code, message, messages=None, plan=None):
        self.code = code
        self.messages = messages or []
        self.plan = plan
        details = "".join("\n  %s: %s" % (entry["severity"], _position(entry) + entry["message"]) for entry in self.messages[:20])
        super().__init__("[%s] %s%s" % (code, message, details))

    @classmethod
    def from_result(cls, result, plan=None):
        return cls(_enum_name(result.error_code), result.message, messages_of(result), plan)


def _position(entry):
    if "file" not in entry:
        return ""
    return "%s:%d:%d: " % (entry["file"], entry.get("line", 0), entry.get("column", 0))


def messages_of(result):
    """The messages of a FJointScriptResult as dicts."""
    messages = []
    for message in result.messages:
        entry = {"severity": message.severity.name.lower(), "message": message.message}
        if unreal.GuidLibrary.is_valid_guid(message.node_guid):
            entry["node_guid"] = unreal.GuidLibrary.conv_guid_to_string(message.node_guid)
        if message.file:
            entry["file"] = message.file
            entry["line"] = message.line
            entry["column"] = message.column
        messages.append(entry)
    return messages


def _plan_of(result):
    plan = json.loads(result.plan) if result.plan else {"operations": []}
    plan.setdefault("operations", [])
    plan["messages"] = messages_of(result)
    plan["dependencies"] = [str(path) for path in result.dependencies]
    return plan


def _check(result, plan=None):
    if not result.succeeded:
        raise JointScriptError.from_result(result, plan)
    return result


def _package_name(asset):
    """Accepts /Game/Foo/JM_Bar, /Game/Foo/JM_Bar.JM_Bar or a loaded manager."""
    if isinstance(asset, unreal.Object):
        return asset.get_outermost().get_name()
    return str(asset).split(".", 1)[0]


def _full_path(path):
    """An absolute path. Relative paths are relative to the project directory, as in the commandlet. A path under a file root ({Root}/...) is kept: Joint resolves it."""
    path = str(path)
    if path.startswith("{"):
        return path
    return os.path.normpath(path if os.path.isabs(path) else os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), path))


def _exists(package):
    return unreal.EditorAssetLibrary.does_asset_exist(package)


def load(asset):
    """Load a Joint manager. Raises JointScriptError when there is no Joint manager at the path."""
    if isinstance(asset, unreal.JointManager):
        return asset
    package = _package_name(asset)
    if _exists(package):
        manager = unreal.load_asset(package)
    else:
        # A commandlet doesn't scan the asset registry on startup: load the package directly.
        manager = unreal.load_object(None, "%s.%s" % (package, package.rsplit("/", 1)[-1]))
    if not isinstance(manager, unreal.JointManager):
        raise JointScriptError("InvalidInput", "[%s] is not a Joint manager asset." % package)
    return manager


def _manager_or_none(asset):
    if asset is None:
        return None
    return load(asset)


def scripts_directory():
    """<Project>/JointScripts"""
    return _lib.get_scripts_directory()


def create(asset):
    """Create a new Joint manager with an empty root graph. Not saved - see save()."""
    manager, result = _lib.create_manager(_package_name(asset))
    _check(result)
    return manager


def compile_manager(asset):
    """Compile a Joint manager. Returns the compile messages; raises JointScriptError when a node reports an error."""
    return messages_of(_check(_lib.compile(load(asset))))


def save(asset):
    """Compile and save a Joint manager. A Joint manager with compile errors is not saved."""
    _check(_lib.save(load(asset)))


def _format_class(format):
    if format is None:
        return None
    format_class = format if isinstance(format, unreal.Class) else unreal.load_class(None, str(format))
    if format_class is None:
        raise JointScriptError("InvalidInput", "[%s] is not a Joint file format class." % format)
    return format_class


def _export_options(include_layout, dry_run=False, format=None, overwrite=False):
    options = unreal.JointExportOptions()
    options.include_layout = include_layout
    options.dry_run = dry_run
    options.overwrite = overwrite
    format_class = _format_class(format)
    if format_class is not None:
        options.format = format_class
    return options


def export_text(asset, include_layout=True):
    """The joint-text document of a manager as a string."""
    result, text = _lib.export_text(load(asset), _export_options(include_layout))
    _check(result)
    return text


def export(asset, path=None, include_layout=True, dry_run=False, format=None, overwrite=False):
    """Write a manager to a file: its linked file (by its format) when omitted, else the default document. Returns the path.

    format: the format of a file that is not linked (class or path). Default: joint-text for .json, else the only format matching the extension.
    overwrite: write over a file with changes the manager doesn't have, or that is not a document of this manager.
    A file linked to another manager is never written.
    """
    result = _check(_lib.export(load(asset), _full_path(path) if path else "", _export_options(include_layout, dry_run, format, overwrite)))
    return result.file


def _apply_options(dry_run, create, save, write_back, allow_asset_mismatch, accept_format_change, format=None):
    options = unreal.JointApplyOptions()
    options.dry_run = dry_run
    options.save = save
    options.create_missing = create
    options.write_back = write_back
    options.allow_asset_mismatch = allow_asset_mismatch
    options.accept_format_change = accept_format_change
    format_class = _format_class(format)
    if format_class is not None:
        options.format = format_class
    return options


def apply(source, asset=None, dry_run=False, create=False, save=True, write_back=True, allow_asset_mismatch=False, accept_format_change=False, format=None):
    """Apply a document to its Joint manager. Only the differences are applied; a changed manager is compiled.

    source: a document dict, joint-text JSON, a file, or a package path (applies its linked file, else its default document).
    asset: the manager to apply to. Default: the manager linked to the file, else the document's "asset".
        Pass allow_asset_mismatch=True to apply a document of another asset.
    dry_run: check, plan and compile, then restore. When the manager doesn't exist (with create), plans against an empty transient one.
    create: create the manager when it doesn't exist.
    save: save the manager. write_back: then write the canonical document back to the file, when the link can be written.
    accept_format_change: read a linked file whose format version changed, and record the new version.
    format: the format of a file that is not linked (class or path). Default: joint-text for .json, else the only format matching the extension.
    Returns the plan: {"asset", "operations", "messages", "dependencies", "created"}. dependencies: the other files the format read. Raises JointScriptError on failure; nothing is changed then.
    """
    options = _apply_options(dry_run, create, save, write_back, allow_asset_mismatch, accept_format_change, format)
    manager = _manager_or_none(asset)

    if isinstance(source, dict):
        result = _lib.apply_text(manager, json.dumps(source, ensure_ascii=False), options)
    elif str(source).lstrip().startswith("{"):
        result = _lib.apply_text(manager, str(source), options)
    elif str(source).startswith("/") and not os.path.isfile(str(source)):
        # A package path: the file of that manager.
        result = _lib.apply(manager or load(source), "", options)
    else:
        result = _lib.apply(manager, _full_path(source), options)

    plan = _plan_of(result)
    plan["created"] = result.created
    _check(result, plan)
    return plan


def validate(source, asset=None):
    """Check and compile a document against its manager without changing anything: no apply, save, file write or sync record.

    source: a document dict, joint-text JSON, a file, or a package path (validates its linked file, else its default document).
    A manager that doesn't exist is checked against an empty one.
    Returns the plan as apply does. Raises JointScriptError when the document has errors or doesn't compile.
    """
    manager = _manager_or_none(asset)
    if isinstance(source, dict) or str(source).lstrip().startswith("{"):
        text = json.dumps(source, ensure_ascii=False) if isinstance(source, dict) else str(source)
        result = _lib.apply_text(manager, text, _apply_options(True, True, False, False, False, False))
    elif str(source).startswith("/") and not os.path.isfile(str(source)):
        result = _lib.validate(manager or load(source), "")
    else:
        result = _lib.validate(manager, _full_path(source))
    plan = _plan_of(result)
    _check(result, plan)
    return plan


def status(asset=None, path=None):
    """Compare a manager with a file without changing anything: {"state", "in_sync", "operations", "messages", "dependencies"}.

    state: inSync, drift, missingFile, missingAsset, formatChanged or error. Raises JointScriptError when the comparison can't be made.
    asset: default, the manager linked to the file, else the document's "asset". path: default, the linked file of the manager, else its default document.
    """
    result = _lib.status(_manager_or_none(asset), _full_path(path) if path else "")
    plan = _plan_of(result)
    _check(result, plan)
    state = _camel(_enum_name(result.state))
    return {"state": state, "in_sync": state == "inSync", "operations": plan["operations"], "messages": plan["messages"], "dependencies": plan["dependencies"]}


def catalog(directory=None):
    """Write joint-catalog.json and joint-text.schema.json (default: JointScripts/_schema). Returns the directory."""
    final_directory = _full_path(directory) if directory else os.path.join(scripts_directory(), "_schema")
    _check(_lib.write_catalog(final_directory))
    return final_directory


def link(asset, path=None, format=None, read_only=False, save=True, format_options=None):
    """Link a Joint manager to a file inside the project, a plugin or a file root (default document when omitted), and save it.

    The link stores the file relative to the project, or as {Root}/... under the deepest root that contains it.

    format: the format class or its path. Default: the only format whose extensions match the file.
    The link records the exact format and its version. A missing file is written when the format can create it;
    an existing file is neither overwritten nor applied, and the returned messages warn when it differs from the manager.
    read_only: the file is never written from the manager (ex, a file that is generated from another source).
    format_options: {property name: text as the property imports it}. Only the ones that differ from the format's defaults are stored.
    Linking the same file with the same format again only updates the options.
    Returns the messages.
    """
    manager = load(asset)
    options = unreal.JointLinkOptions()
    options.read_only = read_only
    format_class = _format_class(format)
    if format_class is not None:
        options.format = format_class
    if format_options:
        options.format_options = {unreal.Name(key): str(value) for key, value in format_options.items()}
    result = _check(_lib.link(manager, _full_path(path) if path else "", options))
    if save:
        save_result = _lib.save(manager)
        _check(save_result)
    return messages_of(result)


def unlink(asset, save=True):
    """Remove the link of a Joint manager and save it. The file is kept."""
    manager = load(asset)
    _check(_lib.unlink(manager))
    if save:
        _check(_lib.save(manager))


def arrange(asset, save=False):
    """Arrange the nodes of every graph of a Joint manager by their links and sizes; the entry node keeps its place.

    Without an open graph editor the node sizes are estimated, and corrected when a graph editor shows the graph.
    Returns the message ("Arranged N node(s) in M graph(s) of ...").
    """
    manager = load(asset)
    result = _check(_lib.arrange_nodes(manager))
    if save:
        _check(_lib.save(manager))
    return result.message


def get_link(asset):
    """The link of a Joint manager: {"file", "format", "format_version", "format_options", "read_only", "synced_hash", "synced_dependencies"},
    or None when it isn't linked. synced_hash is the hash of the file the asset was saved in sync with (empty: not known)."""
    link_info = _lib.get_link(load(asset))
    if not link_info.file:
        return None
    return {
        "file": link_info.file,
        "format": link_info.format.get_path_name() if link_info.format else None,
        "format_version": link_info.format_version,
        "format_options": {str(key): value for key, value in link_info.format_options.items()},
        "read_only": link_info.read_only,
        "synced_hash": link_info.synced_hash,
        "synced_dependencies": {str(key): value for key, value in link_info.synced_dependencies.items()},
    }


def find_linked_managers(path=None):
    """Saved linked Joint managers from the asset registry, linked to the file or all of them: {package name: file}.

    The file is absolute; it is the stored path ({Root}/...) when its root has no folder on this machine.
    """
    return {entry.asset: entry.file or entry.stored_file for entry in _lib.find_linked_managers(_full_path(path) if path else "")}


def file_roots():
    """The file roots and their folders on this machine: [{"name", "folder", "source", "state", "read_only", "description", "aliases"}].

    The project, the roots declared in Project Settings > Joint > Joint File Roots, and the plugin roots that links use.
    """
    return [{
        "name": root.name,
        "folder": root.folder,
        "source": root.folder_source,
        "state": _camel(_enum_name(root.state)),
        "read_only": root.read_only,
        "description": str(root.description),
        "aliases": list(root.aliases),
    } for root in _lib.get_file_roots()]


def resolve(path):
    """A stored path ({Root}/..., relative to the project, or absolute) on this machine: {"file", "root", "state", "source"}. file is empty when the root has no folder."""
    resolved = _lib.resolve_stored_path(str(path))
    return {"file": resolved.file, "root": resolved.root, "state": _camel(_enum_name(resolved.state)), "source": resolved.folder_source}


def set_root_folder(root, folder):
    """Set the folder of a file root on this machine (editor preferences, not shared), or clear it with None. Every link under the root follows."""
    return _check(_lib.set_file_root_folder(str(root), str(folder) if folder else "")).message


def declare_root(root, default_folder="", description="", read_only=False):
    """Declare a file root in the project settings (Config/DefaultJointEditorSettings.ini, commit it), or update it.

    default_folder: the folder every machine uses unless it sets its own (relative to the project, or absolute). Empty: each machine sets it (set_root_folder).
    """
    return _check(_lib.declare_file_root(str(root), str(default_folder or ""), unreal.Text(str(description or "")), bool(read_only))).message


def remove_root(root):
    """Remove a file root declared in the project settings, and its folder on this machine. Links under it stay, unresolved."""
    return _check(_lib.remove_file_root(str(root))).message


def add_root_alias(root, alias):
    """Redirect the root name alias to the declared root: links {alias}/... resolve under its folder. No Joint manager changes."""
    return _check(_lib.add_file_root_alias(str(root), str(alias))).message


def callable_functions():
    """The functions call() and the JointScript commandlet (-call, -batch) reach: [{"name", "library", "description", "parameters", "returns"}]."""
    return json.loads(_lib.get_callable_functions())["functions"]


def call(function, **args):
    """Call a function of callable_functions() by name ("AddBaseNode" or "JointEditorFunctionLibrary.AddBaseNode"), with JSON-like arguments.

    The same contract as the commandlet's -call: objects by path or {"manager": path, "node": guid}; returned objects are {"$object": path, ...}.
    Returns the outputs ({"returnValue": ..., <out parameter>: ...}). Raises JointScriptError when the call or the result it returns failed.
    Nothing is saved: save() the Joint managers it changed.
    """
    result, outputs = _lib.call_function(str(function), json.dumps(args))
    _check(result)
    return json.loads(outputs)


def get_node_record(asset, guid):
    """The record of a node: {"id", "file", "format", "format_version", "line", "column", "meta"}, or None for a node made in the editor.

    guid: the editor node guid or the node instance guid (a string or unreal.Guid).
    Every apply records its nodes. "file" is None for a node applied from text. "line" and "column" are where the node is
    written in its file now (the file is read again when it changed; positions are not stored), 0 when the format doesn't tell.
    """
    if not isinstance(guid, unreal.Guid):
        parsed, ok = unreal.GuidLibrary.parse_string_to_guid(str(guid))
        if not ok:
            raise JointScriptError("InvalidInput", "[%s] is not a guid." % guid)
        guid = parsed
    record = _lib.get_node_record(load(asset), guid)
    if not record.has_record:
        return None
    origin = record.origin
    return {
        "id": record.id,
        "file": origin.file or None,
        "format": origin.format.get_path_name() if origin.format else None,
        "format_version": origin.format_version,
        "line": record.location.line,
        "column": record.location.column,
        "meta": dict(record.meta),
    }
