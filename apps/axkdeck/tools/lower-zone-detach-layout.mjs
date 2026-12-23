import assert from 'node:assert/strict';
import { mkdir, writeFile } from 'node:fs/promises';
import { createServer as createSocketServer } from 'node:net';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { createServer } from 'vite';

const { chromium } = await import(
    process.env.PLAYWRIGHT_MODULE ? pathToFileURL(process.env.PLAYWRIGHT_MODULE).href : 'playwright'
);
const output = resolve(process.argv[2] ?? '../../../build/logs/lower-zone-detach/00001');
await mkdir(output, { recursive: true });

const port = await new Promise((resolvePort, reject) => {
    const socket = createSocketServer();
    socket.once('error', reject);
    socket.listen(0, '127.0.0.1', () => {
        const chosen = socket.address().port;
        socket.close((error) => (error ? reject(error) : resolvePort(chosen)));
    });
});

const server = await createServer({ server: { host: '127.0.0.1', port, strictPort: true } });
let browser;
const results = [];

try {
    await server.listen();
    browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH, headless: true });

    for (const [width, height, zoom] of [
        [1280, 760, 1],
        [1440, 900, 1.25],
    ]) {
        const context = await browser.newContext({ viewport: { width, height } });
        const page = await context.newPage();
        page.setDefaultTimeout(12000);
        const errors = [];
        page.on('pageerror', (error) => errors.push(`main: ${error.message}`));

        const channel = `axkdeck-detach-test-${width}-${zoom}`;
        await page.goto(
            `http://127.0.0.1:${port}/tools/layout-fixtures/lower-zone-detach.html?channel=${encodeURIComponent(channel)}`,
        );
        if (zoom !== 1) {
            await page.evaluate((value) => {
                document.documentElement.style.zoom = String(value);
            }, zoom);
        }

        // Wait for docked editor with Option B detach button.
        const detachBtn = page.getByRole('button', { name: 'Detach editor to window', exact: true });
        await detachBtn.waitFor();

        // 1. Verify flush 1px lower-zone splitter seam (Item 2), hover 3px bar, and Option B detach button (Item 3).
        const dockedMetrics = await page.evaluate(() => {
            const splitter = document.querySelector('[role="separator"][aria-label="Resize editor panel"]');
            const upper = splitter?.previousElementSibling;
            const tabBar = document.querySelector('.main-stage .tab-bar');
            const save = [...document.querySelectorAll('.main-stage button')].find(
                (btn) => btn.textContent?.trim() === 'Save',
            );
            const detach = document.querySelector('button[aria-label="Detach editor to window"]');
            const divider = document.querySelector('.actions-divider');
            const audition = document.querySelector('.main-stage button[aria-label="Play draft"]');
            if (!splitter || !upper || !tabBar || !save || !detach || !divider || !audition) return null;
            const sRect = splitter.getBoundingClientRect();
            const uRect = upper.getBoundingClientRect();
            const tRect = tabBar.getBoundingClientRect();
            const saveRect = save.getBoundingClientRect();
            const divRect = divider.getBoundingClientRect();
            const detachRect = detach.getBoundingClientRect();
            const seamLineHeight = parseFloat(getComputedStyle(splitter, '::before').height);
            return {
                hitZoneHeight: sRect.height,
                seamLineHeight,
                layoutGap: tRect.top - uRect.bottom,
                detachRightInset: tRect.right - detachRect.right,
                saveRight: saveRect.right,
                dividerLeft: divRect.left,
                detachLeft: detachRect.left,
                auditionBottom: audition?.getBoundingClientRect().bottom ?? 0,
                viewportHeight: window.innerHeight,
            };
        });
        assert(dockedMetrics, 'Expected docked splitter, upper pane, tab bar, Save, divider, and Detach button');
        assert(Math.abs(dockedMetrics.hitZoneHeight / zoom - 7) <= 1, `Expected 7px centered hit-zone, got ${dockedMetrics.hitZoneHeight}px at zoom=${zoom}`);
        assert(Math.abs(dockedMetrics.seamLineHeight - 1) <= 0.25, `Expected 1px visual seam line, got ${dockedMetrics.seamLineHeight}px`);
        assert(Math.abs(dockedMetrics.layoutGap / zoom - 1) <= 1, `Expected flush 1px track between upper pane and lower TabBar, got ${dockedMetrics.layoutGap}px at zoom=${zoom}`);
        assert(Math.abs(dockedMetrics.detachRightInset / zoom - 8) <= 1.25, `Expected Detach at right: 8px, got ${dockedMetrics.detachRightInset / zoom}px`);
        assert(dockedMetrics.dividerLeft >= dockedMetrics.saveRight - 0.5, 'Divider must sit to the right of Save');
        assert(dockedMetrics.detachLeft >= dockedMetrics.dividerLeft, 'Detach icon must sit to the right of the divider');
        assert(dockedMetrics.auditionBottom <= dockedMetrics.viewportHeight + 1, 'Audition bar must not clip off viewport under zoom');

        // Verify splitter expands to 3px accent bar on hover.
        const splitterLocator = page.getByRole('separator', { name: 'Resize editor panel', exact: true });
        await splitterLocator.hover();
        const hoverHeight = await splitterLocator.evaluate((node) => parseFloat(getComputedStyle(node, '::before').height));
        assert(Math.abs(hoverHeight - 3) <= 0.25, `Expected 3px splitter hover bar, got ${hoverHeight}px`);
        await page.mouse.move(10, 10);
        await page.screenshot({ path: resolve(output, `docked-${width}-${zoom}.png`) });

        // 2. Click Detach -> verify popup window opens with 28px context strip & collapsed main lower pane.
        const [popup] = await Promise.all([context.waitForEvent('page'), detachBtn.click()]);
        popup.setDefaultTimeout(12000);
        popup.on('pageerror', (error) => errors.push(`popup: ${error.message}`));
        await popup.setViewportSize({ width: 920, height: 540 });
        await popup.getByRole('button', { name: 'Reattach editor to main window', exact: true }).waitFor();
        await popup.getByRole('tab', { name: 'Map/Out', exact: true }).waitFor();
        if (zoom !== 1) {
            await popup.evaluate((value) => {
                document.documentElement.style.zoom = String(value);
            }, zoom);
        }

        // Main window must collapse lower zone and show detached indicator dot on Editor panel toggle.
        const mainDetachedState = await page.evaluate(() => ({
            lowerClosed: Boolean(document.querySelector('.main-stage.lower-panel-closed')),
            hasDetachInMain: Boolean(document.querySelector('button[aria-label="Detach editor to window"]')),
            hasDetachedDot: Boolean(document.querySelector('.detached-dot')),
            editorTogglePressed: document
                .querySelector('button[aria-label="Editor panel (detached)"]')
                ?.getAttribute('aria-pressed'),
        }));
        assert.equal(mainDetachedState.lowerClosed, true, 'Main lower pane must collapse while detached');
        assert.equal(mainDetachedState.hasDetachInMain, false, 'Docked lower editor must unmount while detached');
        assert.equal(mainDetachedState.hasDetachedDot, true, 'Header Editor toggle must show detached indicator dot');
        assert.equal(mainDetachedState.editorTogglePressed, 'true', 'Header Editor toggle stays active while detached');

        // Detached window must have 28px context strip with distinct darker bg, Reattach button, and NO nested Detach button.
        const detachedMetrics = await popup.evaluate(() => {
            const strip = document.querySelector('.context-strip');
            const tabBar = document.querySelector('.detached-body .tab-bar');
            const title = document.querySelector('.context-name')?.textContent?.trim();
            const detachInPopup = document.querySelector('button[aria-label="Detach editor to window"]');
            const reattach = document.querySelector('button[aria-label="Reattach editor to main window"]');
            return {
                stripHeight: strip?.getBoundingClientRect().height ?? 0,
                stripBg: strip ? getComputedStyle(strip).backgroundColor : '',
                tabBarBg: tabBar ? getComputedStyle(tabBar).backgroundColor : '',
                title,
                hasDetachInPopup: Boolean(detachInPopup),
                hasReattach: Boolean(reattach),
            };
        });
        assert(Math.abs(detachedMetrics.stripHeight / zoom - 28) <= 2, `Expected 28px context strip, got ${detachedMetrics.stripHeight}px`);
        assert.notEqual(detachedMetrics.stripBg, detachedMetrics.tabBarBg, 'Context strip background must contrast from TabBar');
        assert.equal(detachedMetrics.title, 'Sample A');
        assert.equal(detachedMetrics.hasDetachInPopup, false, 'Detached window must not render a nested Detach icon');
        assert.equal(detachedMetrics.hasReattach, true);
        await page.screenshot({ path: resolve(output, `main-collapsed-${width}-${zoom}.png`) });
        await popup.screenshot({ path: resolve(output, `detached-editor-${width}-${zoom}.png`) });

        // Narrow 460x340 check at 1x zoom.
        if (zoom === 1) {
            await popup.setViewportSize({ width: 460, height: 340 });
            const overflow = await popup.evaluate(() => document.documentElement.scrollWidth > window.innerWidth + 1);
            assert.equal(overflow, false, 'Detached editor must not overflow horizontally at 460x340');
            await popup.screenshot({ path: resolve(output, 'detached-narrow-460.png') });
            await popup.setViewportSize({ width: 920, height: 540 });
        }

        // 3. Edit parameter in detached window -> verify dirty dot (with role="img") & live sync.
        await popup.getByRole('tab', { name: 'Map/Out', exact: true }).click();
        const levelInput = popup.getByRole('spinbutton', { name: 'Level', exact: true });
        await levelInput.waitFor();
        await levelInput.fill('84');
        await levelInput.press('Enter');
        await popup.getByRole('img', { name: 'Unsaved changes', exact: true }).waitFor();
        await popup.screenshot({ path: resolve(output, `detached-dirty-${width}-${zoom}.png`) });

        // 4. Switch main workspace to Files mode -> verify DS-06 paused state (no stale volume, single Reattach).
        await page.getByRole('button', { name: 'Files', exact: true }).click();
        await popup.getByText('Files mode active').waitFor();
        const pausedCheck = await popup.evaluate(() => ({
            trail: document.querySelector('.context-trail')?.textContent?.trim() ?? '',
            reattachButtons: document.querySelectorAll('button').length,
        }));
        assert(!pausedCheck.trail.includes('Factory Vol 1'), `Paused Files strip must omit stale Device volume, got: ${pausedCheck.trail}`);
        assert.equal(pausedCheck.reattachButtons, 1, 'Paused view should show a single Reattach button in the context strip');
        await popup.screenshot({ path: resolve(output, `detached-paused-files-${width}-${zoom}.png`) });
        await page.getByRole('button', { name: 'Device', exact: true }).click();
        await popup.getByRole('tab', { name: 'Map/Out', exact: true }).waitFor();

        // 5. Close detached window -> lossless reattach into main window preserving unsaved edit (Level = 84)!
        await popup.close();
        await page.getByRole('button', { name: 'Detach editor to window', exact: true }).waitFor();
        await page.getByRole('tab', { name: 'Map/Out', exact: true }).click();
        const restoredLevel = page.getByRole('spinbutton', { name: 'Level', exact: true });
        await restoredLevel.waitFor();
        assert.equal(await restoredLevel.inputValue(), '84', 'Closing detached window must preserve unsaved edit in main window');
        const mainReattachedState = await page.evaluate(() => ({
            hasDetachedDot: Boolean(document.querySelector('.detached-dot')),
            saveEnabled: ![...document.querySelectorAll('.main-stage button')].find(
                (btn) => btn.textContent?.trim() === 'Save',
            )?.disabled,
        }));
        assert.equal(mainReattachedState.hasDetachedDot, false, 'Detached dot must clear on reattach');
        assert.equal(mainReattachedState.saveEnabled, true, 'Save button must remain enabled for preserved unsaved draft');

        assert.deepEqual(errors, []);
        results.push({ width, zoom, dockedMetrics, detachedMetrics, passed: true });
        await context.close();
        console.log(`PASS lower-zone-detach ${width}x${height} zoom=${zoom}`);
    }

    // 6. Verify empty <ObjectEditor> Detach button stays pinned at exact right: 8px (Design B-4) & forced-colors.
    {
        const context = await browser.newContext({ viewport: { width: 1280, height: 760 } });
        const page = await context.newPage();
        page.setDefaultTimeout(12000);
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/lower-zone-detach.html?empty=1&channel=empty-check`);
        const detachBtn = page.getByRole('button', { name: 'Detach editor to window', exact: true });
        await detachBtn.waitFor();
        const emptyMetrics = await page.evaluate(() => {
            const tabBar = document.querySelector('.main-stage .tab-bar');
            const detach = document.querySelector('button[aria-label="Detach editor to window"]');
            if (!tabBar || !detach) return null;
            return {
                rightInset: tabBar.getBoundingClientRect().right - detach.getBoundingClientRect().right,
                statusText: tabBar.querySelector('.empty-header-status')?.textContent?.trim() ?? '',
            };
        });
        assert(emptyMetrics, 'Expected empty editor TabBar and Detach button');
        assert(Math.abs(emptyMetrics.rightInset - 8) <= 1, `Empty ObjectEditor Detach must stay at right: 8px, got ${emptyMetrics.rightInset}px`);
        assert.equal(emptyMetrics.statusText, 'No editable object selected');
        await page.emulateMedia({ forcedColors: 'active' });
        await page.screenshot({ path: resolve(output, 'empty-forced-colors-1280.png') });
        results.push({ case: 'empty-right-8px-and-forced-colors', emptyMetrics, passed: true });
        await context.close();
        console.log('PASS lower-zone-detach empty-right-8px + forced-colors');
    }

    await writeFile(resolve(output, 'results.json'), `${JSON.stringify(results, null, 2)}\n`);
} finally {
    await browser?.close();
    await server.close();
}
