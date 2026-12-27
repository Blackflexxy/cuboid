#!/bin/bash
# Packs the built plugins and the command line tool: package.sh <build dir> <archive name without extension>
set -e
build=$1 name=$2 out=$1/package/$2
rm -rf "$out"; mkdir -p "$out"
for f in "$build"/plugins/*_artefacts/Release/{VST3/*.vst3,AU/*.component,Standalone/*}; do
  [ -e "$f" ] || continue
  case "$f" in *.pdb|*.ilk|*.exp|*.lib) continue ;; esac
  cp -R "$f" "$out/"
done
for f in "$build"/cli/{cuboid,Release/cuboid.exe}; do if [ -f "$f" ]; then cp "$f" "$out/"; fi; done
cp README.md "$out/"
find "$out" \( -name '*.exp' -o -name '*.lib' -o -name '*.pdb' \) -type f -delete
case "$(uname)" in
  Darwin) rm -f "$name.zip"; ditto -c -k --norsrc --keepParent "$out" "$name.zip" ;;
  Linux) strip --strip-unneeded "$out"/*.vst3/Contents/*/*.so "$out/cuboid" "$out/Cuboid Composer"; tar -C "$build/package" -czf "$name.tar.gz" "$name" ;;
  *) (cd "$build/package" && 7z a -bso0 "$name.zip" "$name") && mv "$build/package/$name.zip" . ;;
esac
command ls -l "$name".*
