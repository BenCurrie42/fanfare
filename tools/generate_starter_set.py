import gzip
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "Source", "StarterSetData.h")

ASSETS = [
    ("song", "What'd I Say.json", os.path.join(ROOT, "songs", "What'd I Say.json")),
    ("song", "Whiter Shade of Pale.json", os.path.join(ROOT, "songs", "Whiter Shade of Pale.json")),
    ("song", "Jump.json", os.path.join(ROOT, "songs", "Jump.json")),
    ("song", "Just the Two of Us.json", os.path.join(ROOT, "songs", "Just the Two of Us.json")),
    ("strip", "Jump-Strp.orstrip", os.path.join(ROOT, "strips", "Jump-Strp.orstrip")),
    ("strip", "Just the Two of Us.orstrip", os.path.join(ROOT, "strips", "Just the Two of Us.orstrip")),
    ("strip", "What'd I Say.orstrip", os.path.join(ROOT, "strips", "What'd I Say.orstrip")),
    ("strip", "Whiter Shade of Pale.orstrip", os.path.join(ROOT, "strips", "Whiter Shade of Pale.orstrip")),
    ("ep", "Just The Two of Us.json", os.path.join(ROOT, "ep-presets", "Just The Two of Us.json")),
    ("ep", "What'd I Say.json", os.path.join(ROOT, "ep-presets", "What'd I Say.json")),
    ("b3", "Whiter Shade of Pale.json", os.path.join(ROOT, "b3-presets", "Whiter Shade of Pale.json")),
]

lines = [
    "#pragma once",
    "#include <cstddef>",
    "#include <cstdint>",
    "",
    "namespace Fanfare::StarterSetAssets {",
    "",
    "struct BundledFile {",
    "    const char* kind;",
    "    const char* filename;",
    "    const uint8_t* gzipData;",
    "    size_t gzipSize;",
    "};",
    "",
]

entries = []
for idx, (kind, name, path) in enumerate(ASSETS):
    with open(path, "rb") as f:
        raw = f.read()
    gz = gzip.compress(raw, compresslevel=9)
    sym = f"kAsset_{idx}"
    lines.append(f"static const uint8_t {sym}[] = {{")
    for off in range(0, len(gz), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in gz[off:off+16])
        lines.append(f"    {chunk},")
    lines.append("};")
    entries.append((kind, name, sym, len(gz)))

lines.append("")
lines.append("inline constexpr BundledFile kFiles[] = {")
for kind, name, sym, sz in entries:
    escaped = name.replace("\\", "\\\\").replace('"', '\\"')
    lines.append(f'    {{ "{kind}", "{escaped}", {sym}, {sz} }},')
lines.append("};")
lines.append("")
lines.append("} // namespace Fanfare::StarterSetAssets")
lines.append("")

with open(OUT, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(lines))

total_gz = sum(sz for _, _, _, sz in entries)
print(f"Generated {OUT} ({len(entries)} files, {total_gz // 1024} KB gzipped)")
