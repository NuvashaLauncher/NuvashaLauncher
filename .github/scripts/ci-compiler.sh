#!/usr/bin/env bash

set -u

if [[ "${1:-}" == --report ]]; then
  ccache --show-stats
  if [[ -s "$CI_COMPILER_TIMINGS" ]]; then
    awk '{
      count[$1]++
      elapsed[$1] += $2
    }
    END {
      print "Compiler driver timings (summed elapsed seconds; parallel calls overlap):"
      split("compile link compile-and-link", phases)
      for (i = 1; i <= 3; i++) {
        phase = phases[i]
        printf "  %-17s %7.2fs across %d calls\n", phase, elapsed[phase] / 1000000, count[phase]
      }
      if (count["compile-and-link"] > 0) {
        print "GCC subprocess CPU time in combined calls:"
        printf "  compile/assemble  %7.2fs\n", elapsed["compile-cpu"]
        printf "  link              %7.2fs\n", elapsed["link-cpu"]
      }
    }' "$CI_COMPILER_TIMINGS"
  fi
  exit
fi

phase=link
for arg in "$@"; do
  case "$arg" in
    -c) phase=compile; break ;;
    *.c) phase=compile-and-link ;;
  esac
done

started=${EPOCHREALTIME/./}
status=0
if [[ "$phase" == compile-and-link ]]; then
  subprocess_timings="$CI_COMPILER_TIMINGS.$BASHPID"
  LC_ALL=C ccache gcc "-time=$subprocess_timings" "$@" || status=$?
else
  ccache gcc "$@" || status=$?
fi
finished=${EPOCHREALTIME/./}
printf '%s %d\n' "$phase" "$((finished - started))" >> "$CI_COMPILER_TIMINGS"
if [[ "$phase" == compile-and-link && -f "$subprocess_timings" ]]; then
  awk '
    $3 == "cc1" || $3 == "as" { printf "compile-cpu %.6f\n", $1 + $2 }
    $3 == "collect2" { printf "link-cpu %.6f\n", $1 + $2 }
  ' "$subprocess_timings" >> "$CI_COMPILER_TIMINGS"
  rm -f "$subprocess_timings"
fi
exit "$status"
