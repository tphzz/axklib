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

    async function assertDialogBounds(page, dialog, width, height = 768) {
        const bounds = await dialog.boundingBox();
        assert(
            bounds &&
                bounds.x >= -1 &&
                bounds.x + bounds.width <= width + 1 &&
                bounds.y >= -1 &&
                bounds.y + bounds.height <= height + 1,
            `dialog overflowed ${width}x${height}px: ${JSON.stringify(bounds)}`,
        );
        const headerBounds = await dialog.locator('.dialog-header').first().boundingBox();
        const footerBounds = await dialog.locator('.dialog-footer').first().boundingBox();
        assert(
            headerBounds && headerBounds.y >= -1 && headerBounds.y + headerBounds.height <= height + 1,
            `dialog header clipped at ${width}x${height}px: ${JSON.stringify(headerBounds)}`,
        );
        assert(
            footerBounds && footerBounds.y >= -1 && footerBounds.y + footerBounds.height <= height + 1,
            `dialog footer clipped at ${width}x${height}px: ${JSON.stringify(footerBounds)}`,
        );
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
    }

    // 1. Settings -> External tools (Available, Custom/Not Found, Remote Read-only)
    for (const [mode, expectedText] of [
        ['settings-available', 'Ready · v22.2.0'],
        ['settings-custom', 'Configured ConvertWithMoss executable was not found'],
        ['settings-remote', 'Configured on the remote server host'],
    ]) {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=${mode}`);
        const dialog = page.getByRole('dialog', { name: 'Settings' });
        await dialog.getByText(expectedText).waitFor();
        await assertDialogBounds(page, dialog, 1366, 768);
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

    // 3. Import Source Prompt (Always-On Library Mode), Running Progress + Live Console, Error Recovery + Retained Console
    for (const [mode, dialogTitle, marker] of [
        ['source-prompt', 'Import Akai S1000 / S3000 via ConvertWithMoss', 'Auto-filled from source'],
        ['progress-running', 'Importing Akai S1000 / S3000 via ConvertWithMoss', 'ConvertWithMoss output'],
        ['progress-error', 'Import Akai S1000 / S3000 via ConvertWithMoss', 'java.io.IOException'],
    ]) {
        for (const width of [1366, 760]) {
            const page = await browser.newPage({ viewport: { width, height: 768 } });
            const errors = [];
            page.on('pageerror', (err) => errors.push(err.message));
            await page.goto(`${baseUrl}?mode=${mode}`);
            const dialog = page.getByRole('dialog', { name: dialogTitle });
            await dialog.getByText(marker).waitFor();
            await assertDialogBounds(page, dialog, width, 768);
            await page.screenshot({ path: resolve(output, `cwm-${mode}-${width}.png`) });
            assert.deepEqual(errors, []);
            await page.close();
        }
        console.log(`PASS ${mode} at 1366px & 760px`);
    }

    // 4. Staged PackageBatchImportDialog Handoff (Volumes, Programs Filtered, Large Unselected)
    //    Tested at 100% (1366x768), 125% logical WebView zoom (1093x614 @ 1.25x DPR), and narrow 760x768.
    for (const [mode, marker] of [
        ['batch-handoff', 'Orchestral-Library 2'],
        ['batch-handoff-programs', '001 STR Ensemble'],
        ['batch-handoff-unselected', 'choose what to import'],
    ]) {
        const viewports = [
            { tag: '100', width: 1366, height: 768, dpr: 1 },
            { tag: '125', width: Math.round(1366 / 1.25), height: Math.round(768 / 1.25), dpr: 1.25 },
            ...(mode === 'batch-handoff-programs' ? [{ tag: '760', width: 760, height: 768, dpr: 1 }] : []),
        ];
        for (const vp of viewports) {
            const page = await browser.newPage({
                viewport: { width: vp.width, height: vp.height },
                deviceScaleFactor: vp.dpr,
            });
            const errors = [];
            page.on('pageerror', (err) => errors.push(err.message));
            await page.goto(`${baseUrl}?mode=${mode}`);
            const dialog = page.getByRole('dialog', { name: 'Import packages' });
            await dialog.getByText(/Converted from Akai S1000/).waitFor();
            await dialog.getByText(marker).first().waitFor();
            await assertDialogBounds(page, dialog, vp.width, vp.height);
            await page.screenshot({ path: resolve(output, `cwm-${mode}-${vp.tag}.png`) });
            assert.deepEqual(errors, []);
            await page.close();
            console.log(`PASS ${mode} at ${vp.tag} (${vp.width}x${vp.height})`);
        }
    }

    // 5. Import Packages High-Visibility Failure Callout, DS-10 Recovery & Blocking Issues
    for (const [mode, marker, viewports] of [
        [
            'batch-error-review',
            'Import review failed',
            [
                { tag: '100', width: 1366, height: 768, dpr: 1 },
                { tag: '125', width: Math.round(1366 / 1.25), height: Math.round(768 / 1.25), dpr: 1.25 },
                { tag: '760', width: 760, height: 768, dpr: 1 },
            ],
        ],
        ['batch-error-apply', 'Original image was left unchanged.', [{ tag: '100', width: 1366, height: 768, dpr: 1 }]],
        [
            'batch-error-unconfirmed',
            'Import outcome unconfirmed',
            [{ tag: '100', width: 1366, height: 768, dpr: 1 }],
        ],
        [
            'batch-error-refresh-failed',
            'Import saved — refresh failed',
            [{ tag: '100', width: 1366, height: 768, dpr: 1 }],
        ],
        ['batch-error-choosing', 'Could not load packages', [{ tag: '100', width: 1366, height: 768, dpr: 1 }]],
        [
            'batch-error-conflicts',
            '2 issues prevent import',
            [
                { tag: '100', width: 1366, height: 768, dpr: 1 },
                { tag: '125', width: Math.round(1366 / 1.25), height: Math.round(768 / 1.25), dpr: 1.25 },
            ],
        ],
        [
            'batch-error-programs-combined',
            'Import review failed',
            [
                { tag: '100', width: 1366, height: 768, dpr: 1 },
                { tag: '760', width: 760, height: 768, dpr: 1 },
            ],
        ],
    ]) {
        for (const vp of viewports) {
            const page = await browser.newPage({
                viewport: { width: vp.width, height: vp.height },
                deviceScaleFactor: vp.dpr,
            });
            const errors = [];
            page.on('pageerror', (err) => errors.push(err.message));
            await page.goto(`${baseUrl}?mode=${mode}`);
            const dialog = page.getByRole('dialog', { name: 'Import packages' });
            await dialog.getByText(marker).first().waitFor();
            await assertDialogBounds(page, dialog, vp.width, vp.height);
            const alertBox = await dialog.getByRole('alert').first().boundingBox();
            const footerBox = await dialog.locator('.dialog-footer').first().boundingBox();
            const resultsLoc = dialog.locator('.batch-results').first();
            const resultsBox = (await resultsLoc.count()) > 0 ? await resultsLoc.boundingBox() : alertBox;
            assert(
                alertBox &&
                    resultsBox &&
                    footerBox &&
                    resultsBox.y >= 0 &&
                    resultsBox.y + resultsBox.height <= footerBox.y + 1 &&
                    alertBox.y >= resultsBox.y - 1 &&
                    alertBox.y + Math.min(alertBox.height, resultsBox.height) <= footerBox.y + 1,
                `${mode} alert not immediately visible above footer at ${vp.width}x${vp.height}: alert=${JSON.stringify(alertBox)} results=${JSON.stringify(resultsBox)} footer=${JSON.stringify(footerBox)}`,
            );
            if (mode === 'batch-error-programs-combined') {
                const tableBox = await dialog.locator('.batch-table-region').first().boundingBox();
                const contentOverflow = await dialog
                    .locator('.batch-package-content')
                    .first()
                    .evaluate((el) => getComputedStyle(el).overflowY);
                assert(
                    tableBox && tableBox.height >= 140 && (contentOverflow === 'auto' || contentOverflow === 'scroll'),
                    `${mode} table clipped/unreachable at ${vp.width}x${vp.height}: table=${JSON.stringify(tableBox)} overflowY=${contentOverflow}`,
                );
            }
            if (mode === 'batch-error-unconfirmed') {
                const checkStatusBtn = dialog.getByRole('button', { name: 'Check status' });
                assert.equal(await checkStatusBtn.isDisabled(), false, 'Check status CTA must be enabled');
            }
            await page.screenshot({ path: resolve(output, `cwm-${mode}-${vp.tag}.png`) });
            assert.deepEqual(errors, []);
            await page.close();
            console.log(`PASS ${mode} at ${vp.tag} (${vp.width}x${vp.height})`);
        }
    }

    // 6. Forced-colors active on Source Prompt, Progress Running, Progress Error, Programs & Volumes Batch Handoff, Failure Callouts
    for (const [mode, title] of [
        ['source-prompt', 'Import Akai S1000 / S3000 via ConvertWithMoss'],
        ['progress-running', 'Importing Akai S1000 / S3000 via ConvertWithMoss'],
        ['progress-error', 'Import Akai S1000 / S3000 via ConvertWithMoss'],
        ['batch-handoff-programs', 'Import packages'],
        ['batch-handoff', 'Import packages'],
        ['batch-error-review', 'Import packages'],
        ['batch-error-unconfirmed', 'Import packages'],
        ['batch-error-conflicts', 'Import packages'],
    ]) {
        const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
        const errors = [];
        page.on('pageerror', (err) => errors.push(err.message));
        await page.emulateMedia({ forcedColors: 'active' });
        await page.goto(`${baseUrl}?mode=${mode}`);
        const dialog = page.getByRole('dialog', { name: title });
        await dialog.waitFor();
        await assertDialogBounds(page, dialog, 1366, 768);
        await page.screenshot({ path: resolve(output, `cwm-${mode}-forced-colors.png`) });
        assert.deepEqual(errors, []);
        await page.close();
        console.log(`PASS ${mode} forced-colors`);
    }
} finally {
    await browser?.close();
    await server.close();
}
