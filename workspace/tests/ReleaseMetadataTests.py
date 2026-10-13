"""Verify current project layout; historical v1.23 evidence is archived in docs."""
import hashlib
import json
import re
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
def main():
    project = json.loads((ROOT / "AIMe.json").read_text(encoding="utf-8"))
    contract = json.loads((ROOT / "workspace/MODEL_CONTRACT.json").read_text(encoding="utf-8"))
    assert project["name"] == "AIMe"
    assert project["version"] == "v2.1.1" and project["runtime"] == "r2"
    context_schema = json.loads((ROOT / "workspace/contracts/RuntimeContext.schema.json").read_text(encoding="utf-8"))
    assert context_schema["properties"]["app_version"]["const"] == project["version"]
    release_pattern = context_schema["properties"]["release_id"]["anyOf"][0]["pattern"]
    assert re.fullmatch(release_pattern, project["version"] + "-b" + "a" * 16)
    assert not re.fullmatch(release_pattern, "v2.1-ba" + "a" * 15)
    model = ROOT / contract["model_path"]
    with model.open("rb") as stream:
        actual = hashlib.file_digest(stream, "sha256").hexdigest().upper()
    assert actual == "7FFCBB6137AD9993832C58A58046ED32949EE3BEB1E29F5D48BA8CED11D593EF"
    assert (ROOT / "shared/runtime" / project["runtime"] / "python/python.exe").is_file()
    assert (ROOT / "shared/third_party/CLI11/CMakeLists.txt").is_file()
    print("AIMe migration metadata verified")
    return 0
if __name__ == "__main__":
    raise SystemExit(main())
