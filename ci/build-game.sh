#!/usr/bin/env bash
# Build Midnight Club: Los Angeles for Linux inside Ubuntu 22.04 (glibc 2.35).
#
#   build-game.sh <upstream-src> <own-repo> <output-dir>
#
# upstream-src : RenanQueiroz/mcla-recomp checked out at the release tag,
#                submodules included.
# own-repo     : this repository (generated code, patches, release files).
# output-dir   : where the finished build tree and archives are copied.
#
# No disc image is read here. The generated sources are committed in this
# repository and REXGLUE_USE_PREGENERATED keeps codegen from asking for one.
set -euo pipefail

ROOT=$(realpath "$1")
OWN=$(realpath "$2")
OUT=$(realpath "$3")
SDK="$ROOT/third_party/rexglue-sdk"
INST="$SDK/out/install/linux-amd64"
export CC=clang-20 CXX=clang++-20

say() { printf '[build] %s\n' "$*"; }

[ -d "$SDK" ] || { echo "no SDK submodule at $SDK"; exit 1; }
[ -f "$OWN/generated/default/sources.cmake" ] || { echo "no generated sources in $OWN"; exit 1; }

say "using the generated code committed in this repository"
rm -rf "$ROOT/generated/default"
mkdir -p "$ROOT/generated"
cp -a "$OWN/generated/." "$ROOT/generated/"

say "applying the game-source patches this Linux build needs"
# The shader pack was written by an MSVC build, whose PipelineDescription is 60
# bytes (68 with the hash); this compiler lays the same fields out in 58 (66).
# Without the patch the pack's Vulkan descriptions would be rejected as
# corrupted. See the patch for the layout and the conversion.
git -C "$ROOT" apply "$OWN/patches/shaderpack-linux-layout.patch"

say "applying the SDK patches (the lists in docs/building.md and FORK.md)"
mapfile -t UPSTREAM < <(awk '
  /^## Linux/ {inlinux=1}
  inlinux && /^```bash/ {code=1; next}
  code && /^```/ {exit}
  code && /^git apply \.\.\/\.\.\/patches\// {print}
  code && /^git -C thirdparty\/FFmpeg apply / {print}
' "$ROOT/docs/building.md")
[ ${#UPSTREAM[@]} -gt 0 ] || { echo "could not read the Linux patch list"; exit 1; }
for line in "${UPSTREAM[@]}"; do
  say ">>> $line"
  if [[ "$line" == "git -C thirdparty/FFmpeg apply "* ]]; then
    (cd "$SDK" && eval "$line")
  else
    git -C "$SDK" apply "${line#git apply }"
  fi
done

mapfile -t FORK < <(
  sed -n 's|^git apply ../../patches/\([^ ]*\.patch\).*|\1|p' "$ROOT/FORK.md" | grep -v -- '-mingw'
  echo "rexglue-pregenerated-codegen.patch"
)
say "${#FORK[@]} fork patches"
for p in "${FORK[@]}"; do
  if [ "$p" = "rexglue-pregenerated-codegen.patch" ]; then
    git -C "$SDK" apply "$OWN/patches/$p"
  else
    git -C "$SDK" apply "$ROOT/patches/$p"
  fi
done

say "building the SDK"
cd "$SDK"
cmake --preset linux-amd64 \
  -DREXGLUE_USE_VULKAN=ON \
  -DREXGLUE_ENABLE_TRACY=OFF \
  -DREXGLUE_ENABLE_FSR=OFF
cmake --build out/build/linux-amd64 --config Release --parallel "$(nproc)"
cmake --install out/build/linux-amd64 --config Release

say "configuring and building the game with the pre-generated code"
cd "$ROOT"
cmake --preset linux-amd64-release \
  -DCMAKE_PREFIX_PATH="$INST" \
  -DREXGLUE_USE_PREGENERATED=ON
cmake --build --preset linux-amd64-release --parallel "$(nproc)"

BUILD="$ROOT/out/build/linux-amd64-release"
[ -x "$BUILD/mcla" ] || { echo "no game binary at $BUILD/mcla"; exit 1; }

say "copying the build to $OUT"
mkdir -p "$OUT"
cp -a "$BUILD/mcla" "$OUT/"
# The runtime libraries are installed with the SDK. Some SDK builds also leave
# a copy beside the game's binary, so look there first and fall back to $INST/lib.
for lib in librexruntime.so librexgpu-xenos.so; do
  for dir in "$BUILD" "$INST/lib"; do
    if [ -f "$dir/$lib" ]; then
      cp -a "$dir/$lib" "$OUT/"
      break
    fi
  done
  [ -f "$OUT/$lib" ] || { echo "no $lib in $BUILD or $INST/lib"; exit 1; }
done

# The player's PC may have an older libstdc++ than the one GCC 13 built
# against. Ship the matching runtime and let the game's $ORIGIN rpath find it.
for lib in /usr/lib/x86_64-linux-gnu/libstdc++.so.6 /lib/x86_64-linux-gnu/libgcc_s.so.1; do
  [ -f "$lib" ] && cp -a "$lib" "$OUT/"
done

# The pack holds no game data (fingerprints and pipeline descriptions only) and
# saves the first-run shader compile. FindPack() looks for
# shaderpack/<title id>.shaderpack beside the executable or up to 6 parents up.
say "shipping the shader pack"
mkdir -p "$OUT/shaderpack"
cp "$ROOT/shaderpack/545407F8.shaderpack" "$OUT/shaderpack/"

say "glibc floor: $(objdump -T "$OUT/mcla" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)"
say "libstdc++ floor: $(objdump -T "$OUT/mcla" | grep -o 'GLIBCXX_[0-9.]*' | sort -Vu | tail -1)"
