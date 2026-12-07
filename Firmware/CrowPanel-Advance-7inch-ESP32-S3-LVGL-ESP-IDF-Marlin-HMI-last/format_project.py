import os
import re

TARGET_DIR = "main"
EXTENSIONS = (".c", ".h", ".cpp", ".hpp")
SKIP_DIRS = {"ui", "fonts", "images"}
BAD_SPACES = re.compile(r"[\u00A0\u1680\u2000-\u200B\u202F\u205F\u3000\uFEFF]")
CASE_LABEL_RE = re.compile(r"^(?:case\b.*|default)\s*:")


def strip_non_code_for_depth(text: str, in_block_comment: bool) -> tuple[str, bool]:
    """Return code outside string/char literals and comments, plus updated block-comment state."""
    out = []
    i = 0
    n = len(text)
    in_string = False
    in_char = False

    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""

        if in_block_comment:
            if ch == "*" and nxt == "/":
                in_block_comment = False
                i += 2
                continue
            i += 1
            continue

        if in_string:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == '"':
                in_string = False
            i += 1
            continue

        if in_char:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == "'":
                in_char = False
            i += 1
            continue

        if ch == "/" and nxt == "*":
            in_block_comment = True
            i += 2
            continue

        if ch == "/" and nxt == "/":
            break

        if ch == '"':
            in_string = True
            i += 1
            continue

        if ch == "'":
            in_char = True
            i += 1
            continue

        out.append(ch)
        i += 1

    return "".join(out), in_block_comment


def format_file(filepath: str) -> None:
    with open(filepath, "r", encoding="utf-8", errors="ignore") as f:
        raw_lines = f.readlines()

    new_lines = []
    depth = 0
    in_block_comment = False
    changed = False

    for raw in raw_lines:
        # 1. Strip hidden Unicode spaces & convert tabs to 4 spaces
        line = BAD_SPACES.sub(" ", raw).replace("\t", "    ")

        # 2. Remove trailing spaces at end of line, keeping clean \n
        stripped_end = line.rstrip(" \r\n")
        trimmed = stripped_end.lstrip(" ")

        was_in_block = in_block_comment
        code_for_depth, in_block_comment = strip_non_code_for_depth(stripped_end, in_block_comment)
        code_part = code_for_depth.strip()

        opens = code_for_depth.count("{")
        closes = code_for_depth.count("}")

        # 3. Compute indentation level for the current line
        if was_in_block or in_block_comment:
            # Inside/starting/ending a block comment: preserve relative/clean spacing
            indent_level = depth
            if code_part.startswith("*"):
                line = ("    " * indent_level) + " " + code_part + "\n"
            elif trimmed:
                line = ("    " * indent_level) + trimmed + "\n"
            else:
                line = "\n"
        elif not trimmed:
            line = "\n"
        elif code_part.startswith("#"):
            # Keep preprocessor directives at column 0
            line = trimmed + "\n"
        else:
            # Closing brace or 'else' aligns back to the enclosing block's depth
            current_depth = max(0, depth - closes) if code_part.startswith(("}", "else")) else depth
            if CASE_LABEL_RE.match(code_part):
                current_depth = max(0, current_depth)
            line = ("    " * current_depth) + trimmed + "\n"

        if line != raw:
            changed = True

        new_lines.append(line)

        # 4. Update brace depth for subsequent lines
        depth = max(0, depth + opens - closes)

    if changed:
        with open(filepath, "w", encoding="utf-8", newline="\n") as f:
            f.writelines(new_lines)
        print(f"Cleaned & fixed: {filepath}")


for root, dirs, files in os.walk(TARGET_DIR):
    dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
    for file in files:
        if file.endswith(EXTENSIONS):
            format_file(os.path.join(root, file))

print("Done!")