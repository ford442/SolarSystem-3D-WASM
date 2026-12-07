#!/bin/bash
set -e

BUILD_JOBS="${BUILD_JOBS:-$(nproc 2>/dev/null || echo 4)}"

# --- NEW: Source Emscripten SDK Environment ---
# Ensure emcmake is available
if ! command -v emcmake &> /dev/null; then
    if [ -f "/content/build_space/emsdk/emsdk_env.sh" ]; then
        source /content/build_space/emsdk/emsdk_env.sh
    else
        echo "Warning: emsdk_env.sh not found and emcmake is not in PATH."
    fi
fi
# ----------------------------------------------

# Directory to hold external dependencies
EXTERNAL_DIR="external"
mkdir -p "$EXTERNAL_DIR"

# --- 1. GLM (Header Only) ---
GLM_DIR="$EXTERNAL_DIR/glm"
# Pinned release tag: cloning HEAD made every fresh checkout (and CI run) build against
# whatever GLM happened to be on master that day.
GLM_TAG="1.0.3"
if [ ! -d "$GLM_DIR" ]; then
    echo "Fetching GLM $GLM_TAG..."
    git clone --depth 1 --branch "$GLM_TAG" https://github.com/g-truc/glm.git "$GLM_DIR"
elif [ -d "$GLM_DIR/.git" ] && [ "$(git -C "$GLM_DIR" describe --tags --exact-match 2>/dev/null)" != "$GLM_TAG" ]; then
    echo "GLM in $GLM_DIR is not at $GLM_TAG; moving it there..."
    git -C "$GLM_DIR" fetch --depth 1 origin tag "$GLM_TAG"
    git -C "$GLM_DIR" -c advice.detachedHead=false checkout "$GLM_TAG"
else
    echo "GLM $GLM_TAG already exists in $GLM_DIR"
fi

# --- 2. Assimp (Static Library for WebAssembly) ---
ASSIMP_DIR="$EXTERNAL_DIR/assimp"
# CI restores only external/assimp/build-wasm/ (the .a). That creates ASSIMP_DIR
# without include/assimp/types.h, so a mere directory check would skip the clone.
if [ ! -f "$ASSIMP_DIR/include/assimp/types.h" ]; then
    echo "Fetching Assimp sources..."
    SRC_TMP=$(mktemp -d)
    git clone --depth 1 --branch v5.3.1 https://github.com/assimp/assimp.git "$SRC_TMP/assimp"
    mkdir -p "$ASSIMP_DIR"
    rm -rf "$ASSIMP_DIR/include"
    cp -a "$SRC_TMP/assimp/include" "$ASSIMP_DIR/include"
    if [ ! -f "$ASSIMP_DIR/CMakeLists.txt" ]; then
        cp -a "$SRC_TMP/assimp/." "$ASSIMP_DIR/"
    fi
    rm -rf "$SRC_TMP"
else
    echo "Assimp already exists in $ASSIMP_DIR"
fi

# Two builds of the same sources: build-wasm for the single-threaded SolarSystem.wasm, and
# build-wasm-mt (-pthread: atomics + bulk memory) for SolarSystem-mt.wasm, since a
# shared-memory link rejects any object built without atomics. SOLARSYSTEM_WEB_THREADS=0
# skips the second one (build-web.sh --no-threads).
build_assimp() {
    local build_dir="$1"
    local thread_flags="$2"

    # Clean previous failed builds to ensure new flags take effect
    if [ -d "$build_dir" ] && [ ! -f "$build_dir/lib/libassimp.a" ]; then
        echo "Cleaning incomplete build in $build_dir..."
        rm -rf "$build_dir"
    fi

    if [ -f "$build_dir/lib/libassimp.a" ]; then
        echo "Assimp library already built at $build_dir/lib/libassimp.a"
        return
    fi

    echo "Building Assimp for WebAssembly in $build_dir ${thread_flags:+($thread_flags)}..."
    mkdir -p "$build_dir"
    (
        cd "$build_dir"
        # Configure Assimp
        # - Disable tests, tools, and exporters to save space/time
        # - Build static library
        # - Disable warnings as errors to pass strict compiler checks
        # - Explicitly disable Werror in compiler flags
        emcmake cmake "$ASSIMP_DIR_ABS" \
            -DCMAKE_BUILD_TYPE=Release \
            -DBUILD_SHARED_LIBS=OFF \
            -DASSIMP_BUILD_TESTS=OFF \
            -DASSIMP_BUILD_ASSIMP_TOOLS=OFF \
            -DASSIMP_NO_EXPORT=ON \
            -DASSIMP_BUILD_ZLIB=ON \
            -DASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT=OFF \
            -DASSIMP_BUILD_OBJ_IMPORTER=ON \
            -DASSIMP_BUILD_FBX_IMPORTER=ON \
            -DASSIMP_BUILD_GLTF_IMPORTER=ON \
            -DASSIMP_BUILD_COLLADA_IMPORTER=ON \
            -DASSIMP_WARNINGS_AS_ERRORS=OFF \
            -DCMAKE_C_FLAGS="$thread_flags" \
            -DCMAKE_CXX_FLAGS="-Wno-error -w -fwasm-exceptions $thread_flags" \
            -DCMAKE_EXE_LINKER_FLAGS="-fwasm-exceptions $thread_flags" \
            -DCMAKE_INSTALL_PREFIX="$PWD/install"

        # Build
        emmake make -j"$BUILD_JOBS"
    )
}

ASSIMP_DIR_ABS="$(cd "$ASSIMP_DIR" && pwd)"
build_assimp "$ASSIMP_DIR_ABS/build-wasm" ""
if [ "${SOLARSYSTEM_WEB_THREADS:-1}" != "0" ]; then
    build_assimp "$ASSIMP_DIR_ABS/build-wasm-mt" "-pthread"
fi

echo "Dependencies setup complete."
