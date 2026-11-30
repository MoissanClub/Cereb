#!/usr/bin/env python3
"""Checks that docs/protocol.md keeps up with firmware/include/config.h, the protocol's source of
truth: every MessageType (name and value) and every packet struct in config.h must appear in the
doc, and the doc must name the current CEREB_PROTOCOL_VERSION. Run by tools/check.sh.

It checks presence, not field layouts: the doc lists each packet's fields in prose, and
config.h's comments hold the exact layout.
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
config = open(os.path.join(ROOT, "firmware", "include", "config.h")).read()
doc = open(os.path.join(ROOT, "docs", "protocol.md")).read()

problems = []

version = re.search(r"#define CEREB_PROTOCOL_VERSION (\d+)", config).group(1)
if not re.search(rf"\*\*Protocol version: {version}\*\*", doc):
    problems.append(f"the doc doesn't say '**Protocol version: {version}**'")

enum = re.search(r"enum MessageType : uint8_t \{(.*?)\};", config, re.S).group(1)
for name, value in re.findall(r"(MSG_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+)", enum):
    row = re.search(rf"`{name}`[^\n]*", doc)
    if not row:
        problems.append(f"{name} ({value}) is missing")
    elif not re.search(rf"\b{value}\b", row.group(0), re.I):
        problems.append(f"{name}: the doc's row doesn't say {value}")

for struct in re.findall(r"^struct (\w+) \{", config, re.M):
    if f"`{struct}`" not in doc:
        problems.append(f"struct {struct} is missing")

for p in problems:
    print("protocol.md:", p)
print("protocol.md matches config.h" if not problems else f"{len(problems)} problem(s)")
sys.exit(1 if problems else 0)
