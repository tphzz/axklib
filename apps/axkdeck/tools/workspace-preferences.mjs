import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const { chromium } = await import(pathToFileURL(process.env.PLAYWRIGHT_MODULE).href);
const [base, outputArg] = process.argv.slice(2);
const output = resolve(outputArg);
await mkdir(output, { recursive: true });
const checks = await readFile(new URL('./workspace-preferences-checks.js', import.meta.url), 'utf8');
const browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH, headless: true });
const results = [];

async function waitButtonSettled(page, name) {
    await page.waitForFunction(
        (label) => {
            const buttons = [...document.querySelectorAll('[role="dialog"] button')];
            const btn = buttons.find((node) => (node.getAttribute('aria-label') || node.textContent).trim() === label);
            return Boolean(btn && !btn.disabled && getComputedStyle(btn).opacity === '1');
        },
        name,
    );
}

try {
    for (const [width, height, zoom] of [
        [800, 600, 1],
        [1280, 720, 1],
        [1440, 900, 1.25],
        [1440, 900, 1.5],
        [1600, 1000, 1],
    ]) {
        const page = await browser.newPage({ viewport: { width, height } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        let result;
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html`);
            await page.getByRole('button', { name: 'Settings', exact: true }).waitFor();
            if (zoom !== 1) await page.evaluate((value) => { document.documentElement.style.zoom = String(value); }, zoom);
            await page.addScriptTag({ content: checks });
            result = await page.evaluate(() => window.runWorkspacePreferencesChecks());
            assert.deepEqual(result.failures, []);
            assert.deepEqual(errors, []);
            await page.keyboard.press('Escape');
            await page.getByRole('dialog').waitFor({ state: 'detached' });
            await page.getByRole('button', { name: 'Settings', exact: true }).press('Enter');
            await page.getByRole('dialog', { name: 'Settings' }).waitFor();
            await waitButtonSettled(page, 'Save');
            await page.screenshot({ path: resolve(output, `workspace-settings-general-${width}-${zoom}.png`) });
            await page.getByRole('tab', { name: 'Server', exact: true }).click();
            await page.getByLabel('Server URL').waitFor();
            await waitButtonSettled(page, 'Restart local server');
            await page.screenshot({ path: resolve(output, `workspace-settings-server-${width}-${zoom}.png`) });
            await page.getByRole('tab', { name: 'General', exact: true }).click();
            // Exercise keyboard :focus-visible on Settings tab (Item 5 flush 0px inset focus ring).
            await page.getByRole('button', { name: 'Close', exact: true }).focus();
            await page.keyboard.press('Tab');
            const tabFocus = await page.evaluate(() => {
                const tab = document.activeElement;
                const header = document.querySelector('[role="dialog"] .dialog-header');
                if (!tab || tab.getAttribute('role') !== 'tab' || !header) return null;
                const style = getComputedStyle(tab);
                return {
                    focused: tab.textContent?.trim(),
                    topDelta: Math.abs(tab.getBoundingClientRect().top - header.getBoundingClientRect().bottom),
                    boxShadow: style.boxShadow,
                    outlineOffset: style.outlineOffset,
                };
            });
            assert(tabFocus && tabFocus.focused === 'General', `Expected keyboard Tab to focus General tab, got ${JSON.stringify(tabFocus)}`);
            assert(tabFocus.topDelta < 1, `Focused tab must sit flush below header divider (delta=${tabFocus.topDelta}px)`);
            assert(tabFocus.boxShadow.includes('inset'), `Focused tab must use flush 0px inset focus ring, got ${tabFocus.boxShadow}`);
            await page.screenshot({ path: resolve(output, `workspace-settings-tab-focus-${width}-${zoom}.png`) });
            console.log(`PASS ${width}x${height} zoom=${zoom}`);
        } catch (error) {
            result = { ...result, failures: [...(result?.failures ?? []), error.message] };
            process.exitCode = 1;
            console.error(`FAIL ${width}x${height} zoom=${zoom}: ${error.message}`);
        } finally {
            results.push({ width, height, zoom, ...result, errors });
            await page.screenshot({ path: resolve(output, `workspace-preferences-${width}-${zoom}.png`) });
            await page.close();
        }
    }

    // Remote server mode
    {
        const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=server&serverMode=remote`);
            await page.getByRole('dialog', { name: 'Settings' }).waitFor();
            await waitButtonSettled(page, 'Use local server');
            const state = await page.evaluate(() => ({
                pill: document.querySelector('.settings-mode-pill')?.textContent?.trim(),
                dot: Boolean(document.querySelector('.settings-mode-dot')),
                url: document.querySelector('input[aria-label="Server URL"]')?.value,
                token: document.querySelector('input[aria-label="Access token"]')?.value,
                placeholder: document.querySelector('input[aria-label="Access token"]')?.placeholder,
            }));
            assert.equal(state.pill, 'Remote server');
            assert.equal(state.dot, false);
            assert.equal(state.url, 'https://sampler.example.net');
            assert.equal(state.token, '');
            assert.equal(state.placeholder, 'Stored in system credential manager');
            assert.deepEqual(errors, []);
            await page.screenshot({ path: resolve(output, 'workspace-settings-server-remote-1280-1.png') });
            results.push({ case: 'server-remote', failures: [], errors, state });
            console.log('PASS server-remote 1280x720');
        } catch (error) {
            results.push({ case: 'server-remote', failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL server-remote: ${error.message}`);
        } finally {
            await page.close();
        }
    }

    // Load error + one-shot guard + Unavailable pill + Retry recovery
    {
        const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=server&serverMode=load-error`);
            await page.getByRole('alert').waitFor();
            await waitButtonSettled(page, 'Retry');
            await page.waitForTimeout(80);
            const failedState = await page.evaluate(() => ({
                loadCount: document.querySelector('output[aria-label="Server load count"]')?.textContent?.trim(),
                pill: document.querySelector('.settings-mode-pill')?.textContent?.trim(),
                dot: Boolean(document.querySelector('.settings-mode-dot')),
                alert: document.querySelector('[role="alert"]')?.textContent?.trim(),
            }));
            assert.equal(failedState.loadCount, '1');
            assert.equal(failedState.pill, 'Unavailable');
            assert.equal(failedState.dot, false);
            assert.match(failedState.alert, /Unable to read server configuration/);
            await page.screenshot({ path: resolve(output, 'workspace-settings-server-load-error-1280-1.png') });

            await page.getByRole('button', { name: 'Retry', exact: true }).click();
            await waitButtonSettled(page, 'Restart local server');
            const recoveredState = await page.evaluate(() => ({
                loadCount: document.querySelector('output[aria-label="Server load count"]')?.textContent?.trim(),
                pill: document.querySelector('.settings-mode-pill')?.textContent?.trim(),
                dot: Boolean(document.querySelector('.settings-mode-dot')),
                focusInsideDialog: Boolean(document.querySelector('[role="dialog"]')?.contains(document.activeElement)),
            }));
            assert.equal(recoveredState.loadCount, '2');
            assert.equal(recoveredState.pill, 'Local server');
            assert.equal(recoveredState.dot, true);
            assert.equal(recoveredState.focusInsideDialog, true);
            assert.deepEqual(errors, []);
            results.push({ case: 'server-load-error', failures: [], errors, failedState, recoveredState });
            console.log('PASS server-load-error 1280x720');
        } catch (error) {
            results.push({ case: 'server-load-error', failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL server-load-error: ${error.message}`);
        } finally {
            await page.close();
        }
    }

    // Submit error + focus restoration + Escape still works
    {
        const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=server&serverMode=submit-error`);
            await waitButtonSettled(page, 'Restart local server');
            const topBeforeError = await page.evaluate(() => document.querySelector('[role="dialog"]').getBoundingClientRect().top);
            await page.getByLabel('Server URL').fill('https://sampler.example.net');
            await page.getByLabel('Access token').fill('0123456789abcdef0123456789abcdef');
            await page.getByRole('button', { name: 'Connect', exact: true }).click();
            await page.getByRole('alert').waitFor();
            await waitButtonSettled(page, 'Connect');
            const submitState = await page.evaluate(() => ({
                alert: document.querySelector('[role="alert"]')?.textContent?.trim(),
                hasRetry: Boolean(document.querySelector('.settings-retry')),
                focusInsideDialog: Boolean(document.querySelector('[role="dialog"]')?.contains(document.activeElement)),
                topAfterError: document.querySelector('[role="dialog"]').getBoundingClientRect().top,
            }));
            assert.match(submitState.alert, /connection refused/);
            assert.equal(submitState.hasRetry, false);
            assert.equal(submitState.focusInsideDialog, true);
            assert.ok(
                Math.abs(submitState.topAfterError - topBeforeError) < 1,
                `Settings top edge jumped on error banner: before=${topBeforeError}, after=${submitState.topAfterError}`,
            );
            await page.screenshot({ path: resolve(output, 'workspace-settings-server-submit-error-1280-1.png') });
            await page.keyboard.press('Escape');
            await page.getByRole('dialog').waitFor({ state: 'detached' });
            assert.deepEqual(errors, []);
            results.push({ case: 'server-submit-error', failures: [], errors, submitState });
            console.log('PASS server-submit-error 1280x720');
        } catch (error) {
            results.push({ case: 'server-submit-error', failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL server-submit-error: ${error.message}`);
        } finally {
            await page.close();
        }
    }

    // Busy lock (1280x720 @ 1) + tight height scroll containment (800x480 @ 1.5, logical 533x320)
    for (const [width, height, zoom, name] of [
        [1280, 720, 1, 'server-busy-1280-1'],
        [800, 480, 1.5, 'server-busy-tight-800-1.5'],
    ]) {
        const page = await browser.newPage({ viewport: { width, height } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=server&serverMode=busy`);
            if (zoom !== 1) await page.evaluate((value) => { document.documentElement.style.zoom = String(value); }, zoom);
            await waitButtonSettled(page, 'Restart local server');
            await page.getByLabel('Access token').fill('0123456789abcdef0123456789abcdef');
            await page.getByRole('button', { name: 'Connect', exact: true }).click();
            await page.getByText(/Connecting to remote server/).waitFor();
            await page.waitForTimeout(180);
            const busyState = await page.evaluate(() => {
                const shell = document.querySelector('[role="dialog"]');
                const header = shell.querySelector('.dialog-header').getBoundingClientRect();
                const footer = shell.querySelector('.dialog-footer').getBoundingClientRect();
                const body = shell.querySelector('.settings-server-content');
                const viewportH = window.innerHeight;
                const disabled = [...shell.querySelectorAll('button')].every((btn) => btn.disabled);
                body.scrollTop = 40;
                const scrolledTop = body.scrollTop;
                body.scrollTop = 0;
                return {
                    disabled,
                    headerTop: header.top,
                    footerBottom: footer.bottom,
                    viewportH,
                    shellBottom: shell.getBoundingClientRect().bottom,
                    bodyScrollHeight: body.scrollHeight,
                    bodyClientHeight: body.clientHeight,
                    scrolledTop,
                };
            });
            assert.equal(busyState.disabled, true);
            assert.ok(busyState.headerTop >= 0, `Header clipped: ${JSON.stringify(busyState)}`);
            assert.ok(busyState.footerBottom <= busyState.viewportH + 1, `Footer clipped: ${JSON.stringify(busyState)}`);
            if (zoom === 1.5) {
                assert.ok(
                    busyState.bodyScrollHeight > busyState.bodyClientHeight && busyState.scrolledTop > 0,
                    `Expected scrollable server body at 800x480@1.5: ${JSON.stringify(busyState)}`,
                );
            }
            await page.keyboard.press('Escape');
            assert.equal(await page.getByRole('dialog').count(), 1);
            assert.deepEqual(errors, []);
            await page.screenshot({ path: resolve(output, `workspace-settings-${name}.png`) });
            results.push({ case: name, failures: [], errors, busyState });
            console.log(`PASS ${name}`);
        } catch (error) {
            results.push({ case: name, failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL ${name}: ${error.message}`);
        } finally {
            await page.close();
        }
    }

    // General preferences load error state
    {
        const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=general&prefsError=1`);
            await page.getByRole('dialog', { name: 'Settings' }).waitFor();
            await page.getByText(/Could not read local A-Series preferences file/).waitFor();
            await page.waitForTimeout(180);
            const prefsErrorState = await page.evaluate(() => ({
                saveDisabled: [...document.querySelectorAll('[role="dialog"] button')].find((b) => b.textContent.trim() === 'Save')?.disabled,
                serverTabDisabled: document.querySelector('[role="tab"][data-tab="server"]')?.disabled,
            }));
            assert.equal(prefsErrorState.saveDisabled, true);
            assert.equal(prefsErrorState.serverTabDisabled, false);
            assert.deepEqual(errors, []);
            await page.screenshot({ path: resolve(output, 'workspace-settings-general-error-1280-1.png') });
            results.push({ case: 'general-prefs-error', failures: [], errors, prefsErrorState });
            console.log('PASS general-prefs-error 1280x720');
        } catch (error) {
            results.push({ case: 'general-prefs-error', failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL general-prefs-error: ${error.message}`);
        } finally {
            await page.close();
        }
    }

    // Forced-colors accessibility pass (General + Server)
    {
        const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        try {
            await page.emulateMedia({ forcedColors: 'active' });
            await page.goto(`${base}/tools/layout-fixtures/workspace-preferences.html?tab=general`);
            await page.getByRole('dialog', { name: 'Settings' }).waitFor();
            await waitButtonSettled(page, 'Save');
            const generalForced = await page.evaluate(() => {
                const activeTab = document.querySelector('[role="tab"][aria-selected="true"]');
                const after = getComputedStyle(activeTab, '::after');
                const pressed = document.querySelector('.dialog-segmented-control button[aria-pressed="true"]');
                return {
                    tabAfterAdjust: after.forcedColorAdjust,
                    tabAfterBg: after.backgroundColor,
                    segmentedAdjust: getComputedStyle(pressed).forcedColorAdjust,
                };
            });
            assert.equal(generalForced.tabAfterAdjust, 'none');
            assert.notEqual(generalForced.tabAfterBg, 'rgba(0, 0, 0, 0)');
            assert.equal(generalForced.segmentedAdjust, 'none');
            await page.screenshot({ path: resolve(output, 'workspace-settings-forced-colors-general-1280-1.png') });

            await page.getByRole('tab', { name: 'Server', exact: true }).click();
            await waitButtonSettled(page, 'Restart local server');
            const serverForced = await page.evaluate(() => {
                const activeTab = document.querySelector('[role="tab"][aria-selected="true"]');
                const after = getComputedStyle(activeTab, '::after');
                const dot = document.querySelector('.settings-mode-dot');
                return {
                    tabAfterAdjust: after.forcedColorAdjust,
                    dotAdjust: getComputedStyle(dot).forcedColorAdjust,
                    dotBg: getComputedStyle(dot).backgroundColor,
                };
            });
            assert.equal(serverForced.tabAfterAdjust, 'none');
            assert.equal(serverForced.dotAdjust, 'none');
            assert.notEqual(serverForced.dotBg, 'rgba(0, 0, 0, 0)');
            assert.deepEqual(errors, []);
            await page.screenshot({ path: resolve(output, 'workspace-settings-forced-colors-server-1280-1.png') });
            results.push({ case: 'forced-colors', failures: [], errors, generalForced, serverForced });
            console.log('PASS forced-colors 1280x720');
        } catch (error) {
            results.push({ case: 'forced-colors', failures: [error.message], errors });
            process.exitCode = 1;
            console.error(`FAIL forced-colors: ${error.message}`);
        } finally {
            await page.close();
        }
    }
} finally {
    await browser.close();
    await writeFile(resolve(output, 'results.json'), JSON.stringify(results, null, 2) + '\n');
}
