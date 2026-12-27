#!/bin/bash
# Collect the imports the engine does not cover yet, from the installed games given by
# their id, into tools/wanted.txt for gen_api.py.
#   tools/wanted.sh hl portal
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
for id in "$@"; do "$here/build/valve32" check "$id" | sed -n 's/^    _//p'; done | sort -u > "$here/tools/wanted.txt"
echo "$(wc -l < "$here/tools/wanted.txt") names in tools/wanted.txt"
