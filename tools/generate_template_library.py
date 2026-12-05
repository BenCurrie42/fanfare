#!/usr/bin/env python3
"""Generate Source/ControllerTemplateLibraryData.h from the controller
template JSONs in Source/Resources/controller_templates/.

The generated header is COMMITTED, so this script only needs to run locally
when the JSON set changes; CI never runs it. Receive-side ext-synth charts
live in an ext-synth-receive/ subfolder and are deliberately not embedded.

Usage:  python -I tools/generate_template_library.py
"""
import glob, json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC_DIR = os.path.join(ROOT, "Source", "Resources", "controller_templates")
OUT = os.path.join(ROOT, "Source", "ControllerTemplateLibraryData.h")

docs = []
for f in sorted(glob.glob(os.path.join(SRC_DIR, "*.json"))):
    try:
        with open(f, encoding="utf-8") as fh:
            d = json.load(fh)
    except Exception as e:
        print("!! skip", os.path.basename(f), e)
        continue
    if not isinstance(d, dict) or not d.get("id"):
        print("!! skip (no id)", os.path.basename(f))
        continue
    docs.append(d)

payload = json.dumps(docs, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

# Emit as a byte array rather than a string literal: MSVC enforces a 16,380-byte
# limit on single string literals (C2026) and 65,535 bytes on concatenated ones.
lines = []
for i in range(0, len(payload), 24):
    chunk = payload[i : i + 24]
    lines.append("    " + ",".join(str(b) for b in chunk) + ",")
array_body = "\n".join(lines)

header = (
    "#pragma once\n"
    "\n"
    "// GENERATED FILE - do not edit by hand.\n"
    "// Regenerate with: python -I tools/generate_template_library.py\n"
    "// Source of truth: Source/Resources/controller_templates/*.json\n"
    "// (converted from open-audiovisual MIT profiles, manufacturer manuals,\n"
    "// Ardour GPL-2.0+ midi_maps, and community research; per-template\n"
    "// \"sources\" and \"verified\" fields carry provenance).\n"
    "\n"
    "#include <cstddef>\n"
    "\n"
    "namespace Fanfare {\n"
    "// UTF-8 JSON array of controller template documents (see\n"
    "// ControllerTemplateLibrary.h for the schema). One row per board / mode.\n"
    "inline const char* controllerTemplateLibraryJson() {\n"
    "  static constexpr unsigned char kJson[] = {\n"
    + array_body + "\n"
    "    0\n"
    "  };\n"
    "  return reinterpret_cast<const char*>(kJson);\n"
    "}\n"
    "inline std::size_t controllerTemplateLibraryJsonSize() {\n"
    "  return " + str(len(payload)) + ";\n"
    "}\n"
    "} // namespace Fanfare\n"
)

with open(OUT, "w", encoding="utf-8", newline="\n") as fh:
    fh.write(header)
print("embedded %d templates -> %s (%d KB)" % (
    len(docs), os.path.relpath(OUT, ROOT),
    os.path.getsize(OUT) // 1024))
