#!/usr/bin/env python3
"""Validate localization JSONs, source keys and CI workflow files (no compiler needed).

    python tools/check_locales.py                     # everything, warnings allowed
    python tools/check_locales.py --strict            # warnings are failures too
    python tools/check_locales.py --self-test         # offline unit checks
    python tools/check_locales.py --check-workflows   # CI yaml sanity only

On a developer machine only langs/en.json exists. On CI this same command is
run again after the KAERIS translate job has produced the other langs/*.json.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
from pathlib import Path

from langs_common import (
    BASE_FILE,
    BASE_LOCALE,
    LANGS_DIR,
    PLACEHOLDER_RE,
    SRC_DIR,
    WORKFLOWS_DIR,
    base_flat,
    is_format_string,
    locale_paths,
    placeholders,
    read_locale,
    source_keys,
    write_locale,
)


def validate_locales(langs_dir: Path = LANGS_DIR, base: dict[str, str] | None = None,
                     used: set[str] | None = None) -> tuple[list[str], list[str]]:
    """Return (errors, warnings) for every langs/*.json file."""
    errors: list[str] = []
    warnings: list[str] = []
    if base is None:
        base = read_locale(langs_dir / BASE_FILE)
    base_keys = set(base)

    # KAERIS writes its translation memory next to the source (langs/kaeris-tm.json);
    # only files named like a locale code are language packs.
    paths = locale_paths(langs_dir)
    if not paths:
        return [f"no locale files found under {langs_dir}"], warnings

    for path in paths:
        locale = path.stem
        label = path.name
        try:
            flat = read_locale(path)
        except (OSError, ValueError, json.JSONDecodeError) as e:
            errors.append(f"{label}: {e}")
            continue
        keys = set(flat)
        missing = sorted(base_keys - keys)
        extra = sorted(keys - base_keys)
        if missing:
            errors.append(f"{label}: {len(missing)} missing key(s): {', '.join(missing[:5])}")
        if extra:
            errors.append(f"{label}: {len(extra)} unknown key(s): {', '.join(extra[:5])}")
        for key, en_value in base.items():
            value = flat.get(key)
            if value is None:
                continue
            if "[TODO]" in value or "[Missing:" in value:
                errors.append(f"{label}: {key} is a placeholder value ({value!r})")
            if not value.strip():
                warnings.append(f"{label}: {key} is empty")
            if value == en_value and locale != BASE_LOCALE:
                warnings.append(f"{label}: {key} is not translated yet")
            # KAERIS counts placeholders too; this is the project-side guard.
            if placeholders(value) != placeholders(en_value):
                errors.append(
                    f"{label}: {key} placeholders differ "
                    f"(en={sorted(placeholders(en_value))}, {locale}={sorted(placeholders(value))})"
                )
        print(f"  {locale:8s} {len(keys):3d} keys  "
              f"{sum(1 for v in base.values() if is_format_string(v)):3d} format strings")

    if used is not None:
        for key in sorted(used - base_keys):
            errors.append(f"source uses {key} but {BASE_FILE} has no such key")
        for key in sorted(base_keys - used):
            errors.append(f"{BASE_FILE} has unused key {key}")
    return errors, warnings


def source_tr_calls(root: Path = SRC_DIR) -> list[tuple[str, set[str], str, int]]:
    """Find ``tr("app.x", {{"name", value}})`` calls and their parameter names."""
    call_re = re.compile(r'\btr\(\s*"(app\.[A-Za-z0-9_.]+)"')
    param_re = re.compile(r'"([A-Za-z0-9_]+)"\s*,')
    out: list[tuple[str, set[str], str, int]] = []
    for path in sorted(list(root.glob("*.cpp")) + list(root.glob("*.h"))):
        text = path.read_text(encoding="utf-8")
        for match in call_re.finditer(text):
            open_idx = text.find("(", match.start())
            depth = 0
            end = open_idx
            for i in range(open_idx, len(text)):
                if text[i] == "(":
                    depth += 1
                elif text[i] == ")":
                    depth -= 1
                    if depth == 0:
                        end = i + 1
                        break
            snippet = text[open_idx:end]
            params = set(param_re.findall(snippet))
            line = text.count("\n", 0, match.start()) + 1
            out.append((match.group(1), params, path.name, line))
    return out


def validate_source_params(base: dict[str, str], root: Path = SRC_DIR) -> list[str]:
    """Every {name} in an English string must be supplied by its tr() call."""
    errors: list[str] = []
    for key, params, filename, line in source_tr_calls(root):
        if key not in base:
            errors.append(f"{filename}:{line}: unknown key {key}")
            continue
        expected = set(PLACEHOLDER_RE.findall(base[key]))
        if params != expected:
            errors.append(
                f"{filename}:{line}: {key} supplies {sorted(params)}, "
                f"JSON expects {sorted(expected)}"
            )
    return errors


def validate_workflows(root: Path = WORKFLOWS_DIR) -> tuple[list[str], list[str]]:
    """Lightweight CI sanity checks without requiring PyYAML."""
    errors: list[str] = []
    warnings: list[str] = []
    files = sorted(list(root.glob("*.yml")) + list(root.glob("*.yaml")))
    if not files:
        return [f"no workflow files in {root}"], warnings
    all_text = ""
    for path in files:
        text = path.read_text(encoding="utf-8")
        all_text += text + "\n"
        label = path.name
        for lineno, line in enumerate(text.splitlines(), 1):
            if "\t" in line:
                errors.append(f"{label}:{lineno}: tab indentation is invalid in YAML")
        for field in ("name:", "on:", "jobs:"):
            if field not in text:
                errors.append(f"{label}: missing '{field}' field")
        try:
            import yaml  # type: ignore
        except ImportError:
            pass  # full YAML parse is optional; the text checks above always run
        else:
            try:
                data = yaml.safe_load(text)
                if not isinstance(data, dict) or "jobs" not in data:
                    errors.append(f"{label}: parsed YAML has no 'jobs' mapping")
            except Exception as e:  # noqa: BLE001 - report any parser failure
                errors.append(f"{label}: YAML parse error: {e}")
    # check -> translate -> artifact -> build ordering
    if "needs: check" not in all_text:
        errors.append("translation/build jobs must declare 'needs: check'")
    if "needs: translate" not in all_text:
        errors.append("build jobs must declare 'needs: translate'")
    for token in ("secrets.KAERIS", "KAERIS_API_KEY", "kaeris translate",
                  "--tm kaeris-tm.json", "python tools/make_icon.py --check",
                  "actions/upload-artifact@v4", "actions/download-artifact@v4",
                  "name: locales"):
        if token not in all_text:
            errors.append(f"CI is missing '{token}' (translation -> artifact hand-off)")
    for platform in ("windows", "ubuntu", "macos"):
        if platform not in all_text:
            warnings.append(f"CI does not mention '{platform}' runners")
    print(f"  {len(files)} workflow file(s), KAERIS translate -> artifact -> build present")
    return errors, warnings


def self_test() -> int:
    failures: list[str] = []
    ran = 0

    def check(cond: bool, label: str) -> None:
        nonlocal ran
        ran += 1
        if not cond:
            failures.append(label)

    en = {
        "app.title": "FBX Preview",
        "app.ui.polygons": "Polygons",
        "app.window.loading": "loading {name}...",
    }
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / "langs"
        write_locale(root / BASE_FILE, en)
        good = dict(en, **{"app.ui.polygons": "Polygon\u00e9s"})
        write_locale(root / "fr.json", good)
        errors, warnings = validate_locales(root, base=en, used=set(en))
        check(not errors, f"valid locales should pass, got {errors}")

        broken = dict(good)
        broken["app.window.loading"] = "chargement de {nam}"
        write_locale(root / "fr.json", broken)
        errors, _ = validate_locales(root, base=en, used=set(en))
        check(any("placeholders differ" in e for e in errors), "detect placeholder drift")

        write_locale(root / "fr.json", good)
        write_locale(root / "de.json", dict(en))
        errors, warnings = validate_locales(root, base=en, used=set(en))
        check(not errors, f"untranslated keys are warnings, not errors: {errors}")
        check(any("not translated" in w for w in warnings), "warn about untranslated keys")

        write_locale(root / "ja.json", dict(good, **{"app.ui.polygons": "[TODO] translate"}))
        errors, _ = validate_locales(root, base=en, used=set(en))
        check(any("placeholder value" in e for e in errors), "detect [TODO] values")

        (root / "ja.json").unlink()
        write_locale(root / "ja.json", {"app.ui.polygons": "Polygons"})
        errors, _ = validate_locales(root, base=en, used=set(en))
        check(any("missing key" in e for e in errors), "detect missing keys")

        errors, _ = validate_locales(root, base=en, used=set(en) | {"app.extra.key"})
        check(any("no such key" in e for e in errors), "detect source key without JSON entry")
        (root / "ja.json").unlink()

        # KAERIS writes kaeris-tm.json next to the source; it is not a language pack.
        (root / "kaeris-tm.json").write_text('{"version": 1, "entries": {}}\n', encoding="utf-8")
        errors, _ = validate_locales(root, base=en, used=set(en))
        check(not errors, f"ignore KAERIS translation-memory file: {errors}")
        (root / "kaeris-tm.json").unlink()

        # A literal "%" is not a format specifier and must be translatable.
        pct_en = dict(en, **{"app.ui.quadShare": "{quads}% quads  {tris}% tris"})
        write_locale(root / BASE_FILE, pct_en)
        write_locale(root / "fr.json", dict(pct_en, **{"app.ui.quadShare": "{quads}% Quads  {tris}% Tri"}))
        (root / "de.json").unlink()
        errors, _ = validate_locales(root, base=pct_en, used=set(pct_en))
        check(not errors, f"literal percent sign must not look like a placeholder: {errors}")
        write_locale(root / BASE_FILE, en)
        (root / "fr.json").unlink()

        src = Path(tmp) / "src"
        src.mkdir()
        (src / "ok.cpp").write_text('auto a = tr("app.window.loading", {{"name", n}});\n', encoding="utf-8")
        (src / "bad.cpp").write_text('auto b = tr("app.window.loading");\n', encoding="utf-8")
        param_errors = validate_source_params(en, src)
        check(len(param_errors) == 1 and "bad.cpp" in param_errors[0],
              f"detect missing tr() parameter: {param_errors}")
        (src / "bad.cpp").unlink()
        check(not validate_source_params(en, src), "matching tr() params pass")

    if failures:
        for f in failures:
            print(f"FAIL: {f}")
        return 1
    print(f"OK: locale validator self-test ({ran} checks)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--strict", action="store_true", help="treat warnings as errors")
    parser.add_argument("--self-test", action="store_true", help="run offline unit checks only")
    parser.add_argument("--check-workflows", action="store_true", help="only validate CI yaml")
    args = parser.parse_args()

    if args.self_test:
        return self_test()

    errors: list[str] = []
    warnings: list[str] = []
    if args.check_workflows:
        print("workflows:")
        e, w = validate_workflows()
    else:
        print("locales:")
        e, w = validate_locales(used=set(source_keys()))
        errors += e
        warnings += w
        print("tr() parameters:")
        errors += validate_source_params(base_flat())
        print(f"  {len(source_tr_calls())} static tr() call(s) checked")
        print("workflows:")
        e, w = validate_workflows()
    errors += e
    warnings += w

    for e in errors:
        print(f"ERROR: {e}")
    for w in warnings:
        print(f"WARN:  {w}")
    if errors or (args.strict and warnings):
        print(f"FAIL: {len(errors)} error(s), {len(warnings)} warning(s)")
        return 1
    print(f"OK: {len(errors)} error(s), {len(warnings)} warning(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
