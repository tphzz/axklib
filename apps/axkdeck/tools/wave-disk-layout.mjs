import assert from 'node:assert/strict';
import {mkdir} from 'node:fs/promises';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {createServer} from 'vite';

const {chromium} = await import(process.env.PLAYWRIGHT_MODULE ? pathToFileURL(process.env.PLAYWRIGHT_MODULE).href : 'playwright');
const output = resolve(process.argv[2]);
await mkdir(output, {recursive:true});
const server = await createServer({server:{host:'127.0.0.1',port:0}});
let browser;
try {
    await server.listen();
    const baseUrl = `http://127.0.0.1:${server.httpServer.address().port}/tools/layout-fixtures/wave-disk.html`;
    browser = await chromium.launch({headless:true,executablePath:process.env.CHROMIUM_PATH});
    for (const width of [1366, 640, 390]) {
        const page = await browser.newPage({viewport:{width,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(baseUrl);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('status').filter({hasText:'Ready'}).waitFor();
        const primary = dialog.getByRole('button',{name:'Create disk image'});
        assert(await primary.isEnabled());
        const bounds = await dialog.boundingBox(), footer = await primary.boundingBox();
        assert(bounds.x >= 0 && bounds.x + bounds.width <= width);
        assert(footer.y >= bounds.y && footer.y + footer.height <= bounds.y + bounds.height);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({path:resolve(output,`wave-disk-${width}.png`)});
        const checkbox = dialog.getByRole('checkbox',{name:/Piano Low/});
        await checkbox.focus();
        await page.keyboard.press('Space');
        assert(!await checkbox.isChecked());
        assert(!await primary.isEnabled());
        await page.keyboard.press('Space');
        await dialog.getByRole('status').filter({hasText:'Ready'}).waitFor();
        await dialog.getByRole('button',{name:'Strict'}).click();
        await dialog.getByRole('status').filter({hasText:'blocked'}).waitFor();
        assert(!await primary.isEnabled());
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(`Verified keyboard selection, strict blocker and dialog bounds at ${width}px`);
    }

    // Auto-switched Wave disk set with blocked wave (matches canonical 564:214)
    {
        const page = await browser.newPage({viewport:{width:1366,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=auto-switch-blocked`);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('note').filter({hasText:'Switched automatically to Wave disk set'}).waitFor();
        const uncheck = dialog.getByRole('button',{name:'Uncheck blocked (1)'});
        await uncheck.waitFor();
        const primary = dialog.getByRole('button',{name:'Create disk set'});
        assert(!await primary.isEnabled());
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({path:resolve(output,'wave-disk-auto-switch-blocked-1366.png')});
        await uncheck.click();
        await dialog.getByRole('status').filter({hasText:'Choose an output folder'}).waitFor();
        await dialog.getByRole('button',{name:'Browse...'}).click();
        await dialog.getByRole('status').filter({hasText:'Ready · 3 disk images to create'}).waitFor();
        assert(await primary.isEnabled());
        assert.deepEqual(errors,[]);
        await page.close();
        console.log('Verified auto-switch disk set, blocked row cue and Uncheck blocked recovery at 1366px');
    }

    // Ready 3-disk Wave disk set (matches canonical 564:298)
    {
        const page = await browser.newPage({viewport:{width:1366,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=disk-set-ready`);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('status').filter({hasText:'Ready · 3 disk images to create'}).waitFor();
        await dialog.getByRole('list',{name:'Planned floppy disks'}).waitFor();
        await page.screenshot({path:resolve(output,'wave-disk-set-ready-1366.png')});
        await dialog.getByRole('tab',{name:'Planned output'}).click();
        await dialog.getByText('DISK03.IMG').first().waitFor();
        await page.screenshot({path:resolve(output,'wave-disk-set-planned-1366.png')});
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        assert.deepEqual(errors,[]);
        await page.close();
        console.log('Verified 3-disk Wave disk set Review and Planned output at 1366px');
    }

    // Narrow 760px Download mode (matches canonical 564:397)
    {
        const page = await browser.newPage({viewport:{width:760,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=disk-set-ready&delivery=download`);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('status').filter({hasText:'Ready · 3 disk images to create'}).waitFor();
        await dialog.getByRole('tab',{name:'Review'}).click();
        await dialog.getByRole('list',{name:'Planned floppy disks'}).waitFor();
        const primary = dialog.getByRole('button',{name:'Create disk set'});
        assert(await primary.isEnabled());
        const bounds = await dialog.boundingBox(), footer = await primary.boundingBox();
        assert(bounds.x >= 0 && bounds.x + bounds.width <= 760);
        assert(footer.y >= bounds.y && footer.y + footer.height <= bounds.y + bounds.height);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({path:resolve(output,'wave-disk-set-narrow-760.png')});
        assert.deepEqual(errors,[]);
        await page.close();
        console.log('Verified narrow 760px Wave disk set Download mode');
    }

    // Interface scale 125% and 150% + manual single-disk overflow & zero-selection states
    for (const zoom of [1.25, 1.5]) {
        const page = await browser.newPage({viewport:{width:1366,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=disk-set-ready`);
        await page.evaluate((z) => { document.documentElement.style.zoom = String(z); }, zoom);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('status').filter({hasText:'Ready · 3 disk images to create'}).waitFor();
        const primary = dialog.getByRole('button',{name:'Create disk set'});
        assert(await primary.isEnabled());
        const bounds = await dialog.boundingBox(), footer = await primary.boundingBox();
        assert(bounds.x >= 0 && bounds.x + bounds.width <= 1366 + 1);
        assert(footer.y >= bounds.y && footer.y + footer.height <= bounds.y + bounds.height + 1);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({path:resolve(output,`wave-disk-set-${Math.round(zoom * 100)}.png`)});
        if (zoom === 1.25) {
            // Manual single-disk override shows Source: Selection (not Disk set)
            await dialog.getByRole('combobox',{name:'Target format'}).click();
            await page.getByRole('option',{name:'TX16W · Yamaha Wave disk',exact:true}).click();
            await dialog.getByText(/Source: Selection · disk-space/).waitFor();
            // Zero-selection clears blockers and asks user to select Waves
            await dialog.getByRole('checkbox',{name:'All Waves in volume'}).click();
            await dialog.getByRole('status').filter({hasText:'Select Waves to convert'}).waitFor();
        }
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(`Verified ${Math.round(zoom * 100)}% interface scale bounds and states`);
    }

    // Forced-colors active + narrow 390px long blocked wave name wrapping
    {
        const page = await browser.newPage({viewport:{width:1366,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.emulateMedia({forcedColors:'active'});
        await page.goto(`${baseUrl}?mode=auto-switch-blocked`);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('note').filter({hasText:'Switched automatically'}).waitFor();
        await page.screenshot({path:resolve(output,'wave-disk-forced-colors-1366.png')});
        assert.deepEqual(errors,[]);
        await page.close();
        console.log('Verified forced-colors rendering at 1366px');
    }
    {
        const page = await browser.newPage({viewport:{width:390,height:844}});
        page.setDefaultTimeout(8000);
        const errors = [];
        page.on('pageerror', err => errors.push(err.message));
        await page.goto(`${baseUrl}?mode=auto-switch-blocked-long`);
        const dialog = page.getByRole('dialog',{name:'Convert'});
        await dialog.getByRole('button',{name:'Uncheck blocked (1)'}).waitFor();
        const blockedRow = dialog.locator('.row-blocked .row-name');
        await blockedRow.scrollIntoViewIfNeeded();
        const nameWidth = await blockedRow.boundingBox();
        assert(nameWidth && nameWidth.width >= 75, `Blocked wave name width ${nameWidth?.width} too narrow`);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
        await page.screenshot({path:resolve(output,'wave-disk-blocked-narrow-390.png')});
        await dialog.getByRole('tab',{name:'Planned output'}).click();
        await dialog.getByText('DISK01.IMG').first().waitFor();
        const diskBox = await dialog.getByText('DISK01.IMG').first().boundingBox();
        assert(diskBox && diskBox.height <= 24, `DISK01.IMG wrapped across lines (height=${diskBox?.height})`);
        assert.deepEqual(errors,[]);
        await page.close();
        console.log('Verified narrow 390px blocked long-name row and unwrapped DISK01.IMG');
    }
} finally {
    await browser?.close();
    await server.close();
}
