import { defineConfig, type PlaywrightTestConfig } from '@playwright/test';

// The browser suite (web/e2e/), run against a PRODUCTION build (`npm run build`, then the preview server):
//
//  local   `npm run test:smoke`: two previews of the same dist, started here, each spec run twice
//            - `threaded`: COEP/COOP, so the page is cross-origin isolated and bootstrap.ts loads
//              SolarSystem-mt.wasm with the job pool on Web Workers;
//            - `single`: no isolation headers (SOLARSYSTEM_NO_ISOLATION=1), so the single-threaded
//              SolarSystem.wasm runs every job inline (SOLARSYSTEM_JOBS=0 on the web).
//          Both previews serve tests/fixtures/web-assets for the deploy-only core resources and answer
//          a missing file with a real 404 (vite.testFixtures.ts), so a missing asset fails a spec.
//          SMOKE_TEST_URL / SMOKE_TEST_URL_SINGLE point a project at a server you started yourself
//          (then no preview is started for it).
//  live    `SMOKE_LIVE_URL=https://host/solar-system-staging/ npm run test:smoke:live`: no local server at
//          all, one project against the deployed app. buildInfo.spec.ts asserts the page runs the
//          commit its own version.json names (and SMOKE_EXPECT_SHA, when given).
//
// Retries are off on purpose: a flaky spec is a bug, not a thing to run twice.
const liveURL = process.env.SMOKE_LIVE_URL;
const threadedURL = process.env.SMOKE_TEST_URL || 'http://127.0.0.1:4173/solar-system/';
const singleURL = process.env.SMOKE_TEST_URL_SINGLE || 'http://127.0.0.1:4174/solar-system/';

const previewEnv = { SOLARSYSTEM_TEST_FIXTURES: '1' };

const projects: PlaywrightTestConfig['projects'] = liveURL
    ? [{ name: 'live', use: { baseURL: liveURL }, metadata: { isolated: null } }]
    : [
          { name: 'threaded', use: { baseURL: threadedURL }, metadata: { isolated: true } },
          { name: 'single', use: { baseURL: singleURL }, metadata: { isolated: false } },
      ];

const webServer: PlaywrightTestConfig['webServer'] = liveURL
    ? undefined
    : [
          ...(process.env.SMOKE_TEST_URL
              ? []
              : [
                    {
                        command: 'npm run preview -- --host 127.0.0.1 --port 4173 --strictPort',
                        url: 'http://127.0.0.1:4173/solar-system/',
                        env: previewEnv,
                        reuseExistingServer: false,
                        timeout: 30_000,
                    },
                ]),
          ...(process.env.SMOKE_TEST_URL_SINGLE || process.env.SMOKE_TEST_URL
              ? []
              : [
                    {
                        command: 'npm run preview -- --host 127.0.0.1 --port 4174 --strictPort',
                        url: 'http://127.0.0.1:4174/solar-system/',
                        env: { ...previewEnv, SOLARSYSTEM_NO_ISOLATION: '1' },
                        reuseExistingServer: false,
                        timeout: 30_000,
                    },
                ]),
      ];

export default defineConfig({
    testDir: './e2e',
    timeout: 90_000,
    retries: 0,
    forbidOnly: !!process.env.CI,
    // One browser at a time: the projects share a software GPU, and frame timing is measured.
    workers: 1,
    reporter: process.env.CI ? [['list'], ['html', { open: 'never' }]] : 'list',
    use: {
        headless: true,
        launchOptions: {
            args: [
                '--no-sandbox',
                '--disable-setuid-sandbox',
                '--disable-background-timer-throttling',
                '--disable-renderer-backgrounding',
                '--enable-webgl',
                '--ignore-gpu-blocklist',
                '--use-gl=angle',
                '--use-angle=swiftshader',
                '--enable-unsafe-swiftshader',
            ],
        },
    },
    projects,
    webServer,
});
