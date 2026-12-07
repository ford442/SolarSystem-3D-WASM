#!/bin/bash
# Build script for Emscripten/WebAssembly
set -e

echo "================================================"
echo "  SolarSystem 3D - WebAssembly Build Script"
echo "================================================"

# 1. Resolve Project Root
SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )"
PROJECT_ROOT="$SCRIPT_DIR"
# Exported: setup_web_dependencies.sh (the Assimp build) reads it, and used to fall back to its own
# default of 55 jobs whenever this script was started without BUILD_JOBS in the environment.
export BUILD_JOBS="${BUILD_JOBS:-$(nproc 2>/dev/null || echo 4)}"
echo "Project Root: $PROJECT_ROOT"

# Keep staged-loading / explorer / companion JSON in sync with the planet catalog.
if command -v node >/dev/null 2>&1; then
    echo "Generating planet metadata from resource/planets.catalog.json..."
    node "$PROJECT_ROOT/scripts/generate-planet-metadata.mjs"
else
    echo "Warning: node not found; skipping planet metadata generation."
fi

# 2. Environment Setup (MOVED UP)
echo "------------------------------------------------"
# Default to sourcing emsdk unless skipped
SKIP_EMSDK=false

# Parse arguments
BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"
for arg in "$@"; do
    case $arg in
        --no-emsdk)
            SKIP_EMSDK=true
            shift
            ;;
        --debug)
            BUILD_TYPE=Debug
            shift
            ;;
        --no-threads)
            # Skip the pthread variant (SolarSystem-mt); the page then always runs the
            # single-threaded build, with every job inline.
            export SOLARSYSTEM_WEB_THREADS=0
            shift
            ;;
        --webgpu)
            # Also build the WebGPU binary (SolarSystem-wgpu[-mt], CMake SOLARSYSTEM_WEBGPU):
            # GLSL -> WGSL first (scripts/build-wgsl-shaders.sh needs glslang and tint, see
            # scripts/setup-webgpu-toolchain.sh). The page loads it only for ?gpu=webgpu on a
            # deployment built with VITE_WEBGPU_BUILD=1 (docs/plans/WEBGPU_BACKEND_PLAN.md).
            export SOLARSYSTEM_WEB_WEBGPU=1
            shift
            ;;
    esac
done
echo "CMake build type: $BUILD_TYPE"

if [ "$SKIP_EMSDK" = false ]; then
    if command -v emcc &> /dev/null; then
        echo "Using Emscripten already available on PATH."
    elif [ -f "/content/build_space/emsdk/emsdk_env.sh" ]; then
        source /content/build_space/emsdk/emsdk_env.sh
    elif [ -f "/root/emsdk/emsdk_env.sh" ]; then
        source /root/emsdk/emsdk_env.sh
    else
        echo "Error: Emscripten is not on PATH and no known emsdk_env.sh was found."
        exit 1
    fi
else
    echo "Skipping emsdk environment setup (as requested)."
fi

# .emsdk-version is the one pinned Emscripten (CI, the Assimp cache key and the README read it). A
# different emcc is not an error, since newer 6.0.x builds were checked by hand, but the Assimp
# libraries and the WebGPU port's Dawn tag are tied to the pin, so say so.
EMCC_VERSION=""
if command -v emcc >/dev/null 2>&1; then
    EMCC_VERSION="$(emcc --version 2>/dev/null | sed -n '1s/.* \([0-9][0-9.]*[-a-z]*\)\( .*\)\?$/\1/p')"
fi
if [ -f "$PROJECT_ROOT/.emsdk-version" ] && [ -n "$EMCC_VERSION" ]; then
    EMSDK_PINNED="$(tr -d '[:space:]' < "$PROJECT_ROOT/.emsdk-version")"
    if [ "$EMCC_VERSION" != "$EMSDK_PINNED" ]; then
        echo "Warning: emcc is $EMCC_VERSION but .emsdk-version pins $EMSDK_PINNED (CI builds with $EMSDK_PINNED)."
    fi
fi

# 3. Setup Dependencies
echo "------------------------------------------------"
echo "Checking and setting up dependencies..."
cd "$PROJECT_ROOT"

if [ -f "setup_web_dependencies.sh" ]; then
    chmod +x setup_web_dependencies.sh
    ./setup_web_dependencies.sh
else
    echo "Error: setup_web_dependencies.sh not found in $PROJECT_ROOT"
    exit 1
fi

# 4. Configure & Build
echo "------------------------------------------------"
# The web-release / web-debug presets in CMakePresets.json hold the configuration; this script
# adds the environment (emsdk, ccache) and the deploy step. Debug builds get their own
# directory so switching Debug<->Release no longer reconfigures one tree back and forth.
PRESET=web-release
BUILD_DIR="$PROJECT_ROOT/build-web"
if [ "$BUILD_TYPE" = "Debug" ]; then
    PRESET=web-debug
    BUILD_DIR="$PROJECT_ROOT/build-web-debug"
fi

CMAKE_ARGS=(-DCMAKE_BUILD_TYPE="$BUILD_TYPE")
# CI sets SOLARSYSTEM_WERROR=ON so a new warning fails the build; locally it is off.
if [ -n "${SOLARSYSTEM_WERROR:-}" ]; then
    CMAKE_ARGS+=(-DSOLARSYSTEM_WERROR="$SOLARSYSTEM_WERROR")
fi

# emcc is a wrapper script, so ccache goes in through its own hook rather than CMake's launcher.
if [ -z "${EM_COMPILER_WRAPPER:-}" ] && command -v ccache >/dev/null 2>&1; then
    export EM_COMPILER_WRAPPER=ccache
    echo "Using ccache for emcc."
fi

# The presets find the toolchain file through $EMSDK. emsdk_env.sh and setup-emsdk set it; when
# only emcc is on PATH, derive it from emcc's location (<emsdk>/upstream/emscripten/emcc).
if [ -z "${EMSDK:-}" ] && command -v emcc >/dev/null 2>&1; then
    EMCC_DIR="$(dirname "$(readlink -f "$(command -v emcc)")")"
    if [ -f "$EMCC_DIR/cmake/Modules/Platform/Emscripten.cmake" ] && [ "$(basename "$(dirname "$EMCC_DIR")")" = "upstream" ]; then
        export EMSDK="$(cd "$EMCC_DIR/../.." && pwd)"
    fi
fi

if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" ]; then
    echo "Running CMake preset $PRESET..."
    (cd "$PROJECT_ROOT" && cmake --preset "$PRESET" "${CMAKE_ARGS[@]}")
    echo "Building project..."
    (cd "$PROJECT_ROOT" && cmake --build --preset "$PRESET" -j"$BUILD_JOBS")
else
    # A distro-packaged emscripten has no emsdk layout, so the preset's toolchain path does not
    # resolve. emcmake supplies the toolchain itself.
    echo "No emsdk layout found; configuring with emcmake instead of the $PRESET preset."
    mkdir -p "$BUILD_DIR"
    emcmake cmake "${CMAKE_ARGS[@]}" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -B "$BUILD_DIR" "$PROJECT_ROOT"
    echo "Building project..."
    cmake --build "$BUILD_DIR" -j"$BUILD_JOBS"
fi

# The pthread variant (Release only): same sources with -pthread, output SolarSystem-mt.*.
# bootstrap.ts loads it on a cross-origin isolated page (docs/CROSS_ORIGIN_HEADERS.md).
BUILD_THREADS=false
MT_BUILD_DIR="$PROJECT_ROOT/build-web-mt"
if [ "${SOLARSYSTEM_WEB_THREADS:-1}" != "0" ] && [ "$BUILD_TYPE" = "Release" ]; then
    BUILD_THREADS=true
    if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" ]; then
        echo "Running CMake preset web-release-mt..."
        (cd "$PROJECT_ROOT" && cmake --preset web-release-mt "${CMAKE_ARGS[@]}")
        (cd "$PROJECT_ROOT" && cmake --build --preset web-release-mt -j"$BUILD_JOBS")
    else
        mkdir -p "$MT_BUILD_DIR"
        emcmake cmake "${CMAKE_ARGS[@]}" -DSOLARSYSTEM_WEB_THREADS=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
            -B "$MT_BUILD_DIR" "$PROJECT_ROOT"
        cmake --build "$MT_BUILD_DIR" -j"$BUILD_JOBS"
    fi
fi
# The WebGPU binaries (Release only, opt-in): SolarSystem-wgpu.*, plus -wgpu-mt with threads.
BUILD_WEBGPU=false
if [ "${SOLARSYSTEM_WEB_WEBGPU:-0}" = "1" ] && [ "$BUILD_TYPE" = "Release" ]; then
    BUILD_WEBGPU=true
    echo "Generating WGSL (scripts/build-wgsl-shaders.sh)..."
    "$PROJECT_ROOT/scripts/build-wgsl-shaders.sh"
    WGPU_PRESETS=(web-release-wgpu)
    if [ "$BUILD_THREADS" = true ]; then
        WGPU_PRESETS+=(web-release-wgpu-mt)
    fi
    for preset in "${WGPU_PRESETS[@]}"; do
        echo "Running CMake preset $preset..."
        (cd "$PROJECT_ROOT" && cmake --preset "$preset" "${CMAKE_ARGS[@]}")
        (cd "$PROJECT_ROOT" && cmake --build --preset "$preset" -j"$BUILD_JOBS")
    done
fi
cd "$BUILD_DIR"

# 5. Deploy to Web Frontend
echo "------------------------------------------------"
echo "Deploying artifacts to web frontend..."
# Ensure directories exist
mkdir -p "$PROJECT_ROOT/web/src"
mkdir -p "$PROJECT_ROOT/web/public"

# Copy the Glue Code to src (so it can be imported)
if [ -f "SolarSystem.js" ]; then
    cp SolarSystem.js "$PROJECT_ROOT/web/src/"
    echo "Copied SolarSystem.js to web/src/"
fi

# Copy low-res textures to public/ so the Vite dev server can serve them when
# WebResourceFetcher tries to fetch from /solar-system/resource/textures_low/.
# These are also preloaded into the .data file (CMakeLists.txt), so they are
# available in MEMFS even without the dev server.
mkdir -p "$PROJECT_ROOT/web/public/resource/textures_low"
if [ -d "$PROJECT_ROOT/resource/textures_low" ]; then
    cp -r "$PROJECT_ROOT/resource/textures_low/." "$PROJECT_ROOT/web/public/resource/textures_low/"
    echo "Copied resource/textures_low to web/public/resource/textures_low/"
fi
mkdir -p "$PROJECT_ROOT/web/public/resource/textures_mid"
if [ -d "$PROJECT_ROOT/resource/textures_mid" ]; then
    cp -r "$PROJECT_ROOT/resource/textures_mid/." "$PROJECT_ROOT/web/public/resource/textures_mid/"
    echo "Copied resource/textures_mid to web/public/resource/textures_mid/"
fi

# Keep the production-preview skybox fetch path valid when the external asset
# origin is not configured. Vite's SPA fallback otherwise answers missing DDS
# requests with index.html (HTTP 200), which would overwrite the valid MEMFS
# faces. These six tiny files are deterministic CI/local fallback fixtures.
mkdir -p "$PROJECT_ROOT/web/public/resource/textures/Main_SkyBox"
if [ -d "$PROJECT_ROOT/resource/textures_low/Main_SkyBox" ]; then
    cp -r "$PROJECT_ROOT/resource/textures_low/Main_SkyBox/." \
        "$PROJECT_ROOT/web/public/resource/textures/Main_SkyBox/"
    echo "Copied low-res skybox fallbacks to the runtime high-res fetch path"
fi

# Copy Assets to public (served at root URL)
if [ -f "SolarSystem.wasm" ]; then
    cp SolarSystem.wasm "$PROJECT_ROOT/web/public/"
    echo "Copied SolarSystem.wasm to web/public/"
fi
# Copy .data (Models, Shaders, Fonts)
if [ -f "SolarSystem.data" ]; then
    cp SolarSystem.data "$PROJECT_ROOT/web/public/"
    echo "Copied SolarSystem.data to web/public/"
fi

# The threaded glue goes to public/, not src/: Vite must not bundle it, because its workers
# import the same file again by URL. Both variants preload the same files, so they share
# SolarSystem.data (bootstrap.ts's locateFile maps SolarSystem-mt.data to it); refuse to
# deploy if the two packages ever differ.
rm -f "$PROJECT_ROOT/web/public/SolarSystem-mt.js" "$PROJECT_ROOT/web/public/SolarSystem-mt.wasm"
if [ "$BUILD_THREADS" = true ]; then
    if ! cmp -s "$MT_BUILD_DIR/SolarSystem-mt.data" "SolarSystem.data"; then
        echo "Error: SolarSystem-mt.data differs from SolarSystem.data; the variants must share one package."
        exit 1
    fi
    cp "$MT_BUILD_DIR/SolarSystem-mt.js" "$MT_BUILD_DIR/SolarSystem-mt.wasm" "$PROJECT_ROOT/web/public/"
    echo "Copied SolarSystem-mt.js and SolarSystem-mt.wasm to web/public/"
fi

# The WebGPU glue goes to public/ as well (imported by URL, wasmVariant.ts). Its .data adds
# resource/shaders-wgsl, so it is a package of its own, shared by its two threading variants.
rm -f "$PROJECT_ROOT"/web/public/SolarSystem-wgpu*.{js,wasm,data}
if [ "$BUILD_WEBGPU" = true ]; then
    WGPU_DIR="$PROJECT_ROOT/build-web-wgpu"
    cp "$WGPU_DIR/SolarSystem-wgpu.js" "$WGPU_DIR/SolarSystem-wgpu.wasm" "$WGPU_DIR/SolarSystem-wgpu.data" \
        "$PROJECT_ROOT/web/public/"
    echo "Copied SolarSystem-wgpu.{js,wasm,data} to web/public/"
    if [ "$BUILD_THREADS" = true ]; then
        WGPU_MT_DIR="$PROJECT_ROOT/build-web-wgpu-mt"
        if ! cmp -s "$WGPU_MT_DIR/SolarSystem-wgpu-mt.data" "$WGPU_DIR/SolarSystem-wgpu.data"; then
            echo "Error: SolarSystem-wgpu-mt.data differs from SolarSystem-wgpu.data; the variants must share one package."
            exit 1
        fi
        cp "$WGPU_MT_DIR/SolarSystem-wgpu-mt.js" "$WGPU_MT_DIR/SolarSystem-wgpu-mt.wasm" "$PROJECT_ROOT/web/public/"
        echo "Copied SolarSystem-wgpu-mt.{js,wasm} to web/public/"
    fi
fi

# What built the .wasm, for web/vite.buildInfo.ts to put in version.json (gitignored).
if [ "${SOLARSYSTEM_WERROR:-OFF}" = "ON" ]; then BUILD_WERROR=true; else BUILD_WERROR=false; fi
printf '{"emscripten":"%s","buildType":"%s","werror":%s}\n' "${EMCC_VERSION:-unknown}" "$BUILD_TYPE" "$BUILD_WERROR" \
    > "$PROJECT_ROOT/web/.wasm-toolchain.json"

echo ""
echo "Artifact sizes ($BUILD_TYPE):"
if [ -f "$PROJECT_ROOT/web/public/SolarSystem.wasm" ]; then
    wc -c "$PROJECT_ROOT/web/public/SolarSystem.wasm" "$PROJECT_ROOT/web/public/SolarSystem.data" \
        "$PROJECT_ROOT/web/src/SolarSystem.js" "$PROJECT_ROOT/web/public/SolarSystem-mt.wasm" \
        "$PROJECT_ROOT/web/public/SolarSystem-mt.js" "$PROJECT_ROOT"/web/public/SolarSystem-wgpu*.{wasm,js,data} \
        2>/dev/null || true
fi
# Release only: minified name -> original name, for reading Closure-renamed stacks.
if [ -f "SolarSystem.js.symbols" ]; then
    echo "Symbol map kept at $BUILD_DIR/SolarSystem.js.symbols (not deployed)"
fi
echo ""
echo "Build & Deployment Complete!"
