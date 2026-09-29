"""Check the local entrypoints without requiring historical installations."""
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
def main():
    for name in ("LaunchAIMeControlPanel.cmd", "RunAIMeBenchmark.cmd"):
        text = (ROOT / "workspace/tools" / name).read_text(encoding="utf-8")
        assert "RunAIMeTool.ps1" in text
        assert "D:\\almer" not in text
    assert (ROOT / "tools/AIMe.ps1").is_file()
    print("AIMe entrypoints verified")
    return 0
if __name__ == "__main__":
    raise SystemExit(main())
