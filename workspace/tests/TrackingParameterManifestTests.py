"""Validate the v1.23 tracking parameter manifest and source audit."""

from __future__ import annotations

import ast
import hashlib
import json
import math
import re
from pathlib import Path
from typing import Any, Callable, Iterable


ROOT = Path(__file__).resolve().parents[1]
MANIFEST_PATH = ROOT / "TRACKING_PARAMETERS.json"
SOURCE_FILES = (
    "src/AimRuntime.cpp",
    "src/GlobalMotionEstimator.cpp",
    "src/autoAim.cpp",
    "src/detector/OnnxDetector.cpp",
    "src/main.cpp",
)
HEADER_FILES = ("include/GlobalMotionEstimator.hpp",)
EXPECTED_SCHEMA = "aimer.v1.23.tracking-parameters.v1"
EXPECTED_ENTRY_COUNT = 133
EXPECTED_BINDING_COUNT = 117
EXPECTED_A14_PARAMETERS = {
    "observer.measurement_box_height_reference":
        ("测量框高参考值", 64.0, 1.0, 320.0, 0.1, True, "observer", False),
    "observer.measurement_box_height_floor":
        ("测量框高下限", 16.0, 1.0, 320.0, 0.1, True, "observer", False),
    "observer.measurement_scale_min":
        ("测量噪声尺度下限", 1.0, 1.0, 2.0, 0.01, True, "observer", False),
    "observer.measurement_scale_max":
        ("测量噪声尺度上限", 2.0, 1.0, 2.0, 0.01, True, "observer", False),
    "observer.measurement_std_x_base":
        ("X轴基础测量标准差", 1.5, 0.10, 3.0, 0.01, True, "observer", False),
    "observer.measurement_std_y_base":
        ("Y轴基础测量标准差", 1.0, 0.10, 3.0, 0.01, True, "observer", False),
    "control.bandwidth_min":
        ("控制器带宽下限", 20.0, 0.0, 500.0, 0.1, False, "none", True),
    "control.bandwidth_max":
        ("控制器带宽上限", 70.0, 0.0, 500.0, 0.1, False, "none", True),
}
ENTRY_FIELDS = {
    "name",
    "label_zh",
    "module",
    "type",
    "default",
    "value",
    "min",
    "max",
    "step",
    "unit",
    "hot_reload",
    "reset_scope",
    "coordinate_space",
    "constraints",
    "read_only",
    "source",
    "conversion_reason",
    "audit_status",
}
MODULE_FIELDS = {"id", "label_zh", "editable"}
NUMERIC_TYPES = {"float", "integer"}
ALLOWED_TYPES = NUMERIC_TYPES | {"boolean"}
ALLOWED_AUDIT_STATUS = {"runtime_tunable", "fixed_contract"}
DECLARATION_RE = re.compile(
    r"(?:(?:static|inline)\s+)*constexpr\s+"
    r"(?:float|double|int|unsigned\s+short|unsigned\s+int|"
    r"std::size_t|size_t)\s+"
    r"(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*=\s*(?P<expression>[^;]+);",
    re.MULTILINE | re.DOTALL,
)
CJK_RE = re.compile(r"[\u3400-\u9fff]")
CPP_COMMENT_RE = re.compile(r"//[^\n]*|/\*.*?\*/", re.DOTALL)
CPP_NAMESPACE_RE = re.compile(r"(?:[A-Za-z_][A-Za-z0-9_]*::)+")
CPP_SUFFIX_RE = re.compile(
    r"(?P<number>(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)[fFuUlL]+\b"
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def is_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def finite_number(value: Any, label: str) -> float:
    require(is_number(value), f"{label} must be numeric")
    converted = float(value)
    require(math.isfinite(converted), f"{label} must be finite")
    return converted


def close(left: Any, right: Any, tolerance: float = 1e-6) -> bool:
    return math.isclose(
        finite_number(left, "left"),
        finite_number(right, "right"),
        rel_tol=0.0,
        abs_tol=tolerance,
    )


def strip_cpp_comments(text: str) -> str:
    return CPP_COMMENT_RE.sub(
        lambda match: "\n" * match.group(0).count("\n"), text
    )


def parse_declarations(path: Path) -> dict[str, str]:
    text = strip_cpp_comments(path.read_text(encoding="utf-8"))
    declarations: dict[str, str] = {}
    for match in DECLARATION_RE.finditer(text):
        name = match.group("name")
        require(name not in declarations, f"duplicate constexpr declaration: {path}::{name}")
        declarations[name] = match.group("expression").strip()
    return declarations


def normalize_cpp_expression(expression: str) -> str:
    normalized = CPP_NAMESPACE_RE.sub("", expression)
    return CPP_SUFFIX_RE.sub(r"\g<number>", normalized).strip()


def evaluate_expression(
    expression: str,
    resolve_name: Callable[[str], float],
) -> float:
    tree = ast.parse(normalize_cpp_expression(expression), mode="eval")

    def evaluate(node: ast.AST) -> float:
        if isinstance(node, ast.Expression):
            return evaluate(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)):
            return float(node.value)
        if isinstance(node, ast.Name):
            return float(resolve_name(node.id))
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
            value = evaluate(node.operand)
            return value if isinstance(node.op, ast.UAdd) else -value
        if isinstance(node, ast.BinOp) and isinstance(
            node.op, (ast.Add, ast.Sub, ast.Mult, ast.Div)
        ):
            left, right = evaluate(node.left), evaluate(node.right)
            if isinstance(node.op, ast.Add):
                return left + right
            if isinstance(node.op, ast.Sub):
                return left - right
            if isinstance(node.op, ast.Mult):
                return left * right
            return left / right
        raise ValueError(f"unsupported constexpr expression: {expression}")

    return evaluate(tree)


def make_resolver(
    declarations: dict[str, str],
    external: Callable[[str], float] | None = None,
) -> Callable[[str], float]:
    cache: dict[str, float] = {}
    resolving: set[str] = set()

    def resolve(name: str) -> float:
        if name in cache:
            return cache[name]
        if name in resolving:
            raise ValueError(f"cyclic constexpr expression: {name}")
        if name not in declarations:
            if external is None:
                raise ValueError(f"unknown constexpr name: {name}")
            return external(name)
        resolving.add(name)
        try:
            value = evaluate_expression(declarations[name], resolve)
        finally:
            resolving.remove(name)
        require(math.isfinite(value), f"constexpr {name} must be finite")
        cache[name] = value
        return value

    return resolve


def validate_entry(entry: dict[str, Any], names: set[str], modules: set[str]) -> None:
    name = entry.get("name", "<unnamed>")
    require(set(entry) == ENTRY_FIELDS, f"{name} has incomplete or unexpected fields")
    require(isinstance(name, str) and name, "parameter name must be non-empty")
    require(CJK_RE.search(entry["label_zh"]) is not None, f"{name} label_zh must contain Chinese")
    require(entry["module"] in modules, f"{name} has an unknown module")
    require(entry["type"] in ALLOWED_TYPES, f"{name} has an unsupported type")
    require(isinstance(entry["unit"], str) and entry["unit"], f"{name} unit is empty")
    require(isinstance(entry["reset_scope"], str) and entry["reset_scope"], f"{name} reset_scope is empty")
    require(
        isinstance(entry["coordinate_space"], str) and entry["coordinate_space"],
        f"{name} coordinate_space is empty",
    )
    require(isinstance(entry["source"], str) and entry["source"], f"{name} source is empty")
    require(
        isinstance(entry["conversion_reason"], str) and entry["conversion_reason"],
        f"{name} conversion_reason is empty",
    )
    require(isinstance(entry["hot_reload"], bool), f"{name} hot_reload must be boolean")
    require(isinstance(entry["read_only"], bool), f"{name} read_only must be boolean")
    require(entry["audit_status"] in ALLOWED_AUDIT_STATUS, f"{name} has an invalid audit_status")
    require(isinstance(entry["constraints"], list), f"{name} constraints must be a list")
    require(entry["default"] == entry["value"], f"{name} default/value mismatch")
    if entry["type"] == "boolean":
        require(isinstance(entry["default"], bool), f"{name} boolean default is invalid")
        require(entry["min"] is None and entry["max"] is None and entry["step"] is None,
                f"{name} boolean range must be null")
    else:
        default = finite_number(entry["default"], f"{name}.default")
        minimum = finite_number(entry["min"], f"{name}.min")
        maximum = finite_number(entry["max"], f"{name}.max")
        step = finite_number(entry["step"], f"{name}.step")
        require(minimum <= maximum, f"{name} min must not exceed max")
        require(step > 0.0, f"{name} step must be positive")
        require(minimum <= default <= maximum, f"{name} default is outside its range")
        if entry["type"] == "integer":
            require(isinstance(entry["default"], int) and not isinstance(entry["default"], bool),
                    f"{name} integer default is not an integer")
    if entry["read_only"]:
        require(not entry["hot_reload"], f"{name} read-only parameter cannot hot reload")
        require(entry["reset_scope"] == "none", f"{name} read-only parameter must reset_scope=none")
        require(entry["audit_status"] == "fixed_contract", f"{name} read-only audit status is invalid")
    else:
        require(entry["hot_reload"], f"{name} editable parameter must hot reload")
        require(entry["audit_status"] == "runtime_tunable", f"{name} editable audit status is invalid")


def validate_constraint(constraint: dict[str, Any], values: dict[str, Any]) -> None:
    identifier = constraint.get("id", "<unnamed>")
    require(isinstance(identifier, str) and identifier, "constraint id is empty")
    kind = constraint.get("type")
    parameters = constraint.get("parameters")
    require(kind in {"ordered", "sum_equals", "less_equal", "derived_equals", "greater_equal"},
            f"{identifier} has an unsupported constraint type")
    require(isinstance(parameters, list) and parameters, f"{identifier} parameters are missing")
    require(len(parameters) == len(set(parameters)), f"{identifier} repeats a parameter")
    require(all(parameter in values for parameter in parameters), f"{identifier} references an unknown parameter")
    numbers = [finite_number(values[parameter], f"{identifier}.{parameter}") for parameter in parameters]
    if kind == "ordered":
        require(all(left <= right + 1e-9 for left, right in zip(numbers, numbers[1:])),
                f"{identifier} ordering is violated")
    elif kind == "sum_equals":
        require(close(sum(numbers), constraint.get("value")), f"{identifier} sum is violated")
    elif kind == "less_equal":
        require(len(numbers) == 2 and numbers[0] <= numbers[1] + 1e-9,
                f"{identifier} less_equal is violated")
    elif kind == "greater_equal":
        require(len(numbers) == 1 and numbers[0] >= finite_number(constraint.get("value"), identifier),
                f"{identifier} greater_equal is violated")
    else:
        require(len(numbers) == 3 and close(numbers[0], numbers[1] * numbers[1] * numbers[2]),
                f"{identifier} derived value is violated")
    require(isinstance(constraint.get("rule"), str) and constraint["rule"],
            f"{identifier} rule is empty")


def validate_source_audit(manifest: dict[str, Any], values: dict[str, Any]) -> None:
    audit = manifest.get("source_constant_audit")
    require(isinstance(audit, dict), "source_constant_audit is missing")
    require(tuple(audit.get("scanned_files", ())) == SOURCE_FILES, "source audit file list is stale")
    bindings = manifest.get("source_bindings")
    require(isinstance(bindings, list), "source_bindings is missing")
    require(len(bindings) == EXPECTED_BINDING_COUNT, "source binding count is stale")
    require(audit.get("named_constant_binding_count") == len(bindings),
            "source audit binding count is stale")

    header_declarations: dict[str, str] = {}
    for relative_path in HEADER_FILES:
        header_declarations.update(parse_declarations(ROOT / relative_path))
    header_resolver = make_resolver(header_declarations)
    declarations_by_file: dict[str, dict[str, str]] = {
        relative_path: parse_declarations(ROOT / relative_path)
        for relative_path in SOURCE_FILES
    }

    binding_keys: set[tuple[str, str]] = set()
    bound_keys: set[tuple[str, str]] = set()
    for binding in bindings:
        require(set(binding) == {"symbol", "parameter", "source_file", "scale", "kind"},
                f"invalid source binding fields: {binding}")
        key = (binding["source_file"], binding["symbol"])
        require(key not in binding_keys, f"duplicate source binding: {key}")
        binding_keys.add(key)
        require(binding["source_file"] in SOURCE_FILES, f"binding points outside audit files: {key}")
        require(binding["parameter"] in values, f"binding references unknown parameter: {key}")
        require(binding["kind"] in {"named_constant", "derived_constant", "duplicate_contract_constant"},
                f"invalid binding kind: {key}")
        scale = finite_number(binding["scale"], f"{key}.scale")
        require(scale > 0.0, f"{key}.scale must be positive")
        declarations = declarations_by_file[binding["source_file"]]
        require(binding["symbol"] in declarations, f"source declaration is missing: {key}")
        resolver = make_resolver(declarations, header_resolver)
        actual = resolver(binding["symbol"]) * scale
        require(close(values[binding["parameter"]], actual),
                f"{key} does not match manifest value: source={actual}, manifest={values[binding['parameter']]}")
        bound_keys.add(key)

    audit_only = audit.get("audit_only_named_constants")
    require(isinstance(audit_only, list), "audit_only_named_constants is missing")
    audit_keys: set[tuple[str, str]] = set()
    for item in audit_only:
        require(set(item) == {"symbol", "source_file", "reason"}, f"invalid audit-only entry: {item}")
        key = (item["source_file"], item["symbol"])
        require(key not in audit_keys, f"duplicate audit-only entry: {key}")
        audit_keys.add(key)
        require(item["source_file"] in SOURCE_FILES, f"audit-only entry points outside audit files: {key}")
        require(isinstance(item["reason"], str) and item["reason"], f"audit-only reason is empty: {key}")
        require(item["symbol"] in declarations_by_file[item["source_file"]],
                f"audit-only source declaration is missing: {key}")
    require(not bound_keys & audit_keys, "a source constant cannot be both bound and audit-only")

    all_declared_keys = {
        (relative_path, name)
        for relative_path, declarations in declarations_by_file.items()
        for name in declarations
        if re.fullmatch(r"[A-Z][A-Z0-9_]*", name)
    }
    expected_unregistered = sorted(all_declared_keys - bound_keys - audit_keys)
    reported_unregistered = audit.get("unregistered_named_constants", [])
    require(reported_unregistered == expected_unregistered,
            f"unregistered named constants mismatch: expected {expected_unregistered}, got {reported_unregistered}")

    literal_audit = audit.get("literal_audit")
    require(isinstance(literal_audit, list) and literal_audit, "literal_audit is missing")
    for item in literal_audit:
        require(set(item) == {"source_file", "location", "classification", "literals", "reason"},
                f"invalid literal audit entry: {item}")
        require(item["source_file"] in SOURCE_FILES, f"literal audit file is outside scan: {item}")
        require(isinstance(item["literals"], list) and item["literals"], f"literal audit has no literals: {item}")
        require(isinstance(item["reason"], str) and item["reason"], f"literal audit reason is empty: {item}")


def main() -> int:
    frozen_path = ROOT.parent / "docs/baseline/fixtures/TRACKING_PARAMETERS.json"
    frozen_bytes = frozen_path.read_bytes()
    require(hashlib.sha256(frozen_bytes).hexdigest().upper()
            == "5F9DFC1FDAE53F8DA073ED9B4B7656CA457BE9BCDA08DD12BDE97BEC802794CC",
            "frozen 129-parameter manifest bytes must remain unchanged")
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    frozen = json.loads(frozen_bytes)
    require(MANIFEST_PATH.read_bytes() == (ROOT / "contracts/TRACKING_PARAMETERS.json").read_bytes(),
            "current manifest copies must be byte-identical")
    require(manifest["parameter_entries"][:129] == frozen["parameter_entries"],
            "all existing definitions, defaults and constraints must be preserved")
    require({key: value for key, value in manifest.items() if key not in ("parameter_entries", "parameter_count")}
            == {key: value for key, value in frozen.items() if key not in ("parameter_entries", "parameter_count")},
            "existing format, constraints and source audit must remain unchanged")
    axes = manifest["parameter_entries"][129:]
    require([entry["name"] for entry in axes] == [
        "control.x_enabled", "control.y_enabled",
        "control.x_tracking_ratio", "control.y_tracking_ratio"],
        "exactly the four approved axis parameters must be appended")
    for entry in axes:
        require(entry["module"] == "control" and entry["reset_scope"] == "all"
                and entry["hot_reload"] is True and entry["read_only"] is False,
                "axis parameters must use the existing atomic reset contract")
        require((entry["type"] == "boolean" and entry["default"] is True)
                if entry["name"].endswith("_enabled") else
                (entry["type"] == "float" and entry["default"] == 1.0
                 and entry["min"] == 0.5 and entry["max"] == 1.5 and entry["step"] == 0.01),
                "axis defaults and ranges differ from the approved contract")
    require(manifest.get("schema") == EXPECTED_SCHEMA, "manifest schema is not v1.23")
    require(manifest.get("schema_version") == 2, "manifest schema_version is stale")
    require(manifest.get("version") == "v1.23", "manifest version is stale")
    require(manifest.get("base_version") == "v1.22", "manifest base_version is stale")
    require(manifest.get("value_source") == "parameter_entries[].default", "manifest default source is stale")

    entries = manifest.get("parameter_entries")
    require(isinstance(entries, list), "parameter_entries is missing")
    require(len(entries) == EXPECTED_ENTRY_COUNT, "parameter count is stale")
    require(manifest.get("parameter_count") == len(entries), "parameter_count does not match entries")
    names = [entry.get("name") for entry in entries]
    require(len(names) == len(set(names)), "parameter names must be unique")

    module_definitions = manifest.get("module_definitions")
    require(isinstance(module_definitions, list) and module_definitions, "module_definitions is missing")
    modules: set[str] = set()
    for module in module_definitions:
        require(set(module) == MODULE_FIELDS, f"invalid module fields: {module}")
        require(isinstance(module["id"], str) and module["id"] not in modules, "module ids must be unique")
        require(CJK_RE.search(module["label_zh"]) is not None, f"module {module['id']} label_zh must contain Chinese")
        require(isinstance(module["editable"], bool), f"module {module['id']} editable must be boolean")
        modules.add(module["id"])

    for entry in entries:
        validate_entry(entry, set(names), modules)
    values = {entry["name"]: entry["value"] for entry in entries}
    definitions = {entry["name"]: entry for entry in entries}
    for name, expected in EXPECTED_A14_PARAMETERS.items():
        entry = definitions.get(name)
        require(entry is not None, f"missing A14 parameter: {name}")
        actual = (
            entry["label_zh"], entry["default"], entry["min"], entry["max"],
            entry["step"], entry["hot_reload"], entry["reset_scope"],
            entry["read_only"],
        )
        require(actual == expected, f"A14 parameter contract mismatch: {name}")

    adaptive = definitions.get(
        "selection.body_first_head_fallback_enabled"
    )
    require(adaptive is not None, "missing head/body adaptive parameter")
    require(
        (
            adaptive["label_zh"], adaptive["module"], adaptive["type"],
            adaptive["default"], adaptive["value"], adaptive["min"],
            adaptive["max"], adaptive["step"], adaptive["unit"],
            adaptive["hot_reload"], adaptive["reset_scope"],
            adaptive["coordinate_space"], adaptive["constraints"],
            adaptive["read_only"], adaptive["source"],
            adaptive["conversion_reason"], adaptive["audit_status"],
        )
        == (
            "头身自适应", "selection", "boolean", False, False,
            None, None, None, "boolean", True, "all",
            "target_class_policy", [], False, "AimRegionPolicy.cpp",
            "同一人物身体优先、头部回退策略开关", "runtime_tunable",
        ),
        "head/body adaptive parameter contract mismatch",
    )
    body_anchor = definitions.get("control.body_anchor_offset_ratio")
    require(body_anchor is not None, "missing body anchor parameter")
    require(
        (
            body_anchor["default"], body_anchor["min"], body_anchor["max"],
            body_anchor["step"], body_anchor["reset_scope"],
        ) == (0.22, -0.40, 0.40, 0.01, "all"),
        "body anchor range/reset contract mismatch",
    )

    constraint_ids: set[str] = set()
    constraints = manifest.get("cross_field_constraints")
    require(isinstance(constraints, list) and len(constraints) == 11,
            "cross_field_constraints must contain the approved 11 rules")
    for constraint in constraints:
        require(constraint["id"] not in constraint_ids, f"duplicate constraint id: {constraint['id']}")
        constraint_ids.add(constraint["id"])
        validate_constraint(constraint, values)
    referenced_constraints = {
        constraint_id
        for entry in entries
        for constraint_id in entry["constraints"]
    }
    require(referenced_constraints == constraint_ids,
            "every declared constraint must be attached to at least one parameter")
    for entry in entries:
        require(set(entry["constraints"]).issubset(constraint_ids),
                f"{entry['name']} references an unknown constraint")

    fixed_contract = manifest.get("fixed_contract")
    require(isinstance(fixed_contract, dict), "fixed_contract is missing")
    readonly_names = {entry["name"] for entry in entries if entry["read_only"]}
    require(len(readonly_names) == 14 and len(entries) - len(readonly_names) == 119,
            "editable/read-only parameter counts are stale")
    require(set(fixed_contract.get("parameters", ())) == readonly_names,
            "fixed_contract parameter list does not match read_only entries")
    require(fixed_contract.get("read_only") is True, "fixed_contract must be read-only")
    require(isinstance(fixed_contract.get("reasons"), list) and fixed_contract["reasons"],
            "fixed_contract reasons are missing")

    validate_source_audit(manifest, values)
    print(
        f"Tracking parameter manifest tests passed "
        f"({len(entries)} entries, {EXPECTED_BINDING_COUNT} source bindings)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
