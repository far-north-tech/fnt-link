#!/usr/bin/env bash
# Version checks (Semantic Versioning 2.0.0 for the protocol, the C library and the TypeScript package).
#
#   versions.sh consistency      the version numbers agree with each other (every build)
#   versions.sh bumped <base>    each part changed since <base> has a higher version and a changelog section; a
#                                version that was never released (no tag) may be amended without a bump
#   versions.sh current <part>   prints a part's version (protocol, c or ts)
#
# Run from the repository root.
set -euo pipefail

fail() {
    echo "::error title=$1::$2"
    exit 1
}

semver='^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'

version_of() {   # version_of <part> [<ref>]
    local part=$1 ref=${2:-}
    local file
    case $part in
        protocol) file=spec/VERSION ;;
        c) file=c/VERSION ;;
        ts) file=ts/package.json ;;
    esac
    local text
    if [[ -n $ref ]]; then
        text=$(git show "$ref:$file" 2>/dev/null) || return 0
    else
        text=$(cat "$file")
    fi
    if [[ $part == ts ]]; then
        node -e 'console.log(JSON.parse(require("fs").readFileSync(0, "utf8")).version)' <<< "$text"
    else
        head -n 1 <<< "$text"
    fi
}

changelog_of() {
    case $1 in protocol) echo spec/CHANGELOG.md ;; c) echo c/CHANGELOG.md ;; ts) echo ts/CHANGELOG.md ;; esac
}

# Paths whose change is a change of the part (tests, docs outside the interface, and vectors are not)
paths_of() {
    case $1 in
        protocol) echo spec/protocol.md ;;
        c) echo c/include c/src c/CMakeLists.txt ;;
        ts) echo ts/src ts/package.json ;;
    esac
}

consistency() {
    local protocol c ts
    protocol=$(version_of protocol)
    c=$(version_of c)
    ts=$(version_of ts)
    for pair in "protocol:$protocol" "c:$c" "ts:$ts"; do
        [[ ${pair#*:} =~ $semver ]] || fail "Bad version" "${pair%%:*} version \"${pair#*:}\" is not MAJOR.MINOR.PATCH."
    done
    grep -q "^\*\*Version ${protocol//./\\.}\*\*" spec/protocol.md ||
        fail "Spec version" "spec/protocol.md does not state version $protocol (spec/VERSION)."
    grep -q "#define FNT_LINK_PROTOCOL_VERSION \"$protocol\"" c/include/fnt_link/fnt_link.h ||
        fail "C protocol version" "FNT_LINK_PROTOCOL_VERSION is not $protocol: update the C library for the protocol."
    grep -q "#define FNT_LINK_LIBRARY_VERSION  \"$c\"" c/include/fnt_link/fnt_link.h ||
        fail "C library version" "FNT_LINK_LIBRARY_VERSION is not $c (c/VERSION)."
    grep -q "export const PROTOCOL_VERSION = \"$protocol\";" ts/src/constants.ts ||
        fail "TS protocol version" "PROTOCOL_VERSION in ts/src/constants.ts is not $protocol."
    local lock
    lock=$(node -e 'const j = require("./ts/package-lock.json"); console.log(j.version + " " + j.packages[""].version)')
    [[ $lock == "$ts $ts" ]] || fail "package-lock.json" "ts/package-lock.json has $lock, package.json $ts."
    for part in protocol c ts; do
        local v
        v=$(version_of $part)
        grep -qE "^## \[${v//./\\.}\]" "$(changelog_of $part)" ||
            fail "Changelog missing" "$(changelog_of $part) has no \"## [$v]\" section."
    done
    echo "Versions agree: protocol $protocol, C library $c, TypeScript package $ts."
}

bumped() {
    local base=$1
    for part in protocol c ts; do
        # shellcheck disable=SC2046
        if git diff --quiet "$base"...HEAD -- $(paths_of $part); then
            continue
        fi
        local now before
        now=$(version_of $part)
        before=$(version_of $part "$base")
        if [[ -z $before ]]; then
            echo "$part: new at $now"
            continue
        fi
        if [[ $now == "$before" ]]; then
            if git rev-parse -q --verify "refs/tags/$part-v$now" > /dev/null; then
                fail "Version not bumped" "$part changed but is still $now, which is released (tag $part-v$now)."
            fi
            echo "$part: $now is not released yet, so it may change"
            continue
        fi
        if [[ $(printf '%s\n%s\n' "$before" "$now" | sort -V | tail -n 1) != "$now" ]]; then
            fail "Version went down" "$part is $now, $before on $base."
        fi
        echo "$part: $before -> $now"
    done
}

case ${1:-} in
    consistency) consistency ;;
    bumped) bumped "${2:?base ref}" ;;
    current) version_of "${2:?part}" ;;
    *) echo "usage: $0 consistency | bumped <base> | current <part>" >&2; exit 2 ;;
esac
