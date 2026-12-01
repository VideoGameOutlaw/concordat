#!/bin/sh
# Builds without cmake, from any directory. Arguments pick targets (concordat, tests, bench); none builds all three.
# BUILD, CXX, CXXFLAGS and LDFLAGS can be overridden. Output goes to $BUILD (default: build/ next to this script).
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
B="${BUILD:-$HERE/build}"
mkdir -p "$B"
B="$(cd "$B" && pwd)"
cd "$HERE"
CXX="${CXX:-c++}"
FLAGS="-std=c++20 ${CXXFLAGS:--O2} -ffp-contract=off -Wall -Wextra -Wshadow -Isrc -Itests -pthread"
if [ "$(uname)" = Darwin ]; then LD="${LDFLAGS:--Wl,-adhoc_codesign}"; else LD="${LDFLAGS:-}"; fi
TARGETS="${*:-concordat tests bench}"
rm -f "$B/.todo"
objs() {
  for s in "$@"; do
    o="$B/$(echo "$s" | tr / _ | sed 's/\.cpp$/.o/')"
    echo "$o"
    if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || [ -n "$(find src cli tests \( -name '*.hpp' -o -name '*.inc' \) -newer "$o" | head -1)" ]; then
      echo "$s" >> "$B/.todo"
    fi
  done
}
want() { case " $TARGETS " in *" $1 "*) true;; *) false;; esac; }
LIB=$(objs src/*/*.cpp)
CLI=""; TST=""; BEN=""
if want concordat; then CLI=$(objs cli/*.cpp); fi
if want tests; then TST=$(objs tests/*.cpp); fi
if want bench; then BEN=$(objs tools/bench.cpp); fi
if [ -f "$B/.todo" ]; then
  export B CXX FLAGS
  # shellcheck disable=SC2016
  xargs -P 4 -I{} sh -c '$CXX $FLAGS -c "$1" -o "$B/$(echo "$1" | tr / _ | sed "s/\.cpp$/.o/")" || exit 255' sh {} < "$B/.todo"
fi
# shellcheck disable=SC2086
{
if [ -n "$CLI" ]; then $CXX $FLAGS $LIB $CLI -o "$B/concordat" $LD; fi
if [ -n "$TST" ]; then $CXX $FLAGS $LIB $TST -o "$B/concordat_tests" $LD; fi
if [ -n "$BEN" ]; then $CXX $FLAGS $LIB $BEN -o "$B/concordat_bench" $LD; fi
}
