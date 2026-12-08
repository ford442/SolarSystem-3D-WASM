import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { version as viteVersion, type Plugin } from 'vite';

// What `<base>version.json` says about a build. Built here (not in src/) because it reads git and the
// file system; the browser side is src/buildInfo.ts.

export interface VersionJson {
    /** Full commit, or `unknown` when the build had no git checkout and no BUILD_SHA. */
    sha: string;
    /** True when tracked files differed from `sha` at build time: such a build is not that commit. */
    dirty: boolean;
    /** ISO 8601 UTC; SOURCE_DATE_EPOCH makes it reproducible. */
    time: string;
    /** The Vite base this bundle was built for. */
    base: string;
    /** `<base>wasm/<wasmRelease>/` holds this build's .wasm/.data/threaded glue (vite.wasmRelease.ts); null without binaries. */
    wasmRelease: string | null;
    toolchain: {
        node: string;
        vite: string;
        /** From the build-web.sh run that produced the .wasm (web/.wasm-toolchain.json), else null. */
        wasm: { emscripten: string; buildType: string; werror: boolean } | null;
    };
}

const FULL_SHA = /^[0-9a-f]{40}$/;

function git(root: string, ...args: string[]): string | null {
    try {
        return execFileSync('git', args, { cwd: root, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
    } catch {
        return null;
    }
}

function readWasmToolchain(webDir: string): VersionJson['toolchain']['wasm'] {
    const file = resolve(webDir, '.wasm-toolchain.json');
    if (!existsSync(file)) {
        return null;
    }
    try {
        const parsed = JSON.parse(readFileSync(file, 'utf8')) as Record<string, unknown>;
        return {
            emscripten: String(parsed.emscripten),
            buildType: String(parsed.buildType),
            werror: parsed.werror === true,
        };
    } catch {
        return null;
    }
}

export function collectVersionJson(
    webDir: string,
    base: string,
    wasmRelease = '',
    env: NodeJS.ProcessEnv = process.env,
): VersionJson {
    // BUILD_SHA first: a `git archive` export or a container build has no .git to ask.
    const candidates = [env.BUILD_SHA?.trim(), git(webDir, 'rev-parse', 'HEAD'), env.GITHUB_SHA?.trim()];
    const sha = candidates.find((candidate) => candidate !== undefined && FULL_SHA.test(candidate)) ?? 'unknown';
    const status = git(webDir, 'status', '--porcelain', '--untracked-files=no');
    const epoch = env.SOURCE_DATE_EPOCH ? Number(env.SOURCE_DATE_EPOCH) * 1000 : Date.now();
    return {
        sha,
        dirty: status !== null && status !== '',
        time: new Date(epoch).toISOString(),
        base,
        wasmRelease: wasmRelease === '' ? null : wasmRelease,
        toolchain: { node: process.version, vite: viteVersion, wasm: readWasmToolchain(webDir) },
    };
}

/** Bakes the commit into the bundle (`import.meta.env.VITE_BUILD_*`) and emits version.json beside index.html. */
export function buildInfoPlugin(info: VersionJson): Plugin {
    return {
        name: 'solar-system-build-info',
        config() {
            return {
                define: {
                    'import.meta.env.VITE_BUILD_SHA': JSON.stringify(info.dirty ? `${info.sha}+dirty` : info.sha),
                    'import.meta.env.VITE_BUILD_TIME': JSON.stringify(info.time),
                },
            };
        },
        generateBundle() {
            this.emitFile({ type: 'asset', fileName: 'version.json', source: `${JSON.stringify(info, null, 2)}\n` });
        },
        configureServer(server) {
            server.middlewares.use(`${server.config.base}version.json`, (_req, res) => {
                res.setHeader('Content-Type', 'application/json');
                res.setHeader('Cache-Control', 'no-store');
                res.end(JSON.stringify(info));
            });
        },
    };
}
