#!/bin/sh
# Stands in for the DEE tools and for dee_shim. The first line of the input file picks the behaviour.
here=$(dirname "$0"); tool=$(basename "$0"); out=; work=
: > "$here/$tool.args"
for a in "$@"; do printf '%s\n' "$a" >> "$here/$tool.args"; done
if [ "$tool" = dee_shim ]; then
  # Like the real one: DEE runs as a child, and a signal to dee_shim does not reach it.
  while [ "$1" != -- ]; do [ "$1" = --binary ] && binary=$2; shift; done
  shift
  [ -x "$binary" ] || { echo "dee_shim ERROR: $binary: No such file"; exit 1; }
  "$binary" "$@" & wait $!; exit
fi
for a in "$@"; do
  case "$prev" in -i) in=$a;; -o) out=$a;; --output-manifest) [ "$tool" = dee_measure_loudness ] && out=$a;; --temp-dir) work=$a;; --input-manifest) cp "$a" "$here/seen.json";; esac
  prev=$a
done
echo $$ > "$here/$tool.pid"
[ -n "$work" ] && echo big > "$work/element.wav"
mode=$(head -n 1 "$in")
# Before any output: the test cancels on the first progress it sees.
case "$tool:$mode" in dee_measure_loudness:*) ;; *:stubborn) trap '' TERM;; esac
printf '\n[2026-12-27 19:35:39.200] Step 1/1 : Working\n\n\r[>      ] 0 %%\r[==>    ] 40 %%'
case "$tool:$mode" in
  dee_measure_loudness:badjson) echo '{"loudness_manifest": ' > "$out"; exit 0;;
  dee_measure_loudness:*) ;;
  dee_ddpjoc_encoder:fail|*:failall) echo partial > "$out"
    printf '\n[2026-12-27 19:35:39.296] ERROR: Unsupported thing.\n\n---- Summary of errors and warnings ----\nERROR: Unsupported thing.\n----\nExecution time: 1 seconds\nExit code: 1\n'
    exit 1;;
  *:hang) echo partial > "$out"; exec sleep 60;;
  *:stubborn) echo partial > "$out"; while :; do sleep 1; done;;
  *:crash) kill -SEGV $$;;
  *:nothing) exit 0;;
esac
if [ "$tool" = dee_measure_loudness ]; then
  cat > "$out" <<J
{"loudness_manifest": {"version": "2.0.0", "tracks": [{"id": "a \"b\" {", "atmos_loudness": {
 "binaural": {"integrated_loudness": -10.5, "true_peaks": [-0.5, -1.0]},
 "multichannel": {"integrated_loudness": -18.51, "gated": null, "true_peaks": [-15.0, -3.25, -120.0], "duration": 96000}}}]}}
J
else
  echo "$tool" > "$out"
  [ "$tool" = dee_dthd_encoder ] && { echo log > "$out.log.html"; echo job > "$out.mll"; printf '\n[2026-12-27 19:35:39.296] WARNING: Odd ramps.\n'; }
fi
printf '\r[======>] 100 %%\n\nExecution time: 1 seconds\nExit code: 0\n'
