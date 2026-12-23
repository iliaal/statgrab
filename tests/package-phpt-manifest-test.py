"""Check that the PECL source package lists every tracked PHPT and test fixture."""

from collections import Counter
from pathlib import Path, PurePosixPath
import subprocess
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
NS = "{http://pear.php.net/dtd/package-2.1}"


def test_entries(node, path=PurePosixPath()):
    for entry in node:
        if entry.tag == NS + "dir":
            name = entry.attrib["name"]
            yield from test_entries(entry, path if name == "/" else path / name)
        elif entry.tag == NS + "file" and entry.attrib.get("role") == "test":
            file = path / entry.attrib["name"]
            if file.suffix == ".phpt" or file.is_relative_to("tests/fixtures"):
                yield str(file)


def main():
    paths = subprocess.check_output(["git", "ls-files", "-z", "--", "tests"], cwd=ROOT)
    tracked = {path.decode() for path in paths.split(b"\0")
               if path.endswith(b".phpt") or path.startswith(b"tests/fixtures/")}
    contents = ET.parse(ROOT / "package.xml").getroot().find(NS + "contents")
    if contents is None:
        raise SystemExit("package.xml has no contents element")
    listed = Counter(test_entries(contents))
    problems = [
        *[f"missing test: {path}" for path in sorted(tracked - listed.keys())],
        *[f"untracked test: {path}" for path in sorted(listed.keys() - tracked)],
        *[f"duplicate test: {path}" for path in sorted(listed) if listed[path] > 1],
    ]
    if problems:
        raise SystemExit("\n".join(problems))
    print(f"package.xml lists all {len(tracked)} tracked PHPTs and fixtures")


if __name__ == "__main__":
    main()
