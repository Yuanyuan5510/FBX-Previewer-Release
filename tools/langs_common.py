"""Shared helpers for FBX Preview's localization tool chain.

Layout consumed by GeTechG/i18ncpp and produced by the KAERIS CI job::

    langs/<locale>.json     {"app": {"ui": {"polygons": "Polygons"}, ...}}

``i18ncpp::loadLocaleFromFile`` derives the locale from the file name (the
stem) and flattens nested objects into dotted keys, so the example above is
resolved at runtime as ``app.ui.polygons``. Only ``langs/en.json`` is
committed; every other file is generated on CI and passed between jobs as an
artifact.

The tools here are checks only: no translation and no compilation happens
locally.
"""

from __future__ import annotations

import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANGS_DIR = ROOT / "langs"
SRC_DIR = ROOT / "src"
WORKFLOWS_DIR = ROOT / ".github" / "workflows"
NAMESPACE = "app"
BASE_LOCALE = "en"
BASE_FILE = "en.json"
LOCALE_GLOB = "*.json"

# Strings containing these markers are format strings (placeholders,
# newlines, Dear ImGui "###" widget ids). KAERIS keeps them intact; they are
# counted separately by the validator.
FORMAT_MARKERS = ("{", "%", "\n", "###")

KEY_RE = re.compile(r'"(app\.[A-Za-z0-9_.]+)"')
# The only tokens fbxp::tr() substitutes. Do NOT add printf-style matching:
# app.ui.quadShare contains a literal "%" followed by a translated word, which
# is not a format specifier and varies with word order/capitalisation.
PLACEHOLDER_RE = re.compile(r"\{([A-Za-z0-9_]+)\}")

# Locale codes look like "en", "zh", "zh-Hant", "pt-BR". Anything else in
# langs/ (KAERIS's kaeris-tm.json, verify.json, editor backups) is not a pack.
LOCALE_STEM_RE = re.compile(r"^[a-z]{2,3}(?:-[A-Za-z0-9]{2,8})*$")
IGNORED_LOCALE_FILES = {"kaeris-tm.json", "kaeris-receipt.json", "verify.json"}


def is_format_string(value: str) -> bool:
    return any(m in value for m in FORMAT_MARKERS)


def placeholders(value: str) -> set[str]:
    """Return the set of {name} tokens used by a string."""
    return set(PLACEHOLDER_RE.findall(value))


def is_locale_path(path: Path) -> bool:
    """True for files that i18ncpp would load as a language pack."""
    if path.name in IGNORED_LOCALE_FILES or path.name.startswith((".", "_")):
        return False
    return bool(LOCALE_STEM_RE.match(path.stem))


def locale_paths(langs_dir: Path | None = None) -> list[Path]:
    """Sorted ``langs/<locale>.json`` files, skipping service files."""
    directory = langs_dir or LANGS_DIR
    if not directory.is_dir():
        return []
    return sorted(p for p in directory.glob(LOCALE_GLOB) if is_locale_path(p))


def flatten(root: dict) -> dict[str, str]:
    """Mirror of i18ncpp's flattenJson: nested objects -> dotted keys."""
    out: dict[str, str] = {}

    def walk(node: dict, prefix: str) -> None:
        for key, value in node.items():
            if key.startswith("_"):  # i18ncpp/KAERIS service keys
                continue
            full = prefix + key
            if isinstance(value, dict):
                walk(value, full + ".")
            elif isinstance(value, str):
                out[full] = value
            else:
                raise ValueError(f"{full}: expected a string, got {type(value).__name__}")

    walk(root, "")
    return out


def nest(flat: dict[str, str]) -> dict:
    """Inverse of :func:`flatten`."""
    out: dict = {}
    for key, value in flat.items():
        parts = key.split(".")
        if parts[0] != NAMESPACE or len(parts) < 2:
            raise ValueError(f"{key}: key must start with '{NAMESPACE}.'")
        node = out
        for part in parts[:-1]:
            node = node.setdefault(part, {})
            if not isinstance(node, dict):
                raise ValueError(f"{key}: conflicting node at '{part}'")
        leaf = parts[-1]
        if leaf in node:
            raise ValueError(f"{key}: duplicate leaf '{leaf}'")
        node[leaf] = value
    return out


def read_locale(path: Path) -> dict[str, str]:
    """Read ``langs/<locale>.json``; return its flattened keys."""
    with path.open("r", encoding="utf-8") as f:
        data = json.load(f)
    if not isinstance(data, dict) or NAMESPACE not in data:
        raise ValueError(f"{path}: expected a top-level '{NAMESPACE}' object")
    if not isinstance(data[NAMESPACE], dict):
        raise ValueError(f"{path}: '{NAMESPACE}' must be an object")
    return flatten(data)


def write_locale(path: Path, flat: dict[str, str]) -> None:
    """Write a locale file with stable formatting (UTF-8, LF, indent 2)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as f:
        json.dump(nest(flat), f, ensure_ascii=False, indent=2)
        f.write("\n")


def locale_files() -> list[tuple[str, Path]]:
    """Return (locale, path) for every ``langs/<locale>.json`` on disk."""
    return [(p.stem, p) for p in locale_paths()]


def source_keys() -> dict[str, list[str]]:
    """Find every ``app.*`` string literal in the C++ sources.

    Returns key -> list of "file:line" occurrences (for useful diagnostics).
    """
    found: dict[str, list[str]] = {}
    for path in sorted(list(SRC_DIR.glob("*.cpp")) + list(SRC_DIR.glob("*.h"))):
        text = path.read_text(encoding="utf-8")
        for lineno, line in enumerate(text.splitlines(), 1):
            for match in KEY_RE.finditer(line):
                key = match.group(1)
                if key.endswith(".json"):  # file names such as "en.json", not keys
                    continue
                found.setdefault(key, []).append(f"{path.name}:{lineno}")
    return found


def base_flat() -> dict[str, str]:
    return read_locale(LANGS_DIR / BASE_FILE)
