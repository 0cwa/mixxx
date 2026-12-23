#!/usr/bin/env bash
# Build the Bungee v2.4.15 static library the same way the fork CI does
# (official sources, pinned commit, static, -ffast-math -fno-finite-math-only
# for pffft) so the scaler quality harness measures the CI configuration.
#
# Applies bungee-splice-grain.patch, which lets Bungee join the end of a loop
# with its start (Stretcher::spliceGrain). Set BUNGEE_UNPATCHED=1 to build the
# official sources. Mixxx then crossfades loops before Bungee.
#
# Usage: build_bungee.sh <work-dir>
# Prints the CMake arguments to pass to the Mixxx configure step.
set -euo pipefail
WORK="${1:?work dir}"
PATCH="$(dirname "$(readlink -f "$0")")/bungee-splice-grain.patch"
SRC="$WORK/bungee-src"
BLD="$WORK/bungee-build"
PREFIX="$WORK/bungee-prefix"
if [ ! -d "$SRC/.git" ]; then
  git clone --depth=1 --branch v2.4.15 --recurse-submodules --shallow-submodules \
    https://github.com/kupix/bungee.git "$SRC"
fi
if command -v git >/dev/null; then test "$(git -C "$SRC" rev-parse HEAD)" = "7354c0c62652dd85af90fddfeec307881f3b4252"; fi
if grep -q spliceGrain "$SRC/bungee/Bungee.h"; then PATCHED=1; else PATCHED=0; fi
if [ "${BUNGEE_UNPATCHED:-0}" = 1 ]; then
  if [ "$PATCHED" = 1 ]; then patch -d "$SRC" -p1 -R -i "$PATCH" >/dev/null; fi
elif [ "$PATCHED" = 0 ]; then
  patch -d "$SRC" -p1 -i "$PATCH" >/dev/null
fi
cat > "$SRC/CMakeLists.txt" <<'CMAKEEOF'
cmake_minimum_required(VERSION 3.21)
project(bungee VERSION 2.4.15 LANGUAGES C CXX)
file(GLOB BUNGEE_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
add_library(bungee STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/pffft/pffft.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/pffft/fftpack.c"
  ${BUNGEE_SRCS})
set_target_properties(bungee PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON)
target_include_directories(bungee PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/eigen"
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/pffft")
target_compile_definitions(bungee PRIVATE BUNGEE_VISIBILITY= BUNGEE_SELF_TEST=0
  BUNGEE_VERSION="2.4.15" EIGEN_DONT_PARALLELIZE=1 eigen_assert=BUNGEE_ASSERT1)
target_compile_options(bungee PRIVATE -fwrapv)
set_source_files_properties(
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/pffft/pffft.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/submodules/pffft/fftpack.c"
  PROPERTIES COMPILE_OPTIONS "-ffast-math;-fno-finite-math-only")
install(TARGETS bungee ARCHIVE DESTINATION lib)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bungee/" DESTINATION include/bungee
  FILES_MATCHING PATTERN "*.h")
CMAKEEOF
cmake -S "$SRC" -B "$BLD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" >/dev/null
cmake --build "$BLD" --parallel
cmake --install "$BLD" >/dev/null
test -f "$PREFIX/lib/libbungee.a"
echo "-DBUNGEE=ON -DBungee_INCLUDE_DIR=$PREFIX/include -DBungee_LIBRARY=$PREFIX/lib/libbungee.a"
