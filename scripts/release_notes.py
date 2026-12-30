import pathlib
import re
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print("Usage: release_notes.py <tag> <output_path>", file=sys.stderr)
        return 2

    tag = sys.argv[1].strip()
    out_path = pathlib.Path(sys.argv[2])
    root = pathlib.Path(__file__).resolve().parent.parent

    version = (root / "VERSION").read_text(encoding="utf-8").strip()
    expected_tag = f"v{version}"
    if tag != expected_tag:
        print(f"Tag mismatch: got '{tag}', expected '{expected_tag}' from VERSION.", file=sys.stderr)
        return 1

    changelog = (root / "CHANGELOG.md").read_text(encoding="utf-8")
    pattern = re.compile(
        rf"^##\s+{re.escape(version)}(?:[ \t][^\r\n]*)?\r?\n(.*?)(?=^##\s+|\Z)",
        re.MULTILINE | re.DOTALL,
    )
    match = pattern.search(changelog)
    if not match:
        print(f"Section '## {version}' not found in CHANGELOG.md.", file=sys.stderr)
        return 1

    body = match.group(1).strip()
    if not body:
        print(f"Section '## {version}' in CHANGELOG.md is empty.", file=sys.stderr)
        return 1

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(body + "\n", encoding="utf-8")
    print(f"Extracted release notes for {tag} ({len(body)} chars) -> {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
