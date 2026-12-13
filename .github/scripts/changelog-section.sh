#!/usr/bin/env bash
# Prints a version's section of a changelog, without its heading: changelog-section.sh <CHANGELOG.md> <version>
set -euo pipefail
awk -v v="$2" '
    /^## \[/ { if (found) exit; found = index($0, "## [" v "]") == 1; next }
    found && /^\[[^]]+\]: / { next }
    found { print }
' "$1"
