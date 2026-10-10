"""Validate the generated v1.23 tracking-parameter documentation."""

from __future__ import annotations

import json
import hashlib
import re
from pathlib import Path


SOURCE_ROOT = Path(__file__).resolve().parents[1]
MANIFEST_PATH = SOURCE_ROOT / "TRACKING_PARAMETERS.json"
DOC_PATH = SOURCE_ROOT / "docs" / "TRACKING_PARAMETERS.md"
HEADING_RE = re.compile(r"^### \d+\.\d+ `([^`]+)`：", re.MULTILINE)
REQUIRED_FIELDS = (
    "- 类型：",
    "- 默认值：",
    "- 范围：",
    "- 跟踪阶段：",
    "- 热更新：",
    "- 相关跨参数约束：",
    "- 典型异常现象：",
    "- 调整方向和风险：",
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    manifest_bytes = MANIFEST_PATH.read_bytes()
    document_bytes = DOC_PATH.read_bytes()
    require(not document_bytes.startswith(b"\xef\xbb\xbf"), "documentation must not contain UTF-8 BOM")
    require(b"\r" not in document_bytes, "documentation must use LF line endings")
    document = document_bytes.decode("utf-8")
    manifest = json.loads(manifest_bytes.decode("utf-8"))
    entries = manifest["parameter_entries"]
    names = [str(entry["name"]) for entry in entries]
    headings = [match.group(1) for match in HEADING_RE.finditer(document)]
    require(len(entries) == 133, "the current v1.23-format manifest must contain 133 parameters")
    require(hashlib.sha256(manifest_bytes).hexdigest().upper() in document,
            "documentation must publish the exact current manifest identity")
    require(len(headings) == len(entries), "documentation section count must match the manifest")
    require(set(headings) == set(names), "documentation parameter names must match the manifest")
    require("aimer.v1.23.tracking-profile.v1" in document, "profile schema must be documented")
    require("aimer.v1.23.analysis-package.v1" in document, "analysis package schema must be documented")
    require("## 固定契约" in document and "固定契约只读" in document,
            "fixed-contract rationale must be documented")
    require("头身自适应" in document and "-0.4" in document,
            "A2 adaptive targeting/body-height contract must be documented")
    for name in names:
        start = document.find(f"`{name}`：")
        end = document.find("\n### ", start + 1)
        section = document[start:] if end < 0 else document[start:end]
        require(start >= 0, f"missing documentation section for {name}")
        for field in REQUIRED_FIELDS:
            require(field in section, f"missing {field} for {name}")
    require(len(set(headings)) == len(headings), "documentation must not duplicate parameter sections")
    print("Tracking parameter documentation tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
