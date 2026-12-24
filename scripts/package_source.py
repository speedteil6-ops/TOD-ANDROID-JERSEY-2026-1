#!/usr/bin/env python3
"""Create a reproducible Android source ZIP without local configuration or outputs."""

from pathlib import Path
from stat import S_IFREG
from tempfile import NamedTemporaryFile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
NAME = "TOD-ANDROID-JERSEY-2026"

FILES = (
    ".github/workflows/android.yml",
    ".gitignore",
    "AGENTS.md",
    "README.md",
    "app/build.gradle",
    "build.gradle",
    "gradle.properties",
    "gradle/wrapper/gradle-wrapper.jar",
    "gradle/wrapper/gradle-wrapper.properties",
    "gradlew",
    "gradlew.bat",
    "netlify.toml",
    "scripts/package_source.py",
    "scripts/prepare_demo_fixtures.py",
    "scripts/test_verify_apk.py",
    "scripts/verify_apk.py",
    "settings.gradle",
    "site/index.html",
)
SOURCE_TREES = ("app/src/main", "docs", "tests")


def main():
    output = ROOT / "site" / "downloads" / f"{NAME}.zip"
    output.parent.mkdir(parents=True, exist_ok=True)
    files = [ROOT / file for file in FILES]
    for tree in SOURCE_TREES:
        files.extend(path for path in (ROOT / tree).rglob("*") if path.is_file()
                     and path.suffix in {".cpp", ".hpp", ".java", ".md", ".txt", ".xml"})

    with NamedTemporaryFile(dir=output.parent, suffix=".zip", delete=False) as temporary:
        staged = Path(temporary.name)
    try:
        with ZipFile(staged, "w") as archive:
            for source in sorted(files):
                relative = source.relative_to(ROOT)
                if source.resolve() != source:
                    raise ValueError(f"Refusing to package a symlink: {relative}")
                entry = ZipInfo(f"{NAME}/{relative.as_posix()}", (2026, 1, 1, 0, 0, 0))
                entry.create_system = 3
                mode = 0o755 if relative.as_posix() == "gradlew" else 0o644
                entry.external_attr = (S_IFREG | mode) << 16
                archive.writestr(entry, source.read_bytes(), compress_type=ZIP_DEFLATED)
        staged.chmod(0o644)
        staged.replace(output)
    finally:
        staged.unlink(missing_ok=True)
    print(output.relative_to(ROOT))


if __name__ == "__main__":
    main()
