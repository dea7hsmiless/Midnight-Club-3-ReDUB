#!/usr/bin/env python3
"""Check every recomplauncher.json this project ships.

The launcher does not half-read a manifest: one key the schema rejects and the
whole file is skipped, so the game reaches players with no Easy Setup, no
settings and -- the part players notice only when they lose a career -- no save
backups. That is exactly what happened here: prepare.timeout is not in the
schema, so the 0.2.7 and 0.2.9 manifests were both refused whole, and the
AppImage's manifest never had a saves list at all.

So this checks the things that silently cost the most:

  - the file validates against the vendored schema (tools/recomplauncher.schema.json)
  - no key the schema has since dropped (prepare.timeout)
  - no deprecated top-level "game" field: it stops being read at 1.0
  - an input named "game", referenced as {input:game}
  - a non-empty "saves" list, and none of it inside the release's own files
    ({install}/usr, or {install}/gamedata): an update replaces those

Run with no arguments to check the two manifests in the repo. The schema is
vendored so this needs no network.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SCHEMA = REPO / "tools" / "recomplauncher.schema.json"

# Every manifest shipped in a release. The Windows/Mac zip carries the root
# one; the AppImage carries tools/appimage/recomplauncher.json at its root.
MANIFESTS = [
    ("repo root (Windows/macOS zip)", REPO / "recomplauncher.json"),
    ("AppImage (Linux)", REPO / "tools" / "appimage" / "recomplauncher.json"),
]

# Folders inside the release that an update replaces.
SHIPPED_TREES = ("usr/", "{install}/usr", "gamedata/", "{install}/gamedata")


def check_manifest(label: str, path: Path) -> list[str]:
    problems: list[str] = []
    if not path.is_file():
        return [f"{label}: {path.relative_to(REPO)} is missing"]
    try:
        doc = json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        return [f"{label}: not valid JSON: {exc}"]

    # 1. Schema, when jsonschema is available (it is not everywhere).
    if SCHEMA.is_file():
        try:
            import jsonschema
        except ImportError:
            jsonschema = None
        if jsonschema is not None:
            schema = json.loads(SCHEMA.read_text(encoding="utf-8"))
            validator = jsonschema.Draft202012Validator(schema)
            for err in sorted(validator.iter_errors(doc), key=lambda e: list(e.path)):
                loc = "/".join(str(p) for p in err.path) or "(root)"
                problems.append(f"{label}: schema: {loc}: {err.message[:160]}")

    # 2. Keys the schema does not have. Listed by name so the message says
    #    what to delete rather than "additional properties are not allowed".
    prepare = doc.get("prepare")
    if isinstance(prepare, dict) and "timeout" in prepare:
        problems.append(
            f"{label}: prepare.timeout is not in the schema; the launcher "
            f"refuses the whole file (delete it)")

    # 3. The deprecated top-level game field.
    if "game" in doc:
        problems.append(
            f"{label}: the top-level 'game' field is deprecated and stops being "
            f"read at RecompLauncher 1.0; move it into inputs[]")

    # 4. The copy input and how it is referenced.
    inputs = doc.get("inputs") or []
    ids = {i.get("id") for i in inputs if isinstance(i, dict)}
    if not inputs:
        problems.append(f"{label}: no inputs[]: Easy Setup has nothing to ask for")
    elif "game" not in ids:
        problems.append(f"{label}: no input with id 'game' (found: {sorted(filter(None, ids))})")

    blobs = [json.dumps(doc.get(k), ensure_ascii=False) for k in ("prepare", "start")]
    for blob in blobs:
        if "{game}" in blob:
            problems.append(
                f"{label}: uses {{game}}, which is the deprecated spelling; "
                f"write {{input:game}}")

    # 5. Saves: the reason this check exists.
    saves = doc.get("saves")
    if not saves:
        problems.append(
            f"{label}: no 'saves' list, so RecompLauncher backs nothing up and "
            f"cloud saves stay empty for this platform")
    else:
        if not isinstance(saves, list):
            problems.append(f"{label}: 'saves' must be a list")
        else:
            for entry in saves:
                if not isinstance(entry, str) or not entry.strip():
                    problems.append(f"{label}: empty entry in 'saves'")
                    continue
                for tree in SHIPPED_TREES:
                    if tree in entry:
                        problems.append(
                            f"{label}: saves entry {entry!r} is inside the "
                            f"release's own files; an update replaces it")

    # 6. The program that runs must not be an internal path of the AppImage.
    for key in ("start", "prepare"):
        section = doc.get(key)
        if not isinstance(section, dict):
            continue
        for program in section.get("program") or []:
            if isinstance(program, str) and "usr/bin" in program:
                problems.append(
                    f"{label}: {key}.program names {program!r}; name the AppImage "
                    f"instead so its AppRun sets the environment up")

    return problems


def main() -> int:
    all_problems: list[str] = []
    for label, path in MANIFESTS:
        problems = check_manifest(label, path)
        if problems:
            all_problems += problems
            print(f"  FAIL {label}")
            for p in problems:
                print(f"       {p}")
        else:
            doc = json.loads(path.read_text(encoding="utf-8"))
            saves = doc.get("saves") or []
            print(f"  ok   {label}: valid, {len(saves)} saves entr"
                  f"{'y' if len(saves) == 1 else 'ies'}")
    if all_problems:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
