#!/usr/bin/env python3
"""Joint text documents (*.joint.json) without the engine. Standard library only.

The JointDSL plugin keeps an identical copy (its Tools/joint_text.py, for its compiler); its tests check that the two agree. Change both.

Commands:
  validate FILE...        Check documents against the text format and the catalog (classes, properties, value types, references, pins).
  format FILE... [--check] Rewrite documents in the canonical form the editor writes (tabs, LF). --check only reports the files that differ.
  classes [--kind K] [--filter TEXT]   List the node classes of the catalog.
  describe CLASS          Show a node class: its properties, value types, class defaults (= value) and default pins. CLASS is a path, a class name or a part of it.
  new ASSET [--out FILE]  Print (or write) an empty document for a new Joint manager, ex) /Game/Narrative/JM_Greeting

The catalog is JointScripts/_schema/joint-catalog.json, written by the editor (-run=JointScript -op=catalog).
It is found by walking up from the document (or the current directory); pass --catalog to use another one.

Exit codes: 0 = success, 1 = validation errors or files that need formatting, 3 = environment error (missing file, catalog, bad arguments).

Gameplay tags are checked against the tags the catalog lists (catalogs written before the list was added skip the check).
What only the engine can check: node classes that override their attach or compile rules,
asset references existing, and the pins a node creates from its property values. Run -op=validate for those.
"""

import argparse
import difflib
import json
import os
import re
import sys

FORMAT_NAME = "joint-text"
FORMAT_VERSION = 1
CATALOG_VERSION = 2
ROOT_GRAPH_ID = "root"

DOCUMENT_FIELDS = {"format", "version", "asset", "props", "graphs"}
GRAPH_FIELDS = {"id", "nodes", "links"}
NODE_FIELDS = {"id", "kind", "class", "guid", "edClass", "graph", "tunnel", "pins", "comment", "wraps", "meta", "props", "ed", "layout", "fragments"}
LINK_FIELDS = {"from", "fromPin", "to", "toPin", "via"}
LINK_REQUIRED = ("from", "fromPin", "to", "toPin")
LAYOUT_FIELDS = {"x", "y", "w", "h"}
KINDS = {"node", "manager", "connector", "reroute", "composite", "tunnel", "comment", "unknown"}

GUID_PATTERN = re.compile(r"^[0-9A-Fa-f]{8}-?[0-9A-Fa-f]{4}-?[0-9A-Fa-f]{4}-?[0-9A-Fa-f]{4}-?[0-9A-Fa-f]{12}$|^[0-9A-Fa-f]{32}$")
INTEGER_PATTERN = re.compile(r"^[+-]?\d+$")

EXIT_SUCCESS = 0
EXIT_VALIDATION = 1
EXIT_ENVIRONMENT = 3


class RawNumber(str):
    """A JSON number kept as written, so formatting never changes its digits."""


def load_json(path, keep_numbers=False):
    with open(path, "r", encoding="utf-8-sig") as file:
        text = file.read()
    if keep_numbers:
        return json.loads(text, parse_int=RawNumber, parse_float=RawNumber, parse_constant=RawNumber)
    return json.loads(text)


# ---------------------------------------------------------------------------------------------------------------------
# Canonical form: the output of the engine's pretty JSON writer (TJsonWriter + TPrettyJsonPrintPolicy), with LF line ends.
# ---------------------------------------------------------------------------------------------------------------------

_ESCAPES = {"\\": "\\\\", "\n": "\\n", "\t": "\\t", "\b": "\\b", "\f": "\\f", "\r": "\\r", '"': '\\"'}


def _escape(text):
    out = ['"']
    for char in text:
        if char in _ESCAPES:
            out.append(_ESCAPES[char])
        elif ord(char) < 0x20:
            out.append("\\u%04x" % ord(char))
        else:
            out.append(char)
    out.append('"')
    return "".join(out)


class _PrettyWriter:
    # Tokens, as the engine writer tracks them.
    NONE, CURLY_OPEN, CURLY_CLOSE, SQUARE_OPEN, SQUARE_CLOSE, IDENTIFIER, COMMA, STRING, NUMBER, TRUE, FALSE, NULL = range(12)
    SHORT_VALUES = (NUMBER, TRUE, FALSE, NULL)

    def __init__(self):
        self.out = []
        self.indent = 0
        self.previous = self.NONE

    def _newline(self):
        self.out.append("\n" + "\t" * self.indent)

    def _comma_if_needed(self):
        if self.previous not in (self.CURLY_OPEN, self.SQUARE_OPEN, self.IDENTIFIER, self.COMMA, self.NONE):
            self.out.append(",")
            self.previous = self.COMMA

    def _identifier(self, name):
        self._comma_if_needed()
        self._newline()
        self.out.append(_escape(name) + ":")
        self.previous = self.IDENTIFIER

    def write(self, value, name=None):
        if isinstance(value, dict):
            if name is None:
                self._comma_if_needed()
                if self.previous != self.NONE:
                    self._newline()
            else:
                self._identifier(name)
                self._newline()
            self.out.append("{")
            self.indent += 1
            self.previous = self.CURLY_OPEN
            for key, item in value.items():
                self.write(item, key)
            self.indent -= 1
            self._newline()
            self.out.append("}")
            self.previous = self.CURLY_CLOSE
        elif isinstance(value, list):
            if name is None:
                self._comma_if_needed()
                if self.previous != self.NONE:
                    self._newline()
                self.out.append("[")
            else:
                self._identifier(name)
                self.out.append(" [")
            self.indent += 1
            self.previous = self.SQUARE_OPEN
            for item in value:
                self.write(item)
            self.indent -= 1
            if self.previous != self.SQUARE_OPEN:
                self._newline()
            self.out.append("]")
            self.previous = self.SQUARE_CLOSE
        elif isinstance(value, RawNumber) or (isinstance(value, (int, float)) and not isinstance(value, bool)):
            # The engine writes the numbers of the documents as raw JSON values.
            text = str(value) if isinstance(value, RawNumber) else json.dumps(value)
            if name is None:
                self._comma_if_needed()
                if self.previous in (self.TRUE, self.FALSE, self.SQUARE_OPEN):
                    self.out.append(" ")
                else:
                    self._newline()
            else:
                self._identifier(name)
                self.out.append(" ")
            self.out.append(text)
            self.previous = self.STRING
        elif isinstance(value, str):
            if name is None:
                self._comma_if_needed()
                self._newline()
            else:
                self._identifier(name)
                self.out.append(" ")
            self.out.append(_escape(value))
            self.previous = self.STRING
        else:
            token = self.TRUE if value is True else self.FALSE if value is False else self.NULL
            if name is None:
                self._comma_if_needed()
                if self.previous in self.SHORT_VALUES:
                    self.out.append(" ")
                else:
                    self._newline()
            else:
                self._identifier(name)
                self.out.append(" ")
            self.out.append("true" if value is True else "false" if value is False else "null")
            self.previous = token


def deterministic_guid_digits(seed):
    """The guid FJointPropertyCodec::MakeDeterministicGuid makes from a text, as 32 digits (EGuidFormats::Digits): the MD5 of
    the UTF-8 text read as four little-endian uint32. Joint derives node guids and text keys this way."""
    import hashlib
    digest = hashlib.md5(seed.encode("utf-8")).digest()
    return "".join("%08X" % int.from_bytes(digest[index:index + 4], "little") for index in range(0, 16, 4))


def deterministic_guid(seed):
    """The same guid as "XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX": the same text always gives the same guid."""
    digits = deterministic_guid_digits(seed)
    return "%s-%s-%s-%s-%s" % (digits[:8], digits[8:12], digits[12:16], digits[16:20], digits[20:])


def to_canonical_text(document):
    """Serialize like the editor does. Numbers parsed with keep_numbers=True keep their digits."""
    writer = _PrettyWriter()
    writer.write(document)
    return "".join(writer.out) + "\n"


# ---------------------------------------------------------------------------------------------------------------------
# Catalog
# ---------------------------------------------------------------------------------------------------------------------

class Catalog:
    def __init__(self, data, path):
        self.path = path
        self.data = data
        self.classes = {entry["class"]: entry for entry in data.get("classes", [])}
        self.structs = data.get("structs", {})
        self.objects = data.get("objects", {})
        self.enums = data.get("enums", {})
        self.node_kinds = data.get("nodeKinds", {})
        # The registered gameplay tags; None for a catalog written before the list (no check then).
        self.gameplay_tags = set(data["gameplayTags"]) if isinstance(data.get("gameplayTags"), list) else None

    @staticmethod
    def find(start):
        directory = os.path.abspath(start if os.path.isdir(start) else os.path.dirname(start))
        while True:
            candidate = os.path.join(directory, "JointScripts", "_schema", "joint-catalog.json")
            if os.path.isfile(candidate):
                return candidate
            # A document inside JointScripts finds the catalog next to it.
            candidate = os.path.join(directory, "_schema", "joint-catalog.json")
            if os.path.isfile(candidate):
                return candidate
            parent = os.path.dirname(directory)
            if parent == directory:
                return None
            directory = parent

    @classmethod
    def load(cls, explicit, start):
        path = explicit or cls.find(start)
        if not path or not os.path.isfile(path):
            raise FileNotFoundError("joint-catalog.json not found. Export it with -run=JointScript -op=catalog, or pass --catalog.")
        data = load_json(path)
        if data.get("format") != "joint-catalog":
            raise ValueError("%s is not a Joint catalog." % path)
        return cls(data, path)

    def find_classes(self, query):
        """Classes matching a path, a class name (with or without _C), or a part of it."""
        if query in self.classes:
            return [self.classes[query]]
        lowered = query.lower()

        def short_name(path):
            name = path.rsplit(".", 1)[-1]
            return name[:-2] if name.endswith("_C") else name

        exact = [entry for path, entry in self.classes.items() if short_name(path).lower() == lowered or path.rsplit(".", 1)[-1].lower() == lowered]
        if exact:
            return exact
        return [entry for path, entry in self.classes.items() if lowered in path.lower() or lowered in entry.get("displayName", "").lower()]


def describe_type(prop):
    kind = prop.get("type")
    if kind in ("array", "set"):
        return "%s<%s>" % (kind, describe_type(prop["element"]))
    if kind == "map":
        return "map<%s, %s>" % (describe_type(prop["key"]), describe_type(prop["value"]))
    for detail in ("enum", "struct", "class", "interface"):
        if detail in prop and prop[detail]:
            return "%s %s" % (kind, prop[detail].rsplit(".", 1)[-1])
    return kind


# ---------------------------------------------------------------------------------------------------------------------
# Validation
# ---------------------------------------------------------------------------------------------------------------------

class Report:
    def __init__(self, file):
        self.file = file
        self.messages = []

    def error(self, path, message):
        self.messages.append({"severity": "error", "path": path, "message": message})

    def warning(self, path, message):
        self.messages.append({"severity": "warning", "path": path, "message": message})

    @property
    def error_count(self):
        return sum(1 for message in self.messages if message["severity"] == "error")


def _type_name(value):
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "a boolean"
    if isinstance(value, (int, float)):
        return "a number"
    if isinstance(value, str):
        return "a string"
    if isinstance(value, list):
        return "an array"
    return "an object"


class Validator:
    def __init__(self, catalog, report):
        self.catalog = catalog
        self.report = report
        self.node_ids = {}
        self.composite_of_graph = {}

    # --- values -------------------------------------------------------------------------------------------------------

    def check_value(self, prop, value, path):
        if isinstance(value, dict) and "$export" in value:
            if not isinstance(value["$export"], str):
                self.report.error(path, "\"$export\" must be a string.")
            return

        if prop.get("fixedSize", 1) > 1 and "fixedSize" in prop:
            if not isinstance(value, list) or len(value) != prop["fixedSize"]:
                self.report.error(path, "expected an array of %d elements." % prop["fixedSize"])
                return
            element = dict(prop)
            del element["fixedSize"]
            for index, item in enumerate(value):
                self.check_value(element, item, "%s[%d]" % (path, index))
            return

        kind = prop.get("type")
        expect = lambda what: self.report.error(path, "expected %s, got %s." % (what, _type_name(value)))

        if kind == "bool":
            if not isinstance(value, bool):
                expect("a boolean")
        elif kind == "integer":
            if isinstance(value, bool) or not (isinstance(value, int) or (isinstance(value, float) and value.is_integer())
                                               or (isinstance(value, str) and INTEGER_PATTERN.match(value))):
                expect("an integer")
        elif kind == "number":
            if isinstance(value, bool) or not isinstance(value, (int, float, str)):
                expect("a number")
            elif isinstance(value, str) and value.strip().lower().lstrip("+-") not in ("inf", "infinity", "nan"):
                try:
                    float(value)
                except ValueError:
                    expect("a number")
        elif kind in ("string", "name"):
            if not isinstance(value, str):
                expect("a string")
        elif kind == "text":
            self.check_text(value, path)
        elif kind == "enum":
            if not isinstance(value, str):
                expect("an enum name string")
                return
            names = self.catalog.enums.get(prop.get("enum"), [])
            if names and value not in names and value.split("::")[-1] not in names:
                self.report.error(path, "[%s] is not a value of %s. Values: %s" % (value, prop["enum"].rsplit(".", 1)[-1], ", ".join(names)))
        elif kind == "gameplayTag":
            if not isinstance(value, str):
                expect("a gameplay tag string")
            else:
                self.check_gameplay_tag(value, path)
        elif kind == "gameplayTagContainer":
            if not isinstance(value, list) or not all(isinstance(tag, str) for tag in value):
                expect("an array of gameplay tag strings")
            else:
                for tag in value:
                    self.check_gameplay_tag(tag, path)
        elif kind == "guid":
            if not isinstance(value, str) or not GUID_PATTERN.match(value):
                expect("a guid string")
        elif kind == "nodeReference":
            self.check_node_reference(value, path, allow_path=True)
        elif kind in ("softObject", "softClass", "object", "class"):
            if value is None or isinstance(value, str):
                return
            if kind in ("softObject", "object") and self.is_node_reference(value):
                self.check_node_reference(value, path, allow_path=False)
                return
            expect("an object path string or null")
        elif kind == "instanced":
            self.check_instanced(prop, value, path)
        elif kind == "struct":
            self.check_struct(prop.get("struct"), value, path)
            self.check_node_pointer_restrictions(prop, value, path)
        elif kind in ("array", "set"):
            if not isinstance(value, list):
                expect("an array")
                return
            for index, item in enumerate(value):
                self.check_value(prop["element"], item, "%s[%d]" % (path, index))
        elif kind == "map":
            if isinstance(value, dict):
                for key, item in value.items():
                    self.check_value(prop["value"], item, "%s.%s" % (path, key))
            elif isinstance(value, list):
                for index, pair in enumerate(value):
                    if not isinstance(pair, dict) or "key" not in pair or "value" not in pair:
                        self.report.error("%s[%d]" % (path, index), "expected a {\"key\", \"value\"} object.")
                        continue
                    self.check_value(prop["key"], pair["key"], "%s[%d].key" % (path, index))
                    self.check_value(prop["value"], pair["value"], "%s[%d]" % (path, index))
            else:
                expect("an object or an array of {\"key\", \"value\"} objects")
        elif kind == "export":
            self.report.error(path, "this property has no JSON encoding. Use {\"$export\": text}.")

    def check_gameplay_tag(self, tag, path):
        """An empty tag is none; another one must be registered, when the catalog lists the tags."""
        if tag and self.catalog.gameplay_tags is not None and tag not in self.catalog.gameplay_tags:
            self.report.error(path, "gameplay tag [%s] is not registered." % tag)

    def check_text(self, value, path):
        if isinstance(value, str):
            return
        if not isinstance(value, dict):
            self.report.error(path, "expected a text object or a string, got %s." % _type_name(value))
            return
        if "$table" in value:
            if not isinstance(value.get("$table"), str) or not isinstance(value.get("key"), str):
                self.report.error(path, "a string table text needs the strings \"$table\" and \"key\".")
            return
        if not isinstance(value.get("$text"), str):
            self.report.error(path, "a text object needs \"$text\" or \"$table\".")
            return
        for field in ("ns", "key"):
            if field in value and not isinstance(value[field], str):
                self.report.error(path, "\"%s\" must be a string." % field)
        unknown = set(value) - {"$text", "ns", "key", "invariant"}
        if unknown:
            self.report.warning(path, "unknown text fields %s are ignored." % sorted(unknown))

    @staticmethod
    def is_node_reference(value):
        return isinstance(value, dict) and "$node" in value

    def check_node_reference(self, value, path, allow_path):
        if value is None or (allow_path and isinstance(value, str)):
            return
        if not self.is_node_reference(value):
            self.report.error(path, "expected a node reference {\"$node\": id} or null, got %s." % _type_name(value))
            return
        if value["$node"] not in self.node_ids:
            self.report.error(path, "node reference to an unknown node [%s]." % value["$node"])

    def check_node_pointer_restrictions(self, prop, value, path):
        """A node pointer (JointNodePointer) only accepts the exact classes of its allowedClasses, and none of its disallowedClasses."""
        allowed = prop.get("allowedClasses")
        disallowed = prop.get("disallowedClasses")
        if not (allowed or disallowed) or not isinstance(value, dict) or not self.is_node_reference(value.get("Node")):
            return
        info = self.node_ids.get(value["Node"]["$node"])
        node_class = info["node"].get("class") if info else None
        if not node_class:
            return
        if allowed and node_class not in allowed:
            self.report.error(path + ".Node", "this node pointer only accepts %s, not [%s]." % (", ".join(allowed), node_class))
        if disallowed and node_class in disallowed:
            self.report.error(path + ".Node", "this node pointer doesn't accept [%s]." % node_class)

    def check_properties(self, properties, values, path, owner, class_default_only=()):
        if values is None:
            return
        if not isinstance(values, dict):
            self.report.error(path, "expected an object of properties.")
            return
        by_name = {prop["name"]: prop for prop in properties}
        for name, value in values.items():
            if name.startswith("$"):
                continue
            prop = by_name.get(name)
            if prop is None and name in class_default_only:
                self.report.warning("%s.%s" % (path, name), "%s edits [%s] on the class only (not Instance Editable): the value is ignored. Remove it." % (owner, name))
                continue
            if prop is None:
                close = difflib.get_close_matches(name, list(by_name), n=1, cutoff=0.6)
                hint = " Did you mean [%s]?" % close[0] if close else ""
                self.report.error("%s.%s" % (path, name), "%s has no editable property [%s].%s" % (owner, name, hint))
                continue
            self.check_value(prop, value, "%s.%s" % (path, name))

    def check_struct(self, struct_path, value, path):
        if not isinstance(value, dict):
            self.report.error(path, "expected an object, got %s." % _type_name(value))
            return
        struct = self.catalog.structs.get(struct_path)
        if struct is None:
            self.report.warning(path, "struct [%s] is not in the catalog. Its fields are not checked." % struct_path)
            return
        self.check_properties(struct.get("fields", []), value, path, (struct_path or "").rsplit(".", 1)[-1])

    def check_instanced(self, prop, value, path):
        if value is None:
            return
        if self.is_node_reference(value):
            self.check_node_reference(value, path, allow_path=False)
            return
        if isinstance(value, str):
            return
        if not isinstance(value, dict) or not isinstance(value.get("$class"), str):
            self.report.error(path, "expected an instanced object {\"$class\": path, ...properties} or null.")
            return
        class_path = value["$class"]
        description = self.catalog.objects.get(class_path)
        if description is None:
            candidates = sorted(name for name, entry in self.catalog.objects.items() if entry.get("base") == prop.get("class"))
            self.report.error(path, "[%s] is not a known instanced class of %s. Known: %s" % (
                class_path, (prop.get("class") or "").rsplit(".", 1)[-1], ", ".join(candidates) or "none (regenerate the catalog?)"))
            return
        self.check_properties(description.get("properties", []), value, path, class_path.rsplit(".", 1)[-1])

    # --- document -----------------------------------------------------------------------------------------------------

    def check_fields(self, obj, allowed, path):
        for key in obj:
            if key not in allowed:
                self.report.error(path, "unknown field [%s]." % key)

    def collect_ids(self, nodes, graph_id, path, parent=None):
        for node in nodes if isinstance(nodes, list) else []:
            if not isinstance(node, dict):
                continue
            node_id = node.get("id")
            if not isinstance(node_id, str) or not node_id:
                continue
            if node_id in self.node_ids:
                self.report.error("%s/%s" % (path, node_id), "duplicated node id. Node ids must be unique in the document.")
            self.node_ids[node_id] = {"graph": graph_id, "node": node, "parent": parent}
            self.collect_ids(node.get("fragments"), graph_id, "%s/%s" % (path, node_id), node)

    def check_node(self, node, path, is_fragment):
        if not isinstance(node, dict):
            self.report.error(path, "nodes must be objects.")
            return
        self.check_fields(node, NODE_FIELDS, path)

        node_id = node.get("id")
        if not isinstance(node_id, str) or not node_id:
            self.report.error(path, "missing field [id].")
            node_id = "?"
        path = "%s/%s" % (path, node_id)

        kind = node.get("kind", "node")
        if kind not in KINDS:
            self.report.error(path, "unknown kind [%s]." % kind)
            return

        for field in ("class", "guid", "edClass", "graph", "tunnel", "comment"):
            if field in node and not isinstance(node[field], str):
                self.report.error(path, "field [%s] must be a string." % field)

        if "guid" in node and isinstance(node["guid"], str) and not GUID_PATTERN.match(node["guid"]):
            self.report.error(path, "[%s] is not a guid." % node["guid"])

        layout = node.get("layout")
        if layout is not None:
            if not isinstance(layout, dict):
                self.report.error(path, "field [layout] must be an object.")
            else:
                self.check_fields(layout, LAYOUT_FIELDS, path + "/layout")
                numeric = lambda key: isinstance(layout.get(key), (int, float)) and not isinstance(layout.get(key), bool)
                if not numeric("x") or not numeric("y"):
                    self.report.error(path + "/layout", "layout needs the numbers [x] and [y].")
                if ("w" in layout) != ("h" in layout) or ("w" in layout and not (numeric("w") and numeric("h"))):
                    self.report.error(path + "/layout", "layout size needs both numbers [w] and [h].")

        for field in ("props", "ed"):
            if field in node and not isinstance(node[field], dict):
                self.report.error(path, "field [%s] must be an object." % field)

        # The format's own data: strings only. Joint keeps it and never reads it.
        meta = node.get("meta")
        if meta is not None:
            if not isinstance(meta, dict):
                self.report.error(path, "field [meta] must be an object.")
            else:
                for key, value in meta.items():
                    if not isinstance(value, str):
                        self.report.error(path + "/meta", "[%s] must be a string." % key)

        if is_fragment and kind != "node":
            self.report.error(path, "a fragment must be a [node], not a [%s]." % kind)

        if kind == "node":
            class_path = node.get("class")
            if not isinstance(class_path, str) or not class_path:
                self.report.error(path, "a node needs [class].")
            else:
                entry = self.catalog.classes.get(class_path)
                if entry is None:
                    matches = [match["class"] for match in self.catalog.find_classes(class_path.rsplit(".", 1)[-1])]
                    matches = matches or difflib.get_close_matches(class_path, list(self.catalog.classes), n=3, cutoff=0.8)
                    hint = " Did you mean %s?" % ", ".join(matches[:3]) if matches else ""
                    self.report.error(path, "unknown node class [%s].%s" % (class_path, hint))
                else:
                    if entry.get("abstract"):
                        self.report.error(path, "[%s] is abstract." % class_path)
                    if entry.get("deprecated"):
                        self.report.warning(path, "[%s] is deprecated." % class_path)
                    if is_fragment and entry.get("kind") != "fragment":
                        self.report.error(path, "[%s] is not a fragment class. Only fragments can be attached." % class_path)
                    if not is_fragment and entry.get("kind") == "fragment":
                        self.report.error(path, "[%s] is a fragment class. Attach it under a node's [fragments]." % class_path)
                    self.check_properties(entry.get("properties", []), node.get("props"), path + "/props", class_path.rsplit(".", 1)[-1], entry.get("classDefaultOnly", ()))
        elif "props" in node:
            hint = " Put the Joint manager properties in the document's [props]." if kind == "manager" else ""
            self.report.error(path, "a [%s] node has no node instance properties.%s" % (kind, hint))

        if kind == "composite" and not node.get("graph"):
            self.report.error(path, "a composite node needs [graph].")
        if "graph" in node and kind != "composite":
            self.report.error(path, "only a composite node has [graph].")
        if "tunnel" in node and (kind != "tunnel" or node["tunnel"] not in ("entry", "exit")):
            self.report.error(path, "[tunnel] is [entry] or [exit], on a tunnel node.")
        pins = node.get("pins")
        if pins is not None:
            if kind != "composite":
                self.report.error(path, "only a composite node has [pins].")
            elif not isinstance(pins, dict):
                self.report.error(path, "field [pins] must be an object with the arrays [in] and [out].")
            else:
                self.check_fields(pins, {"in", "out"}, path + "/pins")
                for side in ("in", "out"):
                    names = pins.get(side, [])
                    if not isinstance(names, list) or not all(isinstance(name, str) and name and "#" not in name for name in names):
                        self.report.error(path + "/pins", "[%s] must be pin names: non-empty strings without '#'." % side)
                    elif len(set(names)) != len(names):
                        self.report.error(path + "/pins", "a pin name repeats in [%s]." % side)

        fragments = node.get("fragments")
        if fragments is not None:
            if not isinstance(fragments, list):
                self.report.error(path, "field [fragments] must be an array.")
            else:
                if kind not in ("node", "manager"):
                    self.report.error(path, "a [%s] node can't have fragments." % kind)
                for fragment in fragments:
                    self.check_node(fragment, path, True)

    def pin_names(self, node_id):
        """Default pin names of a node, or None when they can't be known offline."""
        info = self.node_ids.get(node_id)
        if not info:
            return None
        node = info["node"]
        kind = node.get("kind", "node")
        if kind == "node":
            entry = self.catalog.classes.get(node.get("class"))
            pins = entry.get("pins") if entry else None
        elif kind in ("manager", "reroute", "connector"):
            pins = self.catalog.node_kinds.get(kind, {}).get("pins")
        elif kind == "composite":
            declared = node.get("pins") if isinstance(node.get("pins"), dict) else {}
            return {(name, "input") for name in declared.get("in", [])} | {(name, "output") for name in declared.get("out", [])}
        elif kind == "tunnel":
            composite = self.composite_of_graph.get(info["graph"])
            declared = composite.get("pins") if composite and isinstance(composite.get("pins"), dict) else None
            if declared is None or node.get("tunnel") not in ("entry", "exit"):
                return None
            if node["tunnel"] == "entry":
                return {(name, "output") for name in declared.get("in", [])}
            return {(name, "input") for name in declared.get("out", [])}
        else:
            pins = None
        if pins is None:
            return None
        return {(pin["name"], pin["direction"]) for pin in pins}

    def indexed_pin(self, node, pin, direction):
        """An output pin made from an array of JointNodes (ex, OutputPinNodes of a randomizer): its index in the array."""
        if direction != "output" or not pin.isdigit() or node.get("kind", "node") != "node":
            return False
        entry = self.catalog.classes.get(node.get("class")) or {}
        for prop in entry.get("properties", []):
            element = prop.get("element") or {}
            value = (node.get("props") or {}).get(prop["name"])
            if prop.get("type") == "array" and (element.get("struct") or "").endswith(".JointNodes") and isinstance(value, list):
                if int(pin) < len(value):
                    return True
        return False

    def check_link(self, link, graph_id, path):
        if not isinstance(link, dict):
            self.report.error(path, "links must be objects.")
            return
        self.check_fields(link, LINK_FIELDS, path)
        via = link.get("via")
        if via is not None and not (isinstance(via, list) and all(isinstance(point, list) and len(point) == 2 for point in via)):
            self.report.error(path, "[via] must be points: [x, y].")
        for field in LINK_REQUIRED:
            if not isinstance(link.get(field), str) or not link.get(field):
                self.report.error(path, "missing field [%s]." % field)
                return

        for end, pin_field, direction in (("from", "fromPin", "output"), ("to", "toPin", "input")):
            node_id = link[end]
            info = self.node_ids.get(node_id)
            if info is None:
                self.report.error(path, "link refers to an unknown node [%s]." % node_id)
                continue
            if info["graph"] != graph_id:
                self.report.error(path, "node [%s] is in the graph [%s], not in [%s]." % (node_id, info["graph"], graph_id))
            pins = self.pin_names(node_id)
            if pins is not None and (link[pin_field], direction) not in pins and not self.indexed_pin(info["node"], link[pin_field], direction):
                known = sorted(name for name, pin_direction in pins if pin_direction == direction)
                self.report.warning(path, "[%s] is not a default %s pin of [%s] (default: %s). Nodes can add pins from their properties - check with -op=validate." % (
                    link[pin_field], direction, node_id, ", ".join(known) or "none"))

    def validate(self, document):
        if not isinstance(document, dict):
            self.report.error("document", "the document must be a JSON object.")
            return
        self.check_fields(document, DOCUMENT_FIELDS, "document")
        if document.get("format") != FORMAT_NAME:
            self.report.error("document", "format must be [%s]." % FORMAT_NAME)
        if document.get("version") != FORMAT_VERSION:
            self.report.error("document", "version must be %d." % FORMAT_VERSION)
        asset = document.get("asset")
        if not isinstance(asset, str) or not asset.startswith("/"):
            self.report.error("document", "asset must be a package path, ex) /Game/Narrative/JM_Foo")

        graphs = document.get("graphs")
        if not isinstance(graphs, list) or not graphs:
            self.report.error("document", "needs at least the root graph in [graphs].")
            return

        graph_ids = set()
        self.composite_of_graph = {}
        for graph in graphs:
            for node in (graph.get("nodes") or []) if isinstance(graph, dict) and isinstance(graph.get("nodes"), list) else []:
                if isinstance(node, dict) and node.get("kind") == "composite" and isinstance(node.get("graph"), str):
                    if node["graph"] in self.composite_of_graph:
                        self.report.error("graphs/%s/%s" % (graph.get("id"), node.get("id")), "the graph [%s] already has a composite node." % node["graph"])
                    self.composite_of_graph[node["graph"]] = node
        for index, graph in enumerate(graphs):
            if not isinstance(graph, dict):
                self.report.error("graphs", "graphs must be objects.")
                continue
            graph_id = graph.get("id")
            if not isinstance(graph_id, str) or not graph_id:
                self.report.error("graphs", "missing field [id].")
                continue
            if graph_id in graph_ids:
                self.report.error("graphs/" + graph_id, "duplicated graph id.")
            graph_ids.add(graph_id)
            if index == 0 and graph_id != ROOT_GRAPH_ID:
                self.report.error("graphs/" + graph_id, "the first graph must be the root graph [%s]." % ROOT_GRAPH_ID)
            self.check_fields(graph, GRAPH_FIELDS, "graphs/" + graph_id)
            if graph_id != ROOT_GRAPH_ID and graph_id not in self.composite_of_graph:
                self.report.error("graphs/" + graph_id, "no composite node refers to this graph.")
            self.collect_ids(graph.get("nodes"), graph_id, "graphs/" + graph_id)

        if "props" in document:
            if not isinstance(document["props"], dict):
                self.report.error("document", "field [props] must be an object.")

        manager_count = 0
        for graph in graphs:
            if not isinstance(graph, dict) or not isinstance(graph.get("id"), str):
                continue
            path = "graphs/" + graph["id"]
            nodes = graph.get("nodes", [])
            if not isinstance(nodes, list):
                self.report.error(path, "field [nodes] must be an array.")
                continue
            for node in nodes:
                self.check_node(node, path, False)
                if isinstance(node, dict) and node.get("kind") == "manager":
                    manager_count += 1
                    if graph["id"] != ROOT_GRAPH_ID:
                        self.report.error(path, "the manager node must be in the root graph.")
                if isinstance(node, dict) and node.get("kind") == "composite" and node.get("graph") not in graph_ids:
                    self.report.error("%s/%s" % (path, node.get("id")), "composite node refers to an unknown graph [%s]." % node.get("graph"))
            links = graph.get("links", [])
            if not isinstance(links, list):
                self.report.error(path, "field [links] must be an array.")
                continue
            for index, link in enumerate(links):
                self.check_link(link, graph["id"], "%s/links[%d]" % (path, index))

        if manager_count == 0:
            self.report.error("graphs/root", "the root graph needs the manager node {\"id\": \"manager\", \"kind\": \"manager\"}. The apply never removes it.")
        elif manager_count > 1:
            self.report.error("graphs/root", "only one manager node is allowed.")


# ---------------------------------------------------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------------------------------------------------

def command_validate(args):
    reports = []
    catalogs = {}
    exit_code = EXIT_SUCCESS

    for file in args.files:
        report = Report(file)
        reports.append(report)
        try:
            document = load_json(file)
        except (OSError, ValueError) as error:
            report.error("document", "can't read the JSON: %s" % error)
            exit_code = max(exit_code, EXIT_VALIDATION if isinstance(error, ValueError) else EXIT_ENVIRONMENT)
            continue

        try:
            catalog_path = args.catalog or Catalog.find(file) or Catalog.find(os.getcwd())
            if catalog_path not in catalogs:
                catalogs[catalog_path] = Catalog.load(catalog_path, file)
            catalog = catalogs[catalog_path]
        except (OSError, ValueError) as error:
            report.error("catalog", str(error))
            exit_code = EXIT_ENVIRONMENT
            continue

        Validator(catalog, report).validate(document)
        if report.error_count:
            exit_code = max(exit_code, EXIT_VALIDATION)

    if args.json:
        print(json.dumps({"exitCode": exit_code, "results": [
            {"file": report.file, "succeeded": report.error_count == 0, "messages": report.messages} for report in reports]},
            indent=2, ensure_ascii=False))
    else:
        for report in reports:
            print("%s: %s" % ("FAIL" if report.error_count else "ok", report.file))
            for message in report.messages:
                print("  %s: %s: %s" % (message["severity"], message["path"], message["message"]))
    return exit_code


def command_format(args):
    exit_code = EXIT_SUCCESS
    for file in args.files:
        try:
            with open(file, "r", encoding="utf-8-sig") as handle:
                original = handle.read()
            canonical = to_canonical_text(json.loads(original, parse_int=RawNumber, parse_float=RawNumber, parse_constant=RawNumber))
        except (OSError, ValueError) as error:
            print("error: %s: %s" % (file, error))
            exit_code = EXIT_ENVIRONMENT
            continue
        if canonical == original.replace("\r\n", "\n") and "\r" not in original:
            continue
        if args.check:
            print("needs formatting: %s" % file)
            exit_code = max(exit_code, EXIT_VALIDATION)
        else:
            with open(file, "w", encoding="utf-8", newline="") as handle:
                handle.write(canonical)
            print("formatted: %s" % file)
    return exit_code


def command_classes(args):
    catalog = Catalog.load(args.catalog, os.getcwd())
    for path, entry in sorted(catalog.classes.items()):
        if entry.get("abstract"):
            continue
        if args.kind and entry.get("kind") != args.kind:
            continue
        if args.filter and args.filter.lower() not in path.lower() and args.filter.lower() not in entry.get("displayName", "").lower():
            continue
        print("%-8s %-40s %s" % (entry.get("kind"), entry.get("displayName", ""), path))
    return EXIT_SUCCESS


def command_describe(args):
    catalog = Catalog.load(args.catalog, os.getcwd())
    matches = catalog.find_classes(args.name)
    if not matches:
        print("No node class matches [%s]." % args.name)
        return EXIT_VALIDATION
    if len(matches) > 1 and not args.all:
        print("Several classes match [%s]; be more specific or pass --all:" % args.name)
        for entry in matches:
            print("  %s" % entry["class"])
        return EXIT_VALIDATION

    for entry in matches:
        if args.json:
            print(json.dumps(entry, indent=2, ensure_ascii=False))
            continue
        print("%s  (%s%s)" % (entry["class"], entry.get("kind"), ", abstract" if entry.get("abstract") else ""))
        # "details" is the whole class comment (what the node does while it plays is often after the first line), "description" its first line.
        for text_line in (entry.get("details") or entry.get("description") or "").splitlines():
            print("  %s" % text_line.rstrip())
        if entry.get("edClass"):
            print("  editor node: %s" % entry["edClass"])
        if "pins" in entry:
            pins = ", ".join("%s (%s)" % (pin["name"], pin["direction"]) for pin in entry["pins"]) or "none"
            print("  default pins: %s" % pins)
        print("  properties:")
        for prop in entry.get("properties", []):
            line = "    %-32s %s" % (prop["name"], describe_type(prop))
            if prop.get("type") == "enum" and prop.get("enum") in catalog.enums:
                line += "  [%s]" % ", ".join(catalog.enums[prop["enum"]])
            if prop.get("allowedClasses"):
                line += "  (accepts only: %s)" % ", ".join(path.rsplit(".", 1)[-1] for path in prop["allowedClasses"])
            if prop.get("disallowedClasses"):
                line += "  (refuses: %s)" % ", ".join(path.rsplit(".", 1)[-1] for path in prop["disallowedClasses"])
            if "default" in prop:
                default = json.dumps(prop["default"], ensure_ascii=False)
                line += "  = %s" % (default if len(default) <= 60 else default[:57] + "...")
            if prop.get("description"):
                line += "  - %s" % prop["description"]
            print(line)
            # The rest of a property comment, under its line.
            details = prop.get("details", "").splitlines()
            if details and details[0].strip() == prop.get("description", "").strip():
                details = details[1:]
            for text_line in details:
                if text_line.strip():
                    print("        %s" % text_line.strip())
        if entry.get("classDefaultOnly"):
            print("  edited on the class only (not in documents): %s" % ", ".join(entry["classDefaultOnly"]))
        print()
    return EXIT_SUCCESS


def command_new(args):
    if not args.asset.startswith("/"):
        print("error: the asset must be a package path, ex) /Game/Narrative/JM_Greeting")
        return EXIT_ENVIRONMENT
    document = {
        "format": FORMAT_NAME,
        "version": RawNumber(str(FORMAT_VERSION)),
        "asset": args.asset,
        "graphs": [{"id": ROOT_GRAPH_ID, "nodes": [{"id": "manager", "kind": "manager"}], "links": []}],
    }
    text = to_canonical_text(document)
    if args.out:
        if os.path.exists(args.out) and not args.force:
            print("error: %s exists. Pass --force to overwrite it." % args.out)
            return EXIT_ENVIRONMENT
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w", encoding="utf-8", newline="") as handle:
            handle.write(text)
        print("wrote: %s" % args.out)
    else:
        sys.stdout.write(text)
    return EXIT_SUCCESS


def main(argv=None):
    parser = argparse.ArgumentParser(description="Joint text documents without the engine.")
    parser.add_argument("--catalog", help="Path of joint-catalog.json. Found from the document or the current directory when omitted.")
    commands = parser.add_subparsers(dest="command", required=True)

    validate = commands.add_parser("validate", help="Check documents against the format and the catalog.")
    validate.add_argument("files", nargs="+")
    validate.add_argument("--json", action="store_true", help="Print a JSON report.")
    validate.set_defaults(run=command_validate)

    format_parser = commands.add_parser("format", help="Rewrite documents in the canonical form.")
    format_parser.add_argument("files", nargs="+")
    format_parser.add_argument("--check", action="store_true", help="Only report the files that need formatting.")
    format_parser.set_defaults(run=command_format)

    classes = commands.add_parser("classes", help="List the node classes.")
    classes.add_argument("--kind", choices=["base", "fragment"])
    classes.add_argument("--filter")
    classes.set_defaults(run=command_classes)

    describe = commands.add_parser("describe", help="Show the properties and pins of a node class.")
    describe.add_argument("name")
    describe.add_argument("--all", action="store_true", help="Show every matching class.")
    describe.add_argument("--json", action="store_true")
    describe.set_defaults(run=command_describe)

    new = commands.add_parser("new", help="An empty document for a new Joint manager.")
    new.add_argument("asset")
    new.add_argument("--out")
    new.add_argument("--force", action="store_true")
    new.set_defaults(run=command_new)

    args = parser.parse_args(argv)
    try:
        return args.run(args)
    except (OSError, ValueError) as error:
        print("error: %s" % error)
        return EXIT_ENVIRONMENT


if __name__ == "__main__":
    sys.exit(main())
