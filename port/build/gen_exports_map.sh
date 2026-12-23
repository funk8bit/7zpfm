#!/usr/bin/env bash
# gen_exports_map.sh — render a linker version script from the allowlist.
#
#   gen_exports_map.sh <abi_exports.txt> <out.map> [elf|macho]
#
# The allowlist file is the single source of truth: one symbol per line, comment
# lines start with '#', no blank lines. Output is deterministic (LC_ALL=C sort,
# no timestamps): the same input always renders a byte-identical map, so the
# build can regenerate it every time and a test can cmp two renders.
#
# The rendered map exports exactly the listed symbols globally and makes EVERY
# other symbol local — that is what closes the seam: an export added to the
# header but not to the list cannot leave the shared object dynamic.
#
# A list that cannot be read in full fails the run with the failing tool's
# message and leaves <out.map> as it was; a list of comments only renders an
# empty export list.
set -euo pipefail

if [ $# -lt 2 ] || [ $# -gt 3 ]; then
  echo "usage: $0 <abi_exports.txt> <out.map> [elf|macho]" >&2
  exit 2
fi

list=$1
out=$2
style=${3:-elf}
case "$style" in
  elf|macho) ;;
  *) echo "gen_exports_map: unknown style: $style (expected elf or macho)" >&2; exit 2 ;;
esac

if [ ! -r "$list" ]; then
  echo "gen_exports_map: cannot read allowlist: $list" >&2
  exit 2
fi

tmp=$(mktemp -- "${out}.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT

# grep exits 1 when it selects no line (a list of comments only), which is
# not an error; 2 (unreadable, a directory, a read error) fails the pipeline.
{
  if [ "$style" = macho ]; then
    { grep -v -e '^#' -e '^[[:space:]]*$' -- "$list" || [ $? -eq 1 ]; } | LC_ALL=C sort | sed 's/^/_/'
  else
  echo '{'
  echo '  global:'
  { grep -v -e '^#' -e '^[[:space:]]*$' -- "$list" || [ $? -eq 1 ]; } | LC_ALL=C sort | sed 's/^/    /; s/$/;/'
  echo '  local:'
  echo '    *;'
  echo '};'
  fi
} >"$tmp"

mv -- "$tmp" "$out"
trap - EXIT
