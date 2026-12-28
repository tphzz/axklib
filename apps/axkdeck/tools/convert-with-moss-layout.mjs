import assert from 'node:assert/strict';
import { mkdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { createServer } from 'vite';

const { chromium } = await import(
    process.env.PLAYWRIGHT_MODULE ? pathToFileURL(process.env.PLAYWRIGHT_MODULE).href : 'playwright'
);
const output = resolve(process.argv[2]);
await mkdir(output, { recursive: true });
const server = await createServer({ server: { host: '127.0.0.1', port: 0 } });
let browser;
try {
    await server.listen();
    const baseUrl = `http://127.0.0.1:${server.httpServer.address().port}/tools/layout-fixtures/convert-with-moss.html`;
    browser = await chromium.launch({ headless: true, executablePath: process.env.CHROMIUM_PATH });

    async function assertDialogBounds(page, dialog, width) {
        const bounds = await dialog.boundingBox();
        assert(bounds && bounds.x >= 0 && bounds.x + bounds.width <= width + 1, `dialog overflowed ${width}px`);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
    }

    // 1. Settings -> External tools (Available, Custom/Not Found, Remote Read-only)
    for (const [mode, expectedText] of [
        ['settings-available', 'Ready · v22.2.0'],
        ['settings-custom', 'ConvertWithMoss was not found automatically'],
        ['settings-remote', 'Configured on the remote server host'],
    ]) {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=${mode}`);
        const dialog = page.getByRole('dialog', { name: 'Settings' });
        await dialog.getByText(expectedText).waitFor();
        await assertDialogBounds(page, dialog, 1366);
        await page.screenshot({ path: resolve(output, `cwm-${mode}-1366.png`) });
        assert.deepEqual(errors, []);
        await page.close();
        console.log(`PASS ${mode} at 1366px`);
    }

    // 2. Cascaded Format Menu (Partition -> Import -> Import via ConvertWithMoss -> Software & Open)
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=cascaded-menu`);
        await page.getByRole('menuitem', { name: 'Import' }).hover();
        await page.getByRole('menuitem', { name: 'Import via ConvertWithMoss' }).hover();
        await page.getByRole('menuitem', { name: 'Software & Open' }).hover();
        await page.getByRole('menuitem', { name: /SoundFont 2/ }).waitFor();
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({ path: resolve(output, 'cwm-cascaded-menu-1366.png') });
        assert.deepEqual(errors, []);
        await page.close();
        console.log('PASS cascaded-menu at 1366px');
    }

    // 3. Import Source Prompt, Running Progress, Error Recovery at 1366px & narrow 760px
    for (const [mode, dialogTitle, marker] of [
        ['source-prompt', 'Import SoundFont 2 (.sf2) via ConvertWithMoss', 'Convert & review'],
        ['progress-running', 'Importing SoundFont 2 via ConvertWithMoss', '62%'],
        ['progress-error', 'Import SoundFont 2 via ConvertWithMoss', 'Retained selection'],
    ]) {
        for (const width of [1366, 760]) {
            const page = await browser.newPage({ viewport: { width, height: 768 } });
            const errors = [];
            page.on('pageerror', (err) => errors.push(err.message));
            await page.goto(`${baseUrl}?mode=${mode}`);
            const dialog = page.getByRole('dialog', { name: dialogTitle });
            await dialog.getByText(marker).waitFor();
            await assertDialogBounds(page, dialog, width);
            if (width === 1366) {
                await page.screenshot({ path: resolve(output, `cwm-${mode}-1366.png`) });
            }
            assert.deepEqual(errors, []);
            await page.close();
        }
        console.log(`PASS ${mode} at 1366px & 760px`);
    }

    // 4. Staged PackageBatchImportDialog Handoff at 1366px & 125% zoom
    for (const zoom of [1, 1.25]) {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=batch-handoff`);
        if (zoom !== 1) {
            await page.evaluate((z) => {
                document.documentElement.style.zoom = String(z);
            }, zoom);
        }
        const dialog = page.getByRole('dialog', { name: 'Import packages' });
        await dialog.getByText(/Converted from SoundFont 2/).waitFor();
        await dialog.getByText('GrandPiano.axkvol').first().waitFor();
        await assertDialogBounds(page, dialog, 1366);
        await page.screenshot({ path: resolve(output, `cwm-batch-handoff-${Math.round(zoom * 100)}.png`) });
        assert.deepEqual(errors, []);
        await page.close();
        console.log(`PASS batch-handoff at ${Math.round(zoom * 100)}%`);
    }

    // 5. Forced-colors active on Settings (Custom/Not Found), Progress Running, Progress Error, and Batch Handoff
    for (const [mode, title] of [
        ['settings-custom', 'Settings'],
        ['progress-running', 'Importing SoundFont 2 via ConvertWithMoss'],
        ['progress-error', 'Import SoundFont 2 via ConvertWithMoss'],
        ['batch-handoff', 'Import packages'],
    ]) {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.emulateMedia({ forcedColors: 'active' });
        await page.goto(`${baseUrl}?mode=${mode}`);
        const dialog = page.getByRole('dialog', { name: title });
        await dialog.waitFor();
        await assertDialogBounds(page, dialog, 1366);
        await page.screenshot({ path: resolve(output, `cwm-${mode}-forced-colors.png`) });
        assert.deepEqual(errors, []);
        await page.close();
        console.log(`PASS ${mode} forced-colors`);
    }
} finally {
    await browser?.close();
    await server.close();
}
