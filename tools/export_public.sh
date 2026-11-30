#!/bin/sh
# Export the public tree from this (private) repo, check it, and commit it into a checkout of
# the public repo. Nothing is pushed.
#
# Usage: tools/export_public.sh [--ref REF] [PUBLIC_CHECKOUT]
#   REF              commit to export (default HEAD; uncommitted changes are never exported)
#   PUBLIC_CHECKOUT  a local clone of the public repo. Without it, only the checks run.
#
# What's left out: everything marked export-ignore in .gitattributes (CLAUDE.md, .claude/,
# tools/export_denylist.txt, tools/export_allowlist.txt). The export fails if it contains any
# of them, a pattern from tools/export_denylist.txt, an email address other than the public
# contacts in tools/export_allowlist.txt, or if `reuse lint` fails; and it won't commit as an
# author whose email isn't one of those contacts (or a GitHub noreply address).
set -eu
cd "$(dirname "$0")/.."
REPO=$(pwd)

REF=HEAD
if [ "${1:-}" = "--ref" ]; then REF=$2; shift 2; fi
PUBLIC=${1:-}

SHA=$(git rev-parse --short "$REF^{commit}")
DESC=$(git describe --tags --always "$REF")
if [ "$REF" = HEAD ] && [ -n "$(git status --porcelain)" ]; then
  echo "note: uncommitted changes are not exported (exporting $SHA)" >&2
fi

if command -v reuse >/dev/null 2>&1; then
  REUSE=reuse
else
  echo "reuse not found: pipx install reuse (or pip install reuse)" >&2
  exit 1
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
OUT=$TMP/tree
mkdir "$OUT"
git archive --format=tar "$REF" | tar -x -C "$OUT"

fail=0
problem() { echo "FAIL: $*" >&2; fail=1; }

echo "== left out"
for p in CLAUDE.md .claude tools/export_denylist.txt tools/export_allowlist.txt; do
  [ -e "$OUT/$p" ] && problem "$p is in the export (check .gitattributes)"
done

echo "== private references"
if [ -f tools/export_denylist.txt ]; then
  grep -v '^[[:space:]]*\(#\|$\)' tools/export_denylist.txt > "$TMP/deny" || true
  if [ -s "$TMP/deny" ] && grep -rnIiF -f "$TMP/deny" "$OUT" > "$TMP/hits"; then
    sed "s|^$OUT/||" "$TMP/hits" >&2
    problem "denylisted text (tools/export_denylist.txt)"
  fi
fi

echo "== email addresses"
# The project's public contacts (CODE_OF_CONDUCT.md) are allowed; any other address fails.
: > "$TMP/allow"
[ -f tools/export_allowlist.txt ] && grep -v '^[[:space:]]*\(#\|$\)' tools/export_allowlist.txt > "$TMP/allow" || true
grep -rnIoE '[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}' "$OUT" \
  --exclude-dir=LICENSES > "$TMP/mail_all" || true
awk -F: 'NR == FNR { ok[tolower($0)] = 1; next } !(tolower($NF) in ok)' "$TMP/allow" "$TMP/mail_all" > "$TMP/mail"
if [ -s "$TMP/mail" ]; then
  sed "s|^$OUT/||" "$TMP/mail" >&2
  problem "email addresses in the export"
fi

echo "== reuse lint"
(cd "$OUT" && "$REUSE" lint > "$TMP/reuse" 2>&1) || { tail -20 "$TMP/reuse" >&2; problem "reuse lint"; }

if [ "$fail" -ne 0 ]; then
  echo "Export of $SHA NOT ok; nothing written." >&2
  exit 1
fi
echo "Export of $DESC ($SHA) ok: $(find "$OUT" -type f | wc -l | tr -d ' ') files."

[ -z "$PUBLIC" ] && exit 0

# ---- write it into the public checkout: the tree replaces everything there except .git
[ -d "$PUBLIC/.git" ] || { echo "$PUBLIC is not a git checkout" >&2; exit 1; }
cd "$PUBLIC"
[ -z "$(git status --porcelain)" ] || { echo "$PUBLIC has uncommitted changes" >&2; exit 1; }
[ "$(git rev-parse --show-toplevel)" != "$REPO" ] || { echo "that's this repo" >&2; exit 1; }
# The commit's author goes public too: only a public contact (tools/export_allowlist.txt) or a
# GitHub noreply address, never whatever global identity this machine has. Set it once with
# git -C PUBLIC_CHECKOUT config user.name / user.email.
AUTHOR=$(git config user.email || true)
if ! { [ -f "$REPO/tools/export_allowlist.txt" ] &&
       grep -v '^[[:space:]]*\(#\|$\)' "$REPO/tools/export_allowlist.txt" | grep -qixF "$AUTHOR"; } &&
   ! printf '%s' "$AUTHOR" | grep -qiE '@users\.noreply\.github\.com$'; then
  echo "refusing: $PUBLIC commits as '$AUTHOR', which isn't a public contact. Set its identity:" >&2
  echo "  git -C $PUBLIC config user.email <an address in tools/export_allowlist.txt>" >&2
  exit 1
fi
git rm -rq --ignore-unmatch . >/dev/null
(cd "$OUT" && tar -cf - .) | tar -xf -
git add -A
if git diff --cached --quiet; then
  echo "No changes against the public repo."
  exit 0
fi
git commit -q -m "Release $DESC" -m "Exported from the private repository at $SHA."
echo "Committed in $PUBLIC: $(git log --oneline -1)"
echo "Review, then push: git -C $PUBLIC push"
