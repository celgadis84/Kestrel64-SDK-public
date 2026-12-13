#!/bin/sh
# Framebuffer md5 of tiny3d compat ROMs after a fixed instruction count (local dev helper).
#   tools/t3d_hash.sh [-b build-nologo] [-n maxinsn | -f maxflips] [names...]
# One line per ROM: name, md5 of the last scanned framebuffer. Used to check that a compat
# refactor leaves the output unchanged (compare against a run of the previous build). The
# frames are deterministic for a given ROM; a change of CPU timing shifts the scenes animated by
# elapsed time when stopped at an instruction count: -f stops after a number of display flips.
B=build-nologo; N=150000000; F=
while [ $# -gt 0 ]; do
  case $1 in
    -b) B=$2; shift 2 ;;
    -n) N=$2; shift 2 ;;
    -f) F=$2; shift 2 ;;
    *) break ;;
  esac
done
# optional local defaults: <sdk>/*/local_paths.env (KEY=VALUE); an environment variable wins
_K64D=$(cd "$(dirname "$0")" && pwd)
for _f in "$_K64D"/../local_paths.env "$_K64D"/../*/local_paths.env "$_K64D"/../../local_paths.env "$_K64D"/../../*/local_paths.env; do
  [ -f "$_f" ] || continue
  while IFS='=' read -r _k _v; do
    case $_k in ''|'#'*) continue ;; esac
    eval "[ -n \"\${$_k}\" ] || export $_k=\"\$_v\""
  done < "$_f"
done
EXE=${KESTREL_EXE:-kestrel64}
TMP=${TMPDIR:-/tmp}/t3d_hash.$$
mkdir -p "$TMP"
if [ $# -eq 0 ]; then
  set -- $(ls "$B"/compat/t3d_*.z64 | sed 's/.*t3d_\(.*\)\.z64/\1/')
fi
for n in "$@"; do
  rom="$B/compat/t3d_$n.z64"
  bmp="$TMP/$n.bmp"
  rm -f "$bmp"
  if [ -n "$F" ]; then LIM="KESTREL_MAXFLIPS=$F"; else LIM="KESTREL_MAXINSN=$N"; fi
  env $LIM KESTREL_FBDUMP=$(cygpath -m "$bmp") KESTREL_AUDIO=0 timeout 200 "$EXE" "$rom" --run >/dev/null 2>&1
  if [ -f "$bmp" ]; then echo "$n $(md5sum < "$bmp" | cut -c1-32)"; else echo "$n NO-FB"; fi
done
rm -rf "$TMP"
