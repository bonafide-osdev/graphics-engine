#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Scott Parlane
# SPDX-License-Identifier: GPL-3.0-only
"""xwm.py XWM.H WIRE.HPP WORK: is our C header (lib's graphics/xwm.h) the same protocol as xw-multiplexer's own ?

They're each built into a program that prints every number, and where every field is.
"""
import os
import re
import subprocess
import sys


def names(path):
    """(numbers, {struct: fields}) that a header has."""
    with open(path, encoding="utf-8") as f:
        text = re.sub(r"//[^\n]*|/\*.*?\*/", "", f.read(), flags=re.S)
    numbers = set(re.findall(r"#define (XWM_\w+) \(", text))
    numbers |= set(re.findall(r"static constexpr uint\d+_t\s+(XWM_\w+)\s*=", text))
    for body in re.findall(r"enum \w+[^{;]*\{(.*?)\}", text, re.S):
        numbers |= set(re.findall(r"\b(XWM_\w+)\s*=", body))
    structs = {}
    for name, body in re.findall(r"struct (?:__attribute__\(\(packed\)\) )?(xwm_\w+) \{(.*?)\};", text, re.S):
        fields = []
        for line in body.split(";"):
            fields += re.findall(r"(\w+)(?:\[\w+\])?\s*(?:,|$)", line.strip())
        structs[name] = fields
    return numbers, structs


def says(compiler, header, numbers, structs, work):
    """What a program built with this header prints."""
    path = os.path.join(work, "names-" + os.path.basename(header) + (".cpp" if "+" in compiler[0] else ".c"))
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'#include <stdio.h>\n#include <stddef.h>\n#include "{os.path.abspath(header)}"\nint main(void){{\n')
        for name in sorted(numbers):
            f.write(f'printf("{name} %llu\\n", (unsigned long long){name});\n')
        for name, fields in sorted(structs.items()):
            f.write(f'printf("{name} %u\\n", (unsigned)sizeof(struct {name}));\n')
            for field in fields:
                f.write(f'printf("{name}.{field} %u %u\\n", (unsigned)offsetof(struct {name}, {field}), '
                        f"(unsigned)sizeof(((struct {name} *)0)->{field}));\n")
        f.write("return 0;\n}\n")
    subprocess.run([*compiler, "-o", path + ".bin", path], check=True)
    return subprocess.run([path + ".bin"], check=True, capture_output=True, text=True).stdout.splitlines()


def main():
    """Compare them."""
    ours, theirs, work = sys.argv[1:]
    os.makedirs(work, exist_ok=True)
    in_ours, in_theirs = names(ours), names(theirs)
    wrong = [f"{name} is only in one" for name in in_ours[0] ^ in_theirs[0]]
    wrong += [f"struct {name} is only in one, or has other fields" for name in {**in_ours[1], **in_theirs[1]}
              if in_ours[1].get(name) != in_theirs[1].get(name)]
    if not wrong:
        lines = [says(["gcc", "-std=gnu99"], ours, *in_ours, work), says(["g++", "-std=c++17"], theirs, *in_ours, work)]
        wrong = [f"ours has '{a}', theirs has '{b}'" for a, b in zip(*lines) if a != b]
        print(f"xwm: {len(lines[0])} things are in both")
    print("\n".join(["xwm: FAIL", *wrong] if wrong else ["xwm: PASS"]))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
