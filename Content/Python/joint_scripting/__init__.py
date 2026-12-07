"""Joint text scripting helpers for the editor's Python (Unreal adds Plugins/Joint/Content/Python to sys.path).

Thin wrappers over unreal.JointScriptingLibrary that take package paths, return plain dicts and raise JointScriptError on failure.

    import joint_scripting as js

    js.export("/Game/Narrative/JM_Greeting")                 # -> <Project>/JointScripts/Game/Narrative/JM_Greeting.joint.json
    plan = js.apply("/Game/Narrative/JM_Greeting", dry_run=True)
    js.apply("/Game/Narrative/JM_Greeting")                  # apply its document, compile, save, rewrite the document
    js.apply(document_dict, create=True)                     # the target is the document's "asset"
    js.link("/Game/Narrative/JM_Greeting")                   # text first: the editor keeps the asset and its document in sync
    js.catalog()                                             # JointScripts/_schema

The document of an asset is its linked document when it is linked, else the default path.

Every apply is one undo step. Wrap several calls in unreal.ScopedEditorTransaction to make them a single step;
a failed apply inside an outer transaction can't undo itself, so undo the outer transaction then.
"""

import json
import os

import unreal

_lib = unreal.JointScriptingLibrary


class JointScriptError(RuntimeError):
    """A failed scripting call. code is the JointScriptErrorCodes name, messages the detailed messages, plan the planned operations."""

    def __init__(self, code, message, messages=None, plan=None):
        self.code = code
        self.messages = messages or []
        self.plan = plan
        details = "".join("\n  %s: %s" % (entry["severity"], entry["message"]) for entry in self.messages[:20])
        super().__init__("[%s] %s%s" % (code, message, details))

    @classmethod
    def from_result(cls, result, plan=None):
        return cls(str(result.error_code), result.message, messages_of(result), plan)


def messages_of(result):
    """The messages of a FJointScriptResult as dicts."""
    messages = []
    for message in result.messages:
        entry = {"severity": message.severity.name.lower(), "message": message.message}
        if unreal.GuidLibrary.is_valid_guid(message.node_guid):
            entry["node_guid"] = unreal.GuidLibrary.conv_guid_to_string(message.node_guid)
        messages.append(entry)
    return messages


def _check(result, plan=None):
    if not result.succeeded:
        raise JointScriptError.from_result(result, plan)
    return result


def _package_name(asset):
    """Accepts /Game/Foo/JM_Bar, /Game/Foo/JM_Bar.JM_Bar or a loaded manager."""
    if isinstance(asset, unreal.Object):
        return asset.get_outermost().get_name()
    return str(asset).split(".", 1)[0]


def load(asset):
    """Load a Joint manager. Raises JointScriptError when there is no Joint manager at the path."""
    if isinstance(asset, unreal.JointManager):
        return asset
    package = _package_name(asset)
    manager = unreal.load_asset(package) if unreal.EditorAssetLibrary.does_asset_exist(package) else None
    if not isinstance(manager, unreal.JointManager):
        raise JointScriptError("InvalidArgument", "[%s] is not a Joint manager asset." % package)
    return manager


def scripts_directory():
    """<Project>/JointScripts"""
    return _lib.get_joint_scripts_directory()


def default_path(asset):
    """Default document of a Joint manager: <Project>/JointScripts/<package path>.joint.json. The asset doesn't need to exist."""
    return _lib.get_default_text_file_path_for_package(_package_name(asset))


def document_path(asset):
    """Document of a Joint manager: its linked document, else the default path. The asset doesn't need to exist."""
    package = _package_name(asset)
    if isinstance(asset, unreal.JointManager) or unreal.EditorAssetLibrary.does_asset_exist(package):
        return _lib.get_text_file_path(load(asset))
    return default_path(package)


def _create(package):
    manager, result = _lib.create_joint_manager(package)
    _check(result)
    return manager


def create(asset):
    """Create a new Joint manager with an empty root graph. Not saved - see save()."""
    return _create(_package_name(asset))


def compile_manager(asset):
    """Compile a Joint manager. Returns the compile messages; raises JointScriptError when a node reports an error."""
    return messages_of(_check(_lib.compile_joint_manager(load(asset))))


def save(asset, require_compile_success=True):
    _check(_lib.save_joint_manager(load(asset), require_compile_success))


def export_text(asset, include_layout=True):
    """The Joint text document of a manager as a string."""
    options = unreal.JointTextExportOptions()
    options.include_layout = include_layout
    result, text = _lib.export_joint_manager_to_text(load(asset), options)
    _check(result)
    return text


def export(asset, path=None, include_layout=True):
    """Write the document of a manager (default path when omitted). Returns the written path."""
    manager = load(asset)
    options = unreal.JointTextExportOptions()
    options.include_layout = include_layout
    final_path = os.path.abspath(path) if path else _lib.get_text_file_path(manager)
    _check(_lib.export_joint_manager_to_file(manager, final_path, options))
    return final_path


def _read_source(source):
    """(text, path) of a document given as a dict, a JSON string, a file path or a package path (its default document)."""
    if isinstance(source, dict):
        return json.dumps(source, ensure_ascii=False), None
    source = str(source)
    if source.lstrip().startswith("{"):
        return source, None
    path = source if os.path.isfile(source) else document_path(source) if source.startswith("/") else source
    with open(path, "r", encoding="utf-8-sig") as file:
        return file.read(), path


def _same_file(a, b):
    return os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


def apply(source, asset=None, dry_run=False, create=False, save=True, rewrite=True, compile=True, allow_asset_mismatch=False):
    """Apply a document to its Joint manager.

    source: a document dict, JSON text, a document file, or a package path (applies its document).
    asset: the manager to apply to. Default: the document's "asset". Pass allow_asset_mismatch=True to apply a document of another asset.
    dry_run: only plan. When the manager doesn't exist, plans against an empty transient one.
    create: create the manager when it doesn't exist.
    save: save the manager when it changed. rewrite: then write the document back in the canonical form (only for files).
    Returns the plan: {"asset", "operations", "messages"}. Raises JointScriptError on failure; nothing is saved then.
    """
    text, path = _read_source(source)
    target = asset or json.loads(text).get("asset")
    if not target:
        raise JointScriptError("InvalidText", "The document has no \"asset\".")

    package = _package_name(target)
    created = False
    if isinstance(target, unreal.JointManager):
        manager = target
    elif unreal.EditorAssetLibrary.does_asset_exist(package):
        manager = load(package)
    elif dry_run:
        # No unsaved asset should appear at the real path for a dry run.
        manager = _lib.create_transient_joint_manager()
        allow_asset_mismatch = True
    elif create:
        manager = _create(package)
        created = True
    else:
        raise JointScriptError("InvalidArgument", "[%s] doesn't exist. Pass create=True to create it." % package)

    options = unreal.JointTextApplyOptions()
    options.dry_run = dry_run
    options.compile = compile
    options.allow_asset_mismatch = allow_asset_mismatch
    result, plan_text = _lib.apply_text_to_joint_manager(manager, text, options)
    plan = json.loads(plan_text) if plan_text else {"operations": []}
    plan["messages"] = messages_of(result)
    _check(result, plan)

    if dry_run:
        return plan

    if save and (plan["operations"] or created):
        # The apply has compiled the manager when it changed anything.
        _check(_lib.save_joint_manager(manager, compile and not plan["operations"]))
        # A read only document stays as it was written.
        if rewrite and path and not (_lib.is_linked_text_file_read_only(manager) and _same_file(path, _lib.get_linked_text_file_path(manager))):
            _check(_lib.export_joint_manager_to_file(manager, path, unreal.JointTextExportOptions()))
    return plan


def validate(source, asset=None):
    """Check a document against its manager without changing anything. Returns the plan; raises JointScriptError when it can't be applied."""
    return apply(source, asset=asset, dry_run=True)


def status(asset, path=None):
    """Whether a manager matches its document: {"in_sync", "operations"}. Raises JointScriptError when the document can't be applied."""
    plan = apply(path or document_path(asset), asset=asset, dry_run=True)
    return {"in_sync": not plan["operations"], "operations": plan["operations"]}


def catalog(directory=None):
    """Write joint-catalog.json and joint-text.schema.json (default: JointScripts/_schema). Returns the directory."""
    final_directory = os.path.abspath(directory) if directory else os.path.join(scripts_directory(), "_schema")
    _check(_lib.export_catalog(final_directory))
    return final_directory


def link(asset, path=None, export_if_missing=True, save=True, read_only=False):
    """Link a Joint manager to a document inside the project (default path when omitted), and save it.

    While the editor is open, a change of the document is applied to the manager, and saving the manager exports it to the document.
    An existing document is neither overwritten nor applied; the returned messages warn when it differs from the manager.
    read_only: the document is never written from the manager (ex, a document that is generated from another source).
    Returns the messages.
    """
    manager = load(asset)
    result = _check(_lib.link_joint_manager_to_text_file(manager, os.path.abspath(path) if path else "", export_if_missing and not read_only))
    if read_only:
        _check(_lib.set_linked_text_file_read_only(manager, True))
    if save:
        _check(_lib.save_joint_manager(manager, False))
    return messages_of(result)


def unlink(asset, save=True):
    """Remove the link of a Joint manager and save it. The document is kept."""
    manager = load(asset)
    _check(_lib.unlink_joint_manager(manager))
    if save:
        _check(_lib.save_joint_manager(manager, False))


def linked_file(asset):
    """The linked document of a Joint manager, or None."""
    return _lib.get_linked_text_file_path(load(asset)) or None


def linked_managers():
    """Saved linked Joint managers from the asset registry: {package name: document path}."""
    return dict(_lib.get_linked_joint_managers())
