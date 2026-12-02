"""Minimal KiCad symbol-library loader: flattens `extends`, reports pin geometry."""
import copy
import os
from sexpdata import loads, Symbol

KICAD_SYM_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols"
_cache = {}


def S(x):
    return Symbol(x)


def head(node):
    return node[0].value() if isinstance(node, list) and node and isinstance(node[0], Symbol) else None


def _load_file(path):
    if path not in _cache:
        with open(path) as f:
            tree = loads(f.read())
        _cache[path] = {n[1]: n for n in tree[1:] if head(n) == "symbol"}
    return _cache[path]


def lib_path(lib, local_dir):
    p = os.path.join(local_dir, f"{lib}.kicad_sym")
    return p if os.path.exists(p) else os.path.join(KICAD_SYM_DIR, f"{lib}.kicad_sym")


def get_symbol(lib_id, local_dir):
    """Return a flattened symbol node renamed to 'Lib:Name' for embedding in lib_symbols."""
    lib, name = lib_id.split(":")
    syms = _load_file(lib_path(lib, local_dir))
    node = copy.deepcopy(syms[name])
    ext = next((n for n in node if head(n) == "extends"), None)
    if ext is not None:
        parent = copy.deepcopy(syms[ext[1]])
        child_props = {n[1]: n for n in node if head(n) == "property"}
        out = [S("symbol"), name]
        for n in parent[2:]:
            if head(n) == "property" and n[1] in child_props:
                out.append(child_props.pop(n[1]))
            elif head(n) == "symbol":
                n[1] = n[1].replace(ext[1], name, 1)
                out.append(n)
            else:
                out.append(n)
        # insert remaining child-only properties after the last property
        idx = max(i for i, n in enumerate(out) if head(n) == "property") + 1
        for p in child_props.values():
            out.insert(idx, p)
            idx += 1
        node = out
    node[1] = lib_id
    return node


def pins(sym):
    """{number: (x, y, angle, name, etype)} for unit 1 / body style 1 (and common unit 0)."""
    result = {}
    for sub in sym:
        if head(sub) != "symbol":
            continue
        unit, style = sub[1].rsplit("_", 2)[-2:]
        if unit not in ("0", "1") or style not in ("0", "1"):
            continue
        for p in sub:
            if head(p) != "pin":
                continue
            etype = p[1].value()
            at = next(n for n in p if head(n) == "at")
            nm = next(n for n in p if head(n) == "name")[1]
            num = next(n for n in p if head(n) == "number")[1]
            result[num] = (float(at[1]), float(at[2]), int(at[3]) if len(at) > 3 else 0, nm, etype)
    return result


if __name__ == "__main__":
    import sys
    for lid in sys.argv[1:]:
        s = get_symbol(lid, os.path.dirname(os.path.abspath(__file__)) + "/../../lib")
        print(lid, {k: (v[3], v[4]) for k, v in pins(s).items()})
