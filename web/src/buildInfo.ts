/**
 * Which build is this? vite.config.ts bakes the commit and build time in (`VITE_BUILD_SHA`,
 * `VITE_BUILD_TIME`) and emits the same facts as `<base>version.json`, so a deployed page can be
 * matched to a commit from the URL alone (docs/RELEASE.md). bootstrap.ts logs `formatBuildLine` once
 * at start-up.
 */

export interface BuildInfo {
    /** Full 40-hex commit, `unknown` when the build had neither git nor `BUILD_SHA`, `dev` under `npm run dev`. */
    readonly sha: string;
    /** ISO 8601 UTC build time; empty for the dev server. */
    readonly time: string;
    /** The Vite base the bundle was built for (`import.meta.env.BASE_URL`). */
    readonly base: string;
}

interface BuildEnv {
    readonly VITE_BUILD_SHA?: string;
    readonly VITE_BUILD_TIME?: string;
    readonly BASE_URL: string;
}

export function readBuildInfo(env: BuildEnv): BuildInfo {
    return {
        sha: env.VITE_BUILD_SHA?.trim() || 'dev',
        time: env.VITE_BUILD_TIME?.trim() ?? '',
        base: env.BASE_URL,
    };
}

/** `[Build] <sha> built <time> base=<base>`: the line a console capture greps for. */
export function formatBuildLine(info: BuildInfo): string {
    const built = info.time === '' ? '' : ` built ${info.time}`;
    return `[Build] ${info.sha}${built} base=${info.base}`;
}
