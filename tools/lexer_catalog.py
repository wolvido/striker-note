"""Convert the pinned SciTE language defaults to a small native lookup table."""

import json
from pathlib import Path
import re
import sys

root, constants, output = map(Path, sys.argv[1:])
variable = re.compile(r"\$\(([^)]+)\)")
extension = re.compile(r"\*\.([\w+.-]+)$")


def read(path):
    content = re.sub(r"\\\r?\n[ \t]*", "", path.read_text(encoding="utf-8-sig", errors="replace"))
    settings = {}
    comment = ""
    for line in content.splitlines():
        if line.startswith("#"):
            comment = line[1:]
        elif line and not line[0].isspace() and "=" in line:
            key, value = line.split("=", 1)
            settings[key.strip()] = value.strip(), comment
            comment = ""
        elif not line.strip():
            comment = ""
    return settings


documents = [read(path) for path in sorted(root.glob("*.properties"))]
global_settings = {key: entry for doc in documents for key, entry in doc.items()}


def resolve(text, local, seen=()):
    def substitute(match):
        key = match[1]
        if key in seen:
            return ""
        entry = local.get(key) or global_settings.get(key)
        return resolve(entry[0], local, (*seen, key)) if entry else ""

    return variable.sub(substitute, text)


def classify(text):
    groups = (
        ("comment", r"comment|documentation"),
        ("string", r"string|quoted|\bcharacter\b|regex|heredoc"),
        ("number", r"number|numeric|constant|hexadecimal"),
        ("type", r"built.in type|data type|typename"),
        ("keyword", r"keyword|preprocessor|directive|reserved|control word|cmdlet"),
        ("operation", r"operator"),
        ("name", r"function|attribute|variable|tag name|label|property|selector|^key$"),
    )
    return next((kind for kind, pattern in groups if re.search(pattern, text.lower())), None)


def literal(value):
    # Keep even very large upstream keyword sets within MSVC's literal limits.
    return " ".join(json.dumps(value[i:i + 512], ensure_ascii=False)
                    for i in range(0, len(value), 512)) or '""'


profiles = {}
palette = {}
for document in documents:
    for key, (value, comment) in document.items():
        style = re.fullmatch(r"style\.([^.*]+)\.([0-9]+)", key)
        if style and (color := classify(value) or classify(comment)):
            palette[style[1], int(style[2])] = color
    bindings = {}
    words = {}
    for key, (value, _) in document.items():
        if key.startswith("lexer.") and re.fullmatch(r"[\w+-]+", value):
            for pattern in resolve(key[6:], document).split(";"):
                if match := extension.fullmatch(pattern):
                    bindings[match[1].lower()] = value
        elif match := re.match(r"^keywords(\d*)\.(.*)$", key):
            index = int(match[1] or "1") - 1
            expanded = " ".join(resolve(value, document).split())
            for pattern in resolve(match[2], document).split(";"):
                if ext := extension.fullmatch(pattern):
                    words.setdefault(ext[1].lower(), {})[index] = expanded
    for ext, lexer in bindings.items():
        if ext not in profiles or words.get(ext):
            profiles[ext] = lexer, tuple(sorted(words.get(ext, {}).items()))

# Some native lexers (such as TOML) have no matching SciTE property file.
# Their published style constants are enough to identify standard colors.
for prefix, name, number in re.findall(r"^#define SCE_([A-Z0-9]+)_([A-Z0-9_]+) (\d+)$",
                                       constants.read_text(encoding="utf-8"), flags=re.MULTILINE):
    if color := classify(name.replace("_", " ")):
        palette.setdefault((prefix.lower(), int(number)), color)

# Use a single configuration for extensions with identical lexers and word lists.
configurations = sorted(set(profiles.values()))
lines = ["// Generated from SciTE properties. See the third-party notice."]
for number, (_, words) in enumerate(configurations):
    if words:
        lines.append(f"constexpr KeywordList words{number}[] = {{")
        lines.extend(f"    {{{index}, {literal(value)}}}," for index, value in words)
        lines.append("};")
lines.append("constexpr LexerProfile profiles[] = {")
for number, (lexer, words) in enumerate(configurations):
    lines.append(f'    {{"{lexer}", ' + (f"words{number}" if words else "{}") + "},")
lines.append("};\nconstexpr LexerAlias extensions[] = {")
lines.extend(f'    {{"{ext}", {configurations.index(config)}}},' for ext, config in sorted(profiles.items()))
lines.append("};\nconstexpr LexerStyle styleDefaults[] = {")
lines.extend(f'    {{"{name}", {style}, CodeColor::{color}}},'
             for (name, style), color in sorted(palette.items()) if style < 256)
lines.append("};\n")
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text("\n".join(lines), encoding="utf-8")
