#!/usr/bin/env python3
"""Format hvpp with aligned preprocessor directives and spaced definitions."""
import argparse
from pathlib import Path
import re
import subprocess


def indent_conditionals(lines):
    # Header guards wrap the whole file, so they do not add a code level.
    significant = [line.strip() for line in lines if line.strip()]
    guard = None
    if len(significant) >= 2:
        match = re.fullmatch(rb"#ifndef\s+(\w+)", significant[0])
        if match and re.match(rb"#define\s+" + match[1] + rb"\b", significant[1]):
            guard = match[1]
    stack = []
    result = []
    for line in lines:
        directive = re.match(rb"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", line)
        if directive:
            kind, condition = directive.groups()
            if kind in (b"if", b"ifdef", b"ifndef"):
                is_guard = not stack and kind == b"ifndef" and condition.strip() == guard
                stack.append(not is_guard)
            elif kind == b"endif":
                if not stack:
                    raise ValueError("Unmatched #endif")
                stack.pop()
        elif line.strip() and not line.lstrip().startswith(b"#"):
            line = b" " * (4 * sum(stack)) + line
        result.append(line)
    if stack:
        raise ValueError("Unclosed preprocessor conditional")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="report files needing formatting")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    changed = []
    for path in sorted((root / "hvpp").rglob("*")):
        if path.suffix not in (".h", ".hpp", ".cpp") or not path.is_file():
            continue
        original = path.read_bytes()
        # C++ scopes do not nest conditional directives. Keep #include's
        # explicit block indentation, but align other directives at column zero.
        source = re.sub(
            rb"(?m)^[ \t]+(?=#[ \t]*(?:if|ifdef|ifndef|elif|else|endif|define|undef|pragma|error|warning|line)\b)",
            b"",
            original,
        )
        formatted = subprocess.check_output(
            ["clang-format", "--style=file", "--assume-filename=" + str(path)],
            input=source,
            cwd=root,
        )
        lines = formatted.splitlines(keepends=True)
        result = []
        for index, line in enumerate(lines):
            result.append(line)
            if (
                re.match(rb"\s*#\s*endif\b", line)
                and index + 1 < len(lines)
                and lines[index + 1].strip()
            ):
                result.append(b"\n")
        # Separate include groups from following code/directives. A closing
        # brace ends an extern block directly, without an intervening blank.
        lines = result
        result = []
        index = 0
        while index < len(lines):
            line = lines[index]
            result.append(line)
            if re.match(rb"\s*#\s*include\b", line):
                following = index + 1
                while following < len(lines) and not lines[following].strip():
                    following += 1
                if following < len(lines):
                    next_line = lines[following].lstrip()
                    if next_line.startswith(b"}"):
                        index = following - 1
                    elif not re.match(rb"#\s*include\b", next_line) and following == index + 1:
                        result.append(b"\n")
            index += 1
        formatted = b"".join(indent_conditionals(result))
        if formatted != original:
            changed.append(str(path.relative_to(root)))
            if not args.check:
                path.write_bytes(formatted)
    if args.check and changed:
        print("Files needing formatting:\n" + "\n".join(changed))
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
