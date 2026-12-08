/// <reference types="vite/client" />

// Typed so a read is `string | undefined`, not the `any` of vite/client's index signature.
interface ImportMetaEnv {
    /** Where runtime assets (textures, manifests, music) are fetched from; default: same origin. */
    readonly VITE_ASSET_BASE?: string;
    /** Comma-separated KTX2 texture packs this deployment publishes, e.g. "bc3,astc,etc2". */
    readonly VITE_TEXTURE_PACKS?: string;
    /** "1" when this deployment publishes SolarSystem-wgpu.js (build-web.sh --webgpu): `?gpu=webgpu` may load it. */
    readonly VITE_WEBGPU_BUILD?: string;
    /** The commit this bundle was built from (vite.buildInfo.ts); `<sha>+dirty` when the tree had edits. */
    readonly VITE_BUILD_SHA?: string;
    /** ISO 8601 UTC time of that build. */
    readonly VITE_BUILD_TIME?: string;
    /** Folder under `<base>wasm/` holding this build's binaries (vite.wasmRelease.ts); '' or unset in dev. */
    readonly VITE_WASM_RELEASE?: string;
}
