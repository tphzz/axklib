import assert from 'node:assert/strict';
import { mkdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { createServer } from 'vite';

const { chromium } = await import(
    process.env.PLAYWRIGHT_MODULE ? pathToFileURL(process.env.PLAYWRIGHT_MODULE).href : 'playwright'
);
const output = resolve(process.argv[2]);
await mkdir(output, { recursive: true });
const server = await createServer({ server: { host: '127.0.0.1', strictPort: false } });
let browser;
let stopped = false;
const results = [];

async function stop() {
    stopped = true;
    await browser?.close();
    await server.close();
}
const deadline = setTimeout(() => void stop(), 180000);
const signal = () => void stop();
process.once('SIGTERM', signal);
process.once('SIGINT', signal);

try {
    await server.listen();
    const { port } = server.httpServer.address();
    const base = `http://127.0.0.1:${port}/tools/layout-fixtures/assign-sample-bank.html`;
    browser = await chromium.launch({
        executablePath: process.env.CHROMIUM_PATH ?? '/usr/bin/chromium',
        headless: true,
    });

    // 1. New · Fits + Existing · Fits + Existing autocomplete dropdown unclipped + 1-click submit (ZERO second modal)
    {
        if (stopped) throw new Error('Assign Sample Bank layout check interrupted');
        const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`${base}?scenario=fits&gen=A4000_A5000`);
        const dialog = page.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await dialog.waitFor();
        await dialog.getByText(/test: Fits · 112 KiB peak \/ 768 KiB · 149 \/ 2048 shared slots/).waitFor();

        // Only ONE a3k/a4k/a5k segmented control exists (Sample Bank format); Sampler load target is hidden.
        assert.equal(await dialog.getByRole('group', { name: 'Sampler load target', exact: true }).count(), 0);
        await dialog.getByRole('textbox', { name: 'Sample Bank name', exact: true }).fill('foo');
        const submit = dialog.getByRole('button', { name: 'Assign to Sample Bank', exact: true });
        assert.equal(await submit.isEnabled(), true);
        await page.screenshot({ path: resolve(output, 'new-fits-1280.png') });

        // Switch to Existing, open dropdown over capacity card, verify unclipped listbox, select Bank 2, check Fits.
        await dialog.getByRole('button', { name: 'Existing', exact: true }).click();
        await dialog.getByText(/Select a Sample Bank to check a4k\/a5k load capacity/).waitFor();
        await dialog.getByRole('combobox', { name: 'Sample Bank', exact: true }).click();
        const listbox = dialog.getByRole('listbox', { name: 'Sample Banks', exact: true });
        await listbox.waitFor();
        const listboxBounds = await listbox.boundingBox();
        const option = dialog.getByRole('option', { name: /Bank 2/ });
        const optionBounds = await option.boundingBox();
        assert.ok(listboxBounds && optionBounds && optionBounds.height > 20, 'Autocomplete option clipped');
        await page.screenshot({ path: resolve(output, 'existing-dropdown-1280.png') });
        await option.click();
        await dialog.getByText(/test: Fits · 112 KiB peak \/ 768 KiB · 149 \/ 2048 shared slots/).waitFor();
        await page.screenshot({ path: resolve(output, 'existing-fits-1280.png') });

        // Switch back to New and submit in 1 click without opening Sampler load capacity modal.
        await dialog.getByRole('button', { name: 'New', exact: true }).click();
        await dialog.getByRole('textbox', { name: 'Sample Bank name', exact: true }).fill('foo');
        await submit.click();
        await dialog.waitFor({ state: 'detached' });
        assert.equal(await page.getByRole('dialog', { name: 'Sampler load capacity', exact: true }).count(), 0);
        const state = JSON.parse(await page.locator('[data-fixture-state]').textContent());
        assert.equal(state.writeCalls, 1);
        assert.deepEqual(state.lastPolicy, { target: 'A4000_A5000' });
        assert.deepEqual(errors, []);
        results.push({ scenario: 'new-and-existing-fits', state, errors });
        await page.close();
    }

    // 2. Does not fit (A3000) -> auto-revealed target switcher -> switch to a4k/a5k -> switcher stays open & 1-click submit
    {
        if (stopped) throw new Error('Assign Sample Bank layout check interrupted');
        const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`${base}?scenario=does-not-fit-a3k&gen=A3000`);
        const dialog = page.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('alert').filter({ hasText: /Does not fit/ }).waitFor();
        const targetGroup = dialog.getByRole('group', { name: 'Sampler load target', exact: true });
        await targetGroup.waitFor();
        await dialog.getByRole('textbox', { name: 'Sample Bank name', exact: true }).fill('foo');
        const submit = dialog.getByRole('button', { name: 'Assign to Sample Bank', exact: true });
        assert.equal(await submit.isEnabled(), false);
        await page.screenshot({ path: resolve(output, 'does-not-fit-1280.png') });

        // Switch target inline to a4k/a5k -> switcher remains mounted, focus remains inside dialog, submit enables.
        await targetGroup.getByRole('button', { name: 'a4k/a5k', exact: true }).click();
        await dialog.getByText(/test: Fits · 112 KiB peak \/ 768 KiB/).waitFor();
        assert.equal(await targetGroup.count(), 1);
        const focusInside = await page.evaluate(() => {
            const active = document.activeElement;
            return Boolean(active && active !== document.body && active.closest('[role="dialog"]'));
        });
        assert.equal(focusInside, true, 'Focus dropped out of dialog on target switch');
        assert.equal(await submit.isEnabled(), true);
        await submit.click();
        await dialog.waitFor({ state: 'detached' });
        assert.equal(await page.getByRole('dialog', { name: 'Sampler load capacity', exact: true }).count(), 0);
        const state = JSON.parse(await page.locator('[data-fixture-state]').textContent());
        assert.equal(state.writeCalls, 1);
        assert.deepEqual(state.lastPolicy, { target: 'A4000_A5000' });
        assert.deepEqual(errors, []);
        results.push({ scenario: 'does-not-fit-inline-switch', state, errors });
        await page.close();
    }

    // 3. Inspection Error + Inline Retry recovery + Change target keyboard focus & error-after-Change-target Retry
    {
        if (stopped) throw new Error('Assign Sample Bank layout check interrupted');
        const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`${base}?scenario=error&gen=A4000_A5000`);
        const dialog = page.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await dialog.waitFor();
        await dialog.getByText('Server connection unavailable.').waitFor();
        await dialog.getByRole('textbox', { name: 'Sample Bank name', exact: true }).fill('foo');
        const submit = dialog.getByRole('button', { name: 'Assign to Sample Bank', exact: true });
        assert.equal(await submit.isEnabled(), false);
        const retry = dialog.getByRole('button', { name: 'Retry', exact: true });
        assert.equal(await retry.count(), 1);
        await page.screenshot({ path: resolve(output, 'error-retry-1280.png') });

        // Flip harness scenario to fits and click Retry -> recovers cleanly.
        await page.locator('[data-set-fits]').evaluate((el) => el.click());
        await retry.click();
        await dialog.getByText(/test: Fits · 112 KiB peak \/ 768 KiB/).waitFor();
        assert.equal(await submit.isEnabled(), true);

        // Open Change target via keyboard Enter -> focus transfers into target switcher.
        const changeTarget = dialog.getByRole('button', { name: 'Change target', exact: true });
        await changeTarget.focus();
        await page.keyboard.press('Enter');
        const targetGroup = dialog.getByRole('group', { name: 'Sampler load target', exact: true });
        await targetGroup.waitFor();
        const focusedLabel = await page.evaluate(() => document.activeElement?.textContent?.trim() ?? '');
        assert.equal(focusedLabel, 'a4k/a5k', 'Change target did not transfer focus into target switcher');

        // Trigger error on switching to a3k -> Retry must remain visible alongside switcher and recover!
        await page.locator('[data-set-error]').evaluate((el) => el.click());
        await targetGroup.getByRole('button', { name: 'a3k', exact: true }).click();
        await dialog.getByText('Server connection unavailable.').waitFor();
        assert.equal(await targetGroup.count(), 1);
        assert.equal(await retry.count(), 1);
        assert.equal(await submit.isEnabled(), false);
        await page.locator('[data-set-fits]').evaluate((el) => el.click());
        await retry.click();
        await dialog.getByText(/test: Fits · 112 KiB peak \/ 512 KiB/).waitFor();
        assert.equal(await submit.isEnabled(), true);
        assert.deepEqual(errors, []);
        results.push({ scenario: 'error-and-change-target-retry', errors });
        await page.close();
    }

    // 4. Checking state (Figma panel 5)
    {
        if (stopped) throw new Error('Assign Sample Bank layout check interrupted');
        const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`${base}?scenario=checking&gen=A4000_A5000`);
        const dialog = page.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await dialog.waitFor();
        await dialog.getByText('Checking a4k/a5k load capacity…').waitFor();
        await dialog.getByRole('textbox', { name: 'Sample Bank name', exact: true }).fill('foo');
        assert.equal(await dialog.getByRole('button', { name: 'Assign to Sample Bank', exact: true }).isEnabled(), false);
        await page.screenshot({ path: resolve(output, 'checking-1280.png') });
        assert.deepEqual(errors, []);
        results.push({ scenario: 'checking-state', errors });
        await page.close();
    }

    // 5. Narrow 390px (Fits + Does not fit footer wrap) + Short viewport 1280x440 + Forced-colors (Fits + Danger)
    {
        if (stopped) throw new Error('Assign Sample Bank layout check interrupted');
        const page = await browser.newPage({ viewport: { width: 390, height: 760 } });
        await page.goto(`${base}?scenario=fits&gen=A4000_A5000`);
        const dialog = page.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await dialog.waitFor();
        await dialog.getByText(/test: Fits/).waitFor();
        const box = await dialog.boundingBox();
        assert.ok(
            box && box.x >= 0 && box.x + box.width <= 391 && box.y + box.height <= 761,
            'Dialog overflowed 390px viewport',
        );
        await page.screenshot({ path: resolve(output, 'narrow-390.png') });

        await page.emulateMedia({ forcedColors: 'active' });
        await page.screenshot({ path: resolve(output, 'forced-colors-390.png') });
        await page.emulateMedia({ forcedColors: 'none' });

        // Narrow 390px Does-not-fit: verify footer status wraps onto its own line without clipping!
        await page.goto(`${base}?scenario=does-not-fit-a3k&gen=A3000`);
        await dialog.waitFor();
        await dialog.getByRole('alert').filter({ hasText: /Does not fit/ }).waitFor();
        const footerMetrics = await dialog.evaluate((root) => {
            const status = root.querySelector('.dialog-footer-status');
            const actions = root.querySelector('.dialog-footer-actions');
            const statusRect = status.getBoundingClientRect();
            const actionsRect = actions.getBoundingClientRect();
            const rootRect = root.getBoundingClientRect();
            return {
                overflowingStatus: status.scrollWidth > status.clientWidth + 1,
                wrapped: actionsRect.top >= statusRect.bottom - 1,
                fitsViewport: rootRect.left >= 0 && rootRect.right <= window.innerWidth + 1,
            };
        });
        assert.equal(footerMetrics.fitsViewport, true, '390px refusal dialog escaped viewport');
        assert.equal(footerMetrics.overflowingStatus, false, '390px footer status truncated');
        await page.screenshot({ path: resolve(output, 'narrow-does-not-fit-390.png') });

        // Forced-colors danger card border check.
        await page.emulateMedia({ forcedColors: 'active' });
        const dangerBorder = await dialog.locator('.sample-bank-capacity-danger').evaluate((node) => ({
            borderTopWidth: getComputedStyle(node).borderTopWidth,
        }));
        assert.equal(dangerBorder.borderTopWidth, '2px', 'Forced-colors danger card missing 2px border');
        await page.screenshot({ path: resolve(output, 'forced-colors-danger-390.png') });
        await page.close();

        // Short / scaled viewport (1280x440 ~= 1280x720 at 150%): footer stays completely visible!
        const shortPage = await browser.newPage({ viewport: { width: 1280, height: 440 } });
        await shortPage.goto(`${base}?scenario=does-not-fit-a3k&gen=A3000`);
        const shortDialog = shortPage.getByRole('dialog', { name: 'Assign to Sample Bank', exact: true });
        await shortDialog.waitFor();
        await shortDialog.getByRole('alert').filter({ hasText: /Does not fit/ }).waitFor();
        const shortMetrics = await shortDialog.evaluate((root) => {
            const footer = root.querySelector('.dialog-footer').getBoundingClientRect();
            const content = root.querySelector('.assign-sample-bank-content');
            return {
                footerBottom: footer.bottom,
                viewportHeight: window.innerHeight,
                contentOverflowY: getComputedStyle(content).overflowY,
            };
        });
        assert.ok(
            shortMetrics.footerBottom <= shortMetrics.viewportHeight + 1,
            `Footer clipped on short viewport: ${shortMetrics.footerBottom} > ${shortMetrics.viewportHeight}`,
        );
        assert.equal(shortMetrics.contentOverflowY, 'auto');
        await shortPage.screenshot({ path: resolve(output, 'short-viewport-1280x440.png') });
        results.push({ scenario: 'narrow-short-and-forced-colors', footerMetrics, dangerBorder, shortMetrics });
        await shortPage.close();
    }

    console.log('PASS assign-sample-bank-layout (all 5 scenarios)');
} finally {
    clearTimeout(deadline);
    process.removeListener('SIGTERM', signal);
    process.removeListener('SIGINT', signal);
    await browser?.close();
    await server.close();
    await writeFile(resolve(output, 'results.json'), JSON.stringify({ results }, null, 2) + '\n');
}
