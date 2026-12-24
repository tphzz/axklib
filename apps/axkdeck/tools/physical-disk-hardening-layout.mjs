import assert from 'node:assert/strict';
import { mkdir, writeFile } from 'node:fs/promises';
import { createServer as createSocketServer } from 'node:net';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { createServer } from 'vite';
import { selectValue } from './select-control.mjs';

const { chromium } = await import(
    process.env.PLAYWRIGHT_MODULE ? pathToFileURL(process.env.PLAYWRIGHT_MODULE).href : 'playwright'
);
if (!process.argv[2]) throw new Error('Usage: node tools/physical-disk-hardening-layout.mjs <output-directory>');
const output = resolve(process.argv[2]);
await mkdir(output, { recursive: true });
const port = await new Promise((resolvePort, reject) => {
    const socket = createSocketServer();
    socket.once('error', reject);
    socket.listen(0, '127.0.0.1', () => {
        const bound = socket.address().port;
        socket.close((error) => (error ? reject(error) : resolvePort(bound)));
    });
});
const server = await createServer({ server: { host: '127.0.0.1', port, strictPort: true } });
let browser;
const results = [];
const stop = async () => {
    await browser?.close();
    await server.close();
};
const signal = () => void stop();
process.once('SIGTERM', signal);
process.once('SIGINT', signal);
const deadline = setTimeout(signal, 90000);

try {
    await server.listen();
    browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH, headless: true });

    // Board 1: Workspace — Live USB Hardware State (H-4)
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=live-usb-workspace`);
        await page.getByText('USB · READ-ONLY', { exact: true }).waitFor();
        await page.getByText('USB · R/O', { exact: true }).waitFor();
        await page.getByRole('button', { name: 'Eject device', exact: true }).waitFor();
        const roStripMetrics = await page.locator('.live-device-strip').evaluate((strip) => {
            const sRect = strip.getBoundingClientRect();
            const heading = strip.querySelector('.live-device-strip-header strong').getBoundingClientRect();
            const last = strip.lastElementChild.getBoundingClientRect();
            return {
                topInset: heading.top - sRect.top,
                bottomInset: sRect.bottom - last.bottom,
                headingHeight: heading.height,
            };
        });
        assert(
            Math.abs(roStripMetrics.topInset - roStripMetrics.bottomInset) <= 2,
            `USB Read-Only strip vertical padding must be symmetric: ${JSON.stringify(roStripMetrics)}`,
        );
        await page.screenshot({ path: resolve(output, 'board1-live-usb-ro-1366.png'), animations: 'disabled' });

        await page.getByRole('button', { name: 'Enable Read & Write…', exact: true }).click();
        const modal = page.getByRole('dialog', { name: 'Enable Read & Write on physical device', exact: true });
        await modal.waitFor();
        assert(
            await modal.getByRole('button', { name: 'Cancel', exact: true }).evaluate((el) => el === document.activeElement),
            'Safe Cancel initial focus required on Enable Read & Write modal',
        );
        const upgradeIconWidth = await modal.locator('.upgrade-warning svg').evaluate((el) => el.getBoundingClientRect().width);
        assert(upgradeIconWidth >= 13.5, `Upgrade warning icon must not shrink (got ${upgradeIconWidth}px)`);
        await page.screenshot({ path: resolve(output, 'board1-live-usb-upgrade-modal-1366.png'), animations: 'disabled' });
        await modal.getByRole('checkbox').check();
        await modal.getByRole('button', { name: 'Enable Read & Write', exact: true }).click();
        await page.getByText('LIVE USB · READ & WRITE', { exact: true }).waitFor();
        await page.getByText('LIVE USB · R/W', { exact: true }).waitFor();
        const rwStripMetrics = await page.locator('.live-device-strip').evaluate((strip) => {
            const sRect = strip.getBoundingClientRect();
            const heading = strip.querySelector('.live-device-strip-header strong').getBoundingClientRect();
            const last = strip.lastElementChild.getBoundingClientRect();
            return {
                topInset: heading.top - sRect.top,
                bottomInset: sRect.bottom - last.bottom,
                headingHeight: heading.height,
            };
        });
        assert(
            Math.abs(rwStripMetrics.topInset - rwStripMetrics.bottomInset) <= 2,
            `Live USB Read & Write strip vertical padding must be symmetric: ${JSON.stringify(rwStripMetrics)}`,
        );
        await page.screenshot({ path: resolve(output, 'board1-live-usb-rw-1366.png'), animations: 'disabled' });

        // Verify header stays single-row with real ImageSelector at 915px (1366px @ 150% scale)
        await page.setViewportSize({ width: 915, height: 844 });
        const headerMetrics = await page.locator('.app-header').evaluate((header) => {
            const pill = header.querySelector('.workspace-device-pill').getBoundingClientRect();
            const select = header.querySelector('.image-select').getBoundingClientRect();
            const hRect = header.getBoundingClientRect();
            return {
                headerHeight: hRect.height,
                pillTop: pill.top,
                selectTop: select.top,
                sameRow: Math.abs(pill.top + pill.height / 2 - (select.top + select.height / 2)) < 4,
                overflow: header.scrollWidth > header.clientWidth + 1,
            };
        });
        assert(headerMetrics.sameRow, `Header pill and ImageSelector wrapped at 915px: ${JSON.stringify(headerMetrics)}`);
        assert(!headerMetrics.overflow, `Header overflowed horizontally at 915px: ${JSON.stringify(headerMetrics)}`);
        await page.screenshot({ path: resolve(output, 'board1-live-usb-rw-915.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        results.push({ board: 1, headerMetrics, passed: true });
        await page.close();
    }

    // Board 2: Device Recovery — Torn-Sector Retry & Abandon Confirmation (C-3)
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=recovery-torn-abandon`);
        const dialog = page.getByRole('dialog', { name: 'Device recovery', exact: true });
        await dialog.waitFor();
        await selectValue(dialog.getByRole('combobox', { name: /^Device/ }), 'fixture');
        await dialog.getByRole('button', { name: 'Connect read-only', exact: true }).click();
        await selectValue(dialog.getByRole('combobox', { name: /^Target/ }), 'disk');
        await selectValue(dialog.getByRole('combobox', { name: 'Interrupted operation', exact: true }), 'torn-op-01');
        await dialog.getByRole('checkbox').check();
        await dialog.getByRole('button', { name: 'Recover', exact: true }).click();
        await dialog.getByText('Torn sectors detected in interrupted write range', { exact: true }).waitFor();
        assert(
            await dialog.locator('.torn-sector-box input[type="checkbox"]').isDisabled(),
            'Torn-sector checkbox must stay disabled until reconnected read-only',
        );
        await page.screenshot({ path: resolve(output, 'board2-recovery-torn-sector-1366.png'), animations: 'disabled' });

        await dialog.getByRole('button', { name: 'Abandon…', exact: true }).click();
        const modal = page.getByRole('dialog', { name: 'Abandon interrupted operation', exact: true });
        await modal.waitFor();
        assert(
            await modal.getByRole('button', { name: 'Cancel', exact: true }).evaluate((el) => el === document.activeElement),
            'Safe Cancel initial focus required on Abandon modal',
        );
        const abandonIconWidth = await modal.locator('.abandon-danger-callout svg').evaluate((el) => el.getBoundingClientRect().width);
        assert(abandonIconWidth >= 13.5, `Abandon callout icon must not shrink (got ${abandonIconWidth}px)`);
        assert.equal(
            await modal.getByRole('textbox', { name: 'Abandon confirmation', exact: true }).getAttribute('aria-describedby'),
            'abandon-phrase-hint',
        );
        await modal.getByRole('checkbox').check();
        await modal.getByRole('textbox', { name: 'Abandon confirmation', exact: true }).fill('ABANDON');
        await page.screenshot({ path: resolve(output, 'board2-recovery-abandon-modal-1366.png'), animations: 'disabled' });
        await modal.getByRole('button', { name: 'Abandon operation', exact: true }).click();
        await modal.waitFor({ state: 'detached' });
        assert((await page.getByLabel('Fixture calls').textContent()).includes('abandon '));
        assert.deepEqual(errors, []);
        results.push({ board: 2, passed: true });
        await page.close();
    }

    // Board 3: Open Dialog — SCSI2SDv6 Target Inspect (Supported & Damaged > 8 GiB) (M-4)
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=v6-inspect-damaged`);
        const dialog = page.getByRole('dialog', { name: 'Open', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('tab', { name: 'SCSI2SDv6', exact: true }).click();
        const panel = dialog.locator('#open-panel-SCSI2SDv6');
        await selectValue(panel.getByRole('combobox', { name: 'Device', exact: true }), 'fixture');
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target', exact: true }), '0');
        await panel.getByRole('button', { name: 'Read only', exact: true }).click();
        await panel.getByRole('button', { name: 'Inspect', exact: true }).click();
        await panel.getByText('Supported sampler media', { exact: true }).waitFor();
        await page.screenshot({ path: resolve(output, 'board3-open-v6-inspect-supported-1366.png'), animations: 'disabled' });

        await selectValue(panel.getByRole('combobox', { name: 'SCSI target', exact: true }), '2');
        await panel.getByRole('button', { name: 'Inspect', exact: true }).click();
        await panel.getByText('Damaged Yamaha SFS', { exact: true }).waitFor();
        const openBtn = panel.getByRole('button', { name: 'Open', exact: true });
        assert(await openBtn.isDisabled());
        await page.screenshot({ path: resolve(output, 'board3-open-v6-inspect-damaged-1366.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        results.push({ board: 3, passed: true });
        await page.close();
    }

    // Board 4A & 4B: Create Dialog — Windows Unavailable Banner & Post-Format Completion (M-6, H-4)
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(
            `http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=create-windows-unavailable`,
        );
        const dialog = page.getByRole('dialog', { name: 'Create', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('tab', { name: 'Device', exact: true }).click();
        await dialog.getByText('Physical device formatting is not available on Windows', { exact: true }).waitFor();
        assert.equal(await page.getByLabel('Fixture calls').textContent(), '');
        assert(await dialog.getByRole('button', { name: 'Proceed to review', exact: true }).isDisabled());
        await page.screenshot({ path: resolve(output, 'board4a-create-windows-unavailable-1366.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        await page.close();
    }
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=create-complete`);
        const dialog = page.getByRole('dialog', { name: 'Create', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('tab', { name: 'Device', exact: true }).click();
        await selectValue(dialog.getByRole('combobox', { name: 'Device', exact: true }), 'card');
        await dialog.getByRole('button', { name: 'Proceed to review', exact: true }).click();
        const confirm = page.getByRole('dialog', { name: 'Erase device and format Yamaha SFS', exact: true });
        await confirm.waitFor();
        await confirm.getByRole('checkbox', { name: /No sampler/ }).check();
        await confirm.getByRole('checkbox', { name: /I have verified/ }).check();
        await confirm.getByRole('textbox', { name: 'Device erase confirmation', exact: true }).fill('ERASE /dev/synthetic');
        await confirm.getByRole('button', { name: 'Erase And Format', exact: true }).click();
        await dialog.getByText('Yamaha SFS format complete', { exact: true }).waitFor();
        await dialog.getByRole('button', { name: 'Done', exact: true }).waitFor();
        await dialog.getByRole('button', { name: 'Open Read-Only', exact: true }).waitFor();
        await dialog.getByRole('button', { name: 'Open Read & Write', exact: true }).waitFor();
        await page.screenshot({ path: resolve(output, 'board4b-create-format-complete-1366.png'), animations: 'disabled' });

        // Verify compact 390px completion footer stacks cleanly without clipping Format verified or buttons
        await page.setViewportSize({ width: 390, height: 844 });
        const compactFooter = await dialog.locator('.device-panel > footer').evaluate((footer) => {
            const shell = footer.closest('[role="dialog"]').getBoundingClientRect();
            const status = footer.querySelector('.dialog-footer-status').getBoundingClientRect();
            const buttons = [...footer.querySelectorAll('button')].map((btn) => btn.getBoundingClientRect());
            return {
                statusWidth: status.width,
                statusHeight: status.height,
                allInside: buttons.every((b) => b.left >= shell.left + 10 && b.right <= shell.right - 10),
                singleRowButtons: buttons.every((b) => Math.abs(b.top - buttons[0].top) < 1),
            };
        });
        assert(compactFooter.statusWidth >= 120 && compactFooter.statusHeight >= 10, `390px completion status collapsed: ${JSON.stringify(compactFooter)}`);
        assert(compactFooter.allInside && compactFooter.singleRowButtons, `390px completion buttons clipped: ${JSON.stringify(compactFooter)}`);
        await page.screenshot({ path: resolve(output, 'board4b-create-format-complete-390.png'), animations: 'disabled' });
        await page.setViewportSize({ width: 1366, height: 844 });

        await dialog.getByRole('button', { name: 'Open Read & Write', exact: true }).click();
        await dialog.waitFor({ state: 'detached' });
        const calls = await page.getByLabel('Fixture calls').textContent();
        assert(calls.includes('format ') && calls.includes('authorize ') && calls.includes('open '));
        assert.deepEqual(errors, []);
        results.push({ board: 4, passed: true });
        await page.close();
    }

    // Board 5: SFS Inconsistency Detection — Amber Open Inspect Warning Card + Read-Only Sidebar Strip
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=v6-inspect-inconsistent`);
        const dialog = page.getByRole('dialog', { name: 'Open', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('tab', { name: 'SCSI2SDv6', exact: true }).click();
        const panel = dialog.locator('#open-panel-SCSI2SDv6');
        await selectValue(panel.getByRole('combobox', { name: 'Device', exact: true }), 'fixture');
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target', exact: true }), '0');
        await panel.getByRole('button', { name: 'Inspect', exact: true }).click();
        await panel.getByText('Read-only · inconsistencies detected', { exact: true }).waitFor();
        assert(await panel.getByRole('button', { name: 'Read & write', exact: true }).isDisabled());
        assert(!(await panel.getByRole('button', { name: 'Open', exact: true }).isDisabled()));
        const warnCardMetrics = await panel.locator('.open-source-inspection.inspection-warning').evaluate((card) => {
            const rect = card.getBoundingClientRect();
            const icon = card.querySelector('.inspection-header svg').getBoundingClientRect();
            return { width: rect.width, height: rect.height, iconWidth: icon.width, overflow: card.scrollWidth > card.clientWidth + 1 };
        });
        assert(warnCardMetrics.iconWidth >= 13.5, `Inspection warning icon shrank: ${JSON.stringify(warnCardMetrics)}`);
        assert(!warnCardMetrics.overflow, `Inspection warning card overflowed: ${JSON.stringify(warnCardMetrics)}`);
        await page.screenshot({ path: resolve(output, 'board5-open-v6-inconsistent-1366.png'), animations: 'disabled' });

        await page.setViewportSize({ width: 390, height: 844 });
        const narrowOverflow = await dialog.evaluate((el) => el.scrollWidth > el.clientWidth + 1);
        assert(!narrowOverflow, 'Open dialog overflowed at 390px with inconsistent SFS warning card');
        await page.screenshot({ path: resolve(output, 'board5-open-v6-inconsistent-390.png'), animations: 'disabled' });

        await page.emulateMedia({ forcedColors: 'active' });
        await page.screenshot({ path: resolve(output, 'board5-open-v6-inconsistent-forced-colors-390.png'), animations: 'disabled' });
        await page.emulateMedia({ forcedColors: 'none' });

        // 125% (1093x675) and 150% (910x562) scaled desktop viewports (DS-02 #5 / DS-13)
        for (const viewport of [
            { width: 1093, height: 675, tag: '125pct' },
            { width: 910, height: 562, tag: '150pct' },
        ]) {
            await page.setViewportSize({ width: viewport.width, height: viewport.height });
            const scaledOverflow = await dialog.evaluate((el) => el.scrollWidth > el.clientWidth + 1);
            assert(!scaledOverflow, `Open dialog overflowed at ${viewport.tag}: ${JSON.stringify(viewport)}`);
            const warningVisible = await panel.locator('.open-source-inspection.inspection-warning').isVisible();
            assert(warningVisible, `Inspection warning card not visible at ${viewport.tag}`);
        }
        assert.deepEqual(errors, []);
        await page.close();
    }
    // Board 5 Panel B: Direct Read & write rejection on SCSI2SDv6 retains preview session for immediate Read-only open
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=v6-rw-rejected`);
        const dialog = page.getByRole('dialog', { name: 'Open', exact: true });
        await dialog.waitFor();
        await dialog.getByRole('tab', { name: 'SCSI2SDv6', exact: true }).click();
        const panel = dialog.locator('#open-panel-SCSI2SDv6');
        await selectValue(panel.getByRole('combobox', { name: 'Device', exact: true }), 'fixture');
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target', exact: true }), '0');
        await panel.getByRole('checkbox').check();
        await panel.getByRole('button', { name: 'Open', exact: true }).click();
        const alert = panel.getByRole('alert');
        await alert.waitFor();
        assert((await alert.textContent()).includes('Write access is unavailable for this target'));
        assert(!(await panel.getByRole('combobox', { name: 'SCSI target', exact: true }).isDisabled()));
        assert(await panel.getByRole('button', { name: 'Read & write', exact: true }).isDisabled());
        assert(!(await panel.getByRole('button', { name: 'Open', exact: true }).isDisabled()));
        await page.screenshot({ path: resolve(output, 'board5-open-v6-rw-rejected-1366.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        await page.close();
    }
    // Board 5 Panel C: Sidebar USB · READ-ONLY amber inconsistency strip with vertical padding symmetry check
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=live-usb-ro-inconsistent`);
        await page.getByText('USB · READ-ONLY', { exact: true }).waitFor();
        await page.getByText(/Write access disabled: SFS superblock declares/).waitFor();
        assert.equal(await page.getByRole('button', { name: 'Enable Read & Write…', exact: true }).count(), 0);
        const roWarnMetrics = await page.locator('.live-device-strip.live-device-warning').evaluate((strip) => {
            const sRect = strip.getBoundingClientRect();
            const heading = strip.querySelector('.live-device-strip-header strong').getBoundingClientRect();
            const last = strip.lastElementChild.getBoundingClientRect();
            return { topInset: heading.top - sRect.top, bottomInset: sRect.bottom - last.bottom };
        });
        assert(
            Math.abs(roWarnMetrics.topInset - roWarnMetrics.bottomInset) <= 2,
            `USB Read-Only inconsistency strip vertical padding must be symmetric: ${JSON.stringify(roWarnMetrics)}`,
        );
        await page.screenshot({ path: resolve(output, 'board5-sidebar-ro-inconsistent-1366.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        await page.close();
    }
    // Board 5 Panel D: Auto-opened Disk integrity dialog for container metadata & out-of-range partition blockers
    {
        const page = await browser.newPage({ viewport: { width: 1366, height: 844 } });
        const errors = [];
        page.on('pageerror', (error) => errors.push(error.message));
        await page.goto(`http://127.0.0.1:${port}/tools/layout-fixtures/device-dialog.html?mode=integrity-inconsistent`);
        const dialog = page.getByRole('dialog', { name: 'Disk integrity', exact: true });
        await dialog.waitFor();
        await dialog.getByText('Alteration is disabled for this image', { exact: true }).waitFor();
        await dialog.getByText('SFS_CONTAINER_METADATA_INVALID', { exact: true }).waitFor();
        await dialog.getByText('SFS_PARTITION_OUT_OF_RANGE', { exact: true }).waitFor();
        const integrityOverflow = await dialog.evaluate((el) => el.scrollWidth > el.clientWidth + 1);
        assert(!integrityOverflow, 'Disk integrity dialog overflowed horizontally');
        await page.screenshot({ path: resolve(output, 'board5-disk-integrity-inconsistent-1366.png'), animations: 'disabled' });
        assert.deepEqual(errors, []);
        results.push({ board: 5, passed: true });
        await page.close();
    }
} finally {
    clearTimeout(deadline);
    process.removeListener('SIGTERM', signal);
    process.removeListener('SIGINT', signal);
    await stop();
    await writeFile(
        resolve(output, 'results.json'),
        `${JSON.stringify({ serverStopped: true, browserStopped: true, results }, null, 2)}\n`,
    );
}
