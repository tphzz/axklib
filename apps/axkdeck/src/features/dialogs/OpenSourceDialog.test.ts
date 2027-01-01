import { deviceIdentity } from '../../test/deviceFixture';
import { openSelect, selectValue } from '../../test/selectControl';
import { fireEvent, render, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import OpenSourceHarness from '../../test/OpenSourceHarness.svelte';
import { storagePickerFixture } from '../../test/storagePickerFixture';
import type { DeviceCandidate, DeviceContentInspection, DeviceService, DeviceSession } from '../../lib/httpDevices';

function fixture() {
    const transport = storagePickerFixture();
    const candidate: DeviceCandidate = {
        identity: deviceIdentity,
        id: 'test',
        model: 'USB test',
        serial: 'unit-only',
        sizeBytes: 1024,
        sectorSize: 512,
        removable: true,
        hostVolumes: [],
    };
    const service = {
        available: vi.fn(async () => true),
        list: vi.fn(async () => ({
            devices: [
                candidate,
                { ...candidate, id: 'large', model: 'Large card', sizeBytes: 32_000_000_000, removable: true },
            ],
            writesSupported: true,
        })),
        inspectXml: vi.fn(async () => ({
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: '0',
                    label: 'SCSI ID 0',
                    enabled: true,
                    eligible: true,
                    sizeBytes: 1024,
                    sectorSize: 512,
                    readOnly: false,
                    notices: [] as string[],
                },
            ],
        })),
        connect: vi.fn(async (_id, layout): Promise<DeviceSession> => ({
            sessionId: 'owned',
            candidate,
            targets: [
                {
                    id: layout === 'SCSI2SD_XML' ? '0' : 'disk',
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    label: 'Disk',
                    sizeBytes: 1024,
                    offsetBytes: 0,
                    scsi: null,
                    sectorSize: 512,
                    readOnly: false,
                    notices: [],
                },
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        })),
        inspectContents: vi.fn(async (sessionId, targetId): Promise<DeviceContentInspection> => ({
            sessionId,
            targetId,
            openable: true,
            writable: true,
            detectedFormat: 'Yamaha SFS',
            summary: 'Yamaha SFS · 1 partition: PART A (2 volumes)',
            partitions: [{ index: 0, name: 'PART A', volumeCount: 2, volumeNames: ['VOL_PIANO', 'VOL_DRUMS'] }],
            warnings: [],
        })),
        close: vi.fn(),
        status: vi.fn(async (): Promise<DeviceSession> => ({
            sessionId: 'owned',
            candidate,
            targets: [
                {
                    id: 'disk',
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    label: 'Disk',
                    sizeBytes: 1024,
                    offsetBytes: 0,
                    scsi: null,
                    sectorSize: 512,
                    readOnly: false,
                    notices: [],
                },
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        })),
        authorize: vi.fn(),
        recover: vi.fn(),
        operations: vi.fn(),
    } satisfies DeviceService;
    return { transport, service };
}
describe('Open dialog', () => {
    it('retains immediate image source membership when switching Open tabs', async () => {
        const { transport, service } = fixture();
        const view = render(OpenSourceHarness, { transport, service });
        await fireEvent.click(await view.findByRole('option', { name: /Yamaha images/ }));
        await fireEvent.click(await view.findByRole('option', { name: /Disk02.hds/ }));
        await fireEvent.click(view.getByRole('tab', { name: 'Device' }));
        await fireEvent.click(view.getByRole('tab', { name: 'Image' }));
        expect(view.getByRole('option', { name: /Disk02.hds/ }).getAttribute('aria-selected')).toBe('true');
        const sources = within(view.getByRole('region', { name: 'Source set' }));
        expect(sources.getAllByRole('button')).toHaveLength(1);
        await fireEvent.click(sources.getByRole('button', { name: /Remove .*Disk02.hds/ }));
        expect(view.getByRole('option', { name: /Disk02.hds/ }).getAttribute('aria-selected')).toBe('false');
        expect(view.getByRole('button', { name: 'Open' })).toHaveProperty('disabled', true);
    });

    it('uses the shared dark field styling for every device and target selector', () => {
        const { transport, service } = fixture();
        const view = render(OpenSourceHarness, { transport, service });
        const selects = [...view.container.querySelectorAll('[role="combobox"]')];
        expect(selects).toHaveLength(5);
        for (const select of selects) expect(select.classList.contains('select-control')).toBe(true);
    });

    it('offers write access immediately and authorizes it as part of Open', async () => {
        const { transport, service } = fixture();
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport, service, oncancel });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'test');
        const writeAccess = view.getByRole('button', { name: 'Read & write' });
        const open = view.getByRole('button', { name: 'Open' });
        expect(writeAccess.getAttribute('aria-pressed')).toBe('true');
        expect((open as HTMLButtonElement).disabled).toBe(true);
        const acknowledgement = view.getByRole('checkbox', { name: /No sampler or other SCSI host/ });
        expect((acknowledgement as HTMLInputElement).checked).toBe(false);
        await fireEvent.click(acknowledgement);
        expect((open as HTMLButtonElement).disabled).toBe(false);
        await fireEvent.click(open);
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(service.authorize).toHaveBeenCalledWith('owned', 'disk', expect.any(Function));
        expect(view.queryByRole('dialog', { name: 'Authorize device writes' })).toBeNull();
    });

    it('allows explicit read-only browsing without an acknowledgement or write authorization', async () => {
        const { transport, service } = fixture();
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport, service, oncancel });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'test');
        await fireEvent.click(view.getByRole('button', { name: 'Read only' }));
        expect(view.queryByRole('checkbox')).toBeNull();
        await fireEvent.click(view.getByRole('button', { name: 'Open' }));
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(service.authorize).not.toHaveBeenCalled();
    });

    it('resets the acknowledgement after access changes and blocks dismissal during OS authorization', async () => {
        const { transport, service } = fixture();
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport, service, oncancel });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'test');
        await fireEvent.click(view.getByRole('checkbox'));
        await fireEvent.click(view.getByRole('button', { name: 'Read only' }));
        await fireEvent.click(view.getByRole('button', { name: 'Read & write' }));
        expect((view.getByRole('checkbox') as HTMLInputElement).checked).toBe(false);
        await fireEvent.click(view.getByRole('checkbox'));
        let finish!: () => void;
        service.authorize.mockImplementation(() => new Promise<void>((resolve) => (finish = resolve)));
        await fireEvent.click(view.getByRole('button', { name: 'Open' }));
        await waitFor(() => expect(service.authorize).toHaveBeenCalledOnce());
        await fireEvent.keyDown(view.getByRole('dialog'), { key: 'Escape' });
        await fireEvent.click(view.container.querySelector('.dialog-backdrop')!);
        expect((view.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(true);
        expect(oncancel).not.toHaveBeenCalled();
        finish();
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
    });

    it('retains permission failures in Open and permits an explicit read-only retry', async () => {
        const { transport, service } = fixture();
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport, service, oncancel });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'test');
        await fireEvent.click(view.getByRole('checkbox'));
        service.authorize.mockRejectedValue(new Error('Permission declined'));
        await fireEvent.click(view.getByRole('button', { name: 'Open' }));
        await within(view.getByRole('tabpanel')).findByText('Permission declined');
        expect(oncancel).not.toHaveBeenCalled();
        await waitFor(() => expect(service.close).toHaveBeenCalledWith('owned'));
        await fireEvent.click(view.getByRole('button', { name: 'Read only' }));
        await fireEvent.click(view.getByRole('button', { name: 'Open' }));
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(service.authorize).toHaveBeenCalledOnce();
    });

    it('explains a disabled write option on unsupported platforms', async () => {
        const { transport, service } = fixture();
        service.list.mockResolvedValue({ devices: [], writesSupported: false });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const writeAccess = view.getByRole('button', { name: 'Read & write' }) as HTMLButtonElement;
        await waitFor(() => expect(writeAccess.disabled).toBe(true));
        expect(view.getByRole('button', { name: 'Read only' }).getAttribute('aria-pressed')).toBe('true');
        expect(within(view.getByRole('tabpanel')).getByText('Writing is unavailable on this platform.')).toBeTruthy();
        expect(writeAccess.getAttribute('aria-describedby')).toBe('open-access-reason-Device');
    });

    it('defaults to Image, keeps tab order, preserves browsing across tabs and leaves other pickers alone', async () => {
        const { transport, service } = fixture();
        const view = render(OpenSourceHarness, { transport, service });
        expect(view.getAllByRole('tab').map((tab) => tab.textContent)).toEqual([
            'Image',
            'Device',
            'SCSI2SDv6',
            'SCSI2SD XML',
        ]);
        await fireEvent.click(await view.findByText('Yamaha images'));
        await waitFor(() => expect(view.getByRole('button', { name: 'Add current folder' })).toBeTruthy());
        expect(service.list).not.toHaveBeenCalled();
        const device = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((device as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(device);
        await waitFor(() => expect(service.list).toHaveBeenCalledOnce());
        expect((view.getByRole('combobox', { name: 'Device' }) as HTMLButtonElement).value).toBe('');
        await openSelect(view.getByRole('combobox', { name: 'Device' }));
        expect(view.getByRole('option', { name: /Large card/ })).toBeTruthy();
        await fireEvent.keyDown(view.getByRole('combobox', { name: 'Device' }), { key: 'Escape' });
        await fireEvent.keyDown(device, { key: 'ArrowLeft' });
        expect(view.getByRole('tab', { name: 'Image' }).getAttribute('aria-selected')).toBe('true');
        expect(view.getByRole('button', { name: 'Add current folder' })).toBeTruthy();
    });
    it('keeps device tabs disabled with an accessible reason without a local backend', async () => {
        const view = render(OpenSourceHarness, { transport: storagePickerFixture() });
        const device = view.getByRole('tab', { name: 'Device' });
        expect((device as HTMLButtonElement).disabled).toBe(true);
        expect(device.getAttribute('aria-describedby')).toBe('open-device-unavailable');
        expect(view.getByText('Device access requires the local desktop backend.')).toBeTruthy();
    });
    it('validates XML before enabling the card selector and requires an explicit SCSI target', async () => {
        const { transport, service } = fixture();
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SD XML' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        expect((view.getByRole('combobox', { name: 'Device' }) as HTMLButtonElement).disabled).toBe(true);
        expect(service.list).not.toHaveBeenCalled();
        const file = { name: 'test.xml', size: 4, text: async () => 'xml' };
        await fireEvent.change(view.getByLabelText('Configuration XML'), { target: { files: [file] } });
        await waitFor(() => expect(service.inspectXml).toHaveBeenCalledWith('xml'));
        await waitFor(() => expect(service.list).toHaveBeenCalledOnce());
        await openSelect(view.getByRole('combobox', { name: 'Device' }));
        expect(view.getByRole('option', { name: /Large card/ })).toBeTruthy();
        expect((view.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).value).toBe('');
        expect((view.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(true);
    });
    it('dismisses with Escape and outside click through the same cancellation path', async () => {
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport: storagePickerFixture(), oncancel });
        await fireEvent.keyDown(view.getByRole('dialog'), { key: 'Escape' });
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        view.unmount();
        const second = render(OpenSourceHarness, { transport: storagePickerFixture(), oncancel });
        await fireEvent.click(second.container.querySelector('.dialog-backdrop')!);
        await waitFor(() => expect(oncancel).toHaveBeenCalledTimes(2));
    });
    it('automatically previews the selected V6 carrier, displays exact metadata and keeps optical access read-only', async () => {
        const { transport, service } = fixture();
        const connection: DeviceSession = {
            sessionId: 'v6-preview',
            candidate: {
                identity: deviceIdentity,
                id: 'large',
                model: 'Large card',
                serial: 'unit-only',
                sizeBytes: 32_000_000_000,
                sectorSize: 512,
                removable: true,
                hostVolumes: [],
            },
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: '2',
                    label: 'SCSI ID 2',
                    sizeBytes: 2048000,
                    offsetBytes: 1536000,
                    sectorSize: 2048,
                    readOnly: true,
                    notices: [],
                    scsi: {
                        id: 2,
                        deviceType: 'OPTICAL',
                        vendor: 'codesrc',
                        product: 'CD-ROM',
                        revision: '6.0',
                        serial: 'target-2',
                    },
                },
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        };
        service.connect.mockResolvedValue(connection);
        service.status.mockResolvedValue(connection);
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SDv6' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        expect(service.connect).not.toHaveBeenCalled();
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'large');
        await waitFor(() =>
            expect((view.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).disabled).toBe(false),
        );
        await openSelect(view.getByRole('combobox', { name: 'SCSI target' }));
        expect(view.getByRole('option', { name: /SCSI ID 2 \/ CD-ROM.*\[1536000, 3584000\)/ })).toBeTruthy();
        expect(service.connect).toHaveBeenCalledWith('large', 'SCSI2SD_V6', undefined, expect.any(Function));
        expect((view.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(true);
        await selectValue(view.getByRole('combobox', { name: 'SCSI target' }), '2');
        const details = within(view.getByLabelText('Configured target details'));
        expect(details.getByText('3584000')).toBeTruthy();
        expect(details.getByText('2048 B')).toBeTruthy();
        expect(details.getByText('codesrc CD-ROM')).toBeTruthy();
        expect(details.getByText('6.0 / target-2')).toBeTruthy();
        expect((view.getByRole('button', { name: 'Read & write' }) as HTMLButtonElement).disabled).toBe(true);
        expect((view.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(false);
        await fireEvent.click(view.getByRole('button', { name: 'Refresh devices' }));
        await waitFor(() => expect(service.status).toHaveBeenCalledOnce());
        expect((view.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).value).toBe('2');
        await fireEvent.click(view.getByRole('button', { name: 'Cancel' }));
        await waitFor(() => expect(service.close).toHaveBeenCalledWith('v6-preview'));
        expect(service.authorize).not.toHaveBeenCalled();
    });
    it('shows invalid configuration failures without stale targets or automatic authorization', async () => {
        const { transport, service } = fixture();
        service.connect.mockRejectedValue(new Error('The SCSI2SDv6 configuration has invalid target geometry.'));
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SDv6' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        await selectValue(view.getByRole('combobox', { name: 'Device' }), 'test');
        await within(view.getByRole('tabpanel')).findByText(/invalid target geometry/);
        const targets = view.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement;
        expect(targets.disabled).toBe(true);
        expect(targets.textContent?.trim()).toBe('Select a configured target');
        expect((view.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(true);
        expect(service.authorize).not.toHaveBeenCalled();
    });

    it('hides mounted exFAT USB drives by default and reveals them with caution via Show all USB drives', async () => {
        const { transport, service } = fixture();
        service.list.mockResolvedValue({
            devices: [
                {
                    identity: deviceIdentity,
                    id: 'cf',
                    model: 'Generic MassStorageClass',
                    serial: '000000001210',
                    sizeBytes: 256_901_120,
                    sectorSize: 512,
                    removable: true,
                    hostVolumes: [],
                },
                {
                    identity: { ...deviceIdentity, devicePath: '\\\\.\\PhysicalDrive4' },
                    id: 'thumb',
                    model: 'Samsung Flash Drive FIT',
                    serial: 'AA00000000000489',
                    sizeBytes: 128_320_801_792,
                    sectorSize: 512,
                    removable: true,
                    hostVolumes: [
                        {
                            device: '/dev/sdb1',
                            mountPoint: '/media/usb/USB_BACKUP',
                            filesystem: 'exFAT',
                            label: 'USB_BACKUP',
                            mounted: true,
                        },
                    ],
                },
            ],
            writesSupported: true,
        });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await panel.findByText('1 mounted or OS-formatted USB drive hidden');

        await openSelect(panel.getByRole('combobox', { name: 'Device' }));
        expect(view.queryByRole('option', { name: /Samsung Flash Drive FIT/ })).toBeNull();
        expect(view.getByRole('option', { name: /Generic MassStorageClass/ })).toBeTruthy();
        await fireEvent.keyDown(panel.getByRole('combobox', { name: 'Device' }), { key: 'Escape' });

        await fireEvent.click(panel.getByRole('checkbox', { name: 'Show all USB drives' }));
        expect(panel.getByText('Showing 1 mounted or OS-formatted USB drive')).toBeTruthy();
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'thumb');
        expect(panel.getByText(/currently mounted by the operating system/)).toBeTruthy();
        expect(
            within(panel.getByLabelText('Device identity')).getByText(/\/media\/usb\/USB_BACKUP \("USB_BACKUP"\)/),
        ).toBeTruthy();
        expect(service.connect).not.toHaveBeenCalled();
    });

    it('inspects a selected device read-only on explicit Inspect click and reuses the session on Open', async () => {
        const { transport, service } = fixture();
        const oncancel = vi.fn();
        const view = render(OpenSourceHarness, { transport, service, oncancel });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'test');
        expect(service.connect).not.toHaveBeenCalled();

        await fireEvent.click(panel.getByRole('button', { name: 'Inspect' }));
        expect(await panel.findByText('PART A')).toBeTruthy();
        expect(service.inspectContents).toHaveBeenCalledWith('owned', 'disk', expect.any(Function));
        expect(panel.getByText(/VOL_PIANO, VOL_DRUMS/)).toBeTruthy();

        await fireEvent.click(panel.getByRole('button', { name: 'Read only' }));
        await fireEvent.click(panel.getByRole('button', { name: 'Open' }));
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(service.connect).toHaveBeenCalledTimes(1);
        expect(service.status).toHaveBeenCalledWith('owned');
    });

    it('renders Inspect on SCSI2SDv6 and disables Open on Damaged Yamaha SFS without losing target selection', async () => {
        const { transport, service } = fixture();
        service.connect.mockResolvedValue({
            sessionId: 'v6-preview',
            candidate: {
                identity: deviceIdentity,
                id: 'large',
                model: 'Large card',
                serial: 'unit-only',
                sizeBytes: 32_000_000_000,
                sectorSize: 512,
                removable: true,
                hostVolumes: [],
            },
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: '0',
                    label: 'SCSI ID 0',
                    sizeBytes: 2_000_000_000,
                    offsetBytes: 0,
                    sectorSize: 512,
                    readOnly: false,
                    notices: [],
                    scsi: null,
                },
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        });
        service.inspectContents.mockResolvedValueOnce({
            sessionId: 'v6-preview',
            targetId: '0',
            openable: false,
            writable: false,
            detectedFormat: 'Damaged Yamaha SFS',
            summary: 'Found a Yamaha SFS header, but its >8 GiB declaration is damaged.',
            partitions: [],
            warnings: [],
        });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SDv6' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'large');
        await waitFor(() =>
            expect((panel.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).disabled).toBe(false),
        );
        expect((panel.getByRole('button', { name: 'Inspect' }) as HTMLButtonElement).disabled).toBe(true);
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target' }), '0');
        await fireEvent.click(panel.getByRole('button', { name: 'Read only' }));
        expect((panel.getByRole('button', { name: 'Inspect' }) as HTMLButtonElement).disabled).toBe(false);

        await fireEvent.click(panel.getByRole('button', { name: 'Inspect' }));
        expect(await panel.findByText('Damaged Yamaha SFS')).toBeTruthy();
        expect(panel.getByText('Not openable')).toBeTruthy();
        expect((panel.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(true);
        expect(service.close).not.toHaveBeenCalled();
    });

    it('shows amber read-only warning card and disables Read & write when SFS target has inconsistencies', async () => {
        const { transport, service } = fixture();
        service.connect.mockResolvedValue({
            sessionId: 'v6-preview',
            candidate: {
                identity: deviceIdentity,
                id: 'large',
                model: 'Large card',
                serial: 'unit-only',
                sizeBytes: 32_000_000_000,
                sectorSize: 512,
                removable: true,
                hostVolumes: [],
            },
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: '1',
                    label: 'SCSI ID 1',
                    sizeBytes: 2_147_483_136,
                    offsetBytes: 2_147_483_136,
                    sectorSize: 512,
                    readOnly: false,
                    notices: [],
                    scsi: null,
                },
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        });
        service.inspectContents.mockResolvedValueOnce({
            sessionId: 'v6-preview',
            targetId: '1',
            openable: true,
            writable: false,
            detectedFormat: 'Yamaha SFS',
            summary: 'Yamaha SFS · 1 partition: New Partition (0 volumes)',
            partitions: [{ index: 0, name: 'New Partition', volumeCount: 0, volumeNames: [] }],
            warnings: [
                'SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media.',
                'Partition 1 extends beyond the input image (ends at sector 4194304, media has 4194303 sectors).',
            ],
        });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SDv6' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'large');
        await waitFor(() =>
            expect((panel.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).disabled).toBe(false),
        );
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target' }), '1');

        const inspectButton = panel.getByRole('button', { name: 'Inspect' }) as HTMLButtonElement;
        inspectButton.focus();
        await fireEvent.click(inspectButton);
        expect(await panel.findByText('Read-only · inconsistencies detected')).toBeTruthy();
        expect(panel.getByText('New Partition')).toBeTruthy();
        expect(panel.getByText(/SFS superblock declares 8388608 sectors/)).toBeTruthy();
        expect(panel.getByText(/Partition 1 extends beyond the input image/)).toBeTruthy();
        expect((panel.getByRole('button', { name: 'Read & write' }) as HTMLButtonElement).disabled).toBe(true);
        expect((panel.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(false);
        await waitFor(() => expect(document.activeElement).toBe(inspectButton));
    });

    it('renders role=alert on direct SCSI2SDv6 Read & write rejection and keeps Read-only Open enabled', async () => {
        const { transport, service } = fixture();
        let rejected = false;
        const baseTarget = {
            recoveryConfirmationText: 'RESTORE /dev/synthetic',
            id: '1',
            label: 'SCSI ID 1',
            sizeBytes: 2_147_483_136,
            offsetBytes: 2_147_483_136,
            sectorSize: 512,
            readOnly: false,
            notices: [] as string[],
            scsi: null,
        };
        const candidate = {
            identity: deviceIdentity,
            id: 'large',
            model: 'Large card',
            serial: 'unit-only',
            sizeBytes: 32_000_000_000,
            sectorSize: 512,
            removable: true,
            hostVolumes: [],
        };
        service.list.mockResolvedValue({ devices: [candidate], writesSupported: true });
        service.connect.mockResolvedValue({
            sessionId: 'v6-preview',
            candidate,
            targets: [baseTarget],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        });
        service.status.mockImplementation(async () => ({
            sessionId: 'v6-preview',
            candidate,
            targets: [
                rejected
                    ? {
                          ...baseTarget,
                          readOnly: true,
                          notices: ['Read-only: SFS superblock declares 8388608 sectors.'],
                      }
                    : baseTarget,
            ],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        }));
        service.authorize.mockImplementationOnce(async () => {
            rejected = true;
            throw new Error(
                'Write access is unavailable for this target: SFS superblock declares 8388608 sectors. Select Read only to inspect or export surviving partitions.',
            );
        });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'SCSI2SDv6' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'large');
        await waitFor(() =>
            expect((panel.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).disabled).toBe(false),
        );
        await selectValue(panel.getByRole('combobox', { name: 'SCSI target' }), '1');
        await fireEvent.click(panel.getByRole('checkbox'));
        await fireEvent.click(panel.getByRole('button', { name: 'Open' }));

        const alert = await panel.findByRole('alert');
        expect(alert.textContent).toContain('Write access is unavailable for this target');
        await waitFor(() =>
            expect((panel.getByRole('combobox', { name: 'SCSI target' }) as HTMLButtonElement).disabled).toBe(false),
        );
        expect((panel.getByRole('button', { name: 'Read & write' }) as HTMLButtonElement).disabled).toBe(true);
        expect((panel.getByRole('button', { name: 'Open' }) as HTMLButtonElement).disabled).toBe(false);
    });

    it('deduplicates zero-partition summary against warnings and sets status on Device unopenable inspection', async () => {
        const { transport, service } = fixture();
        service.inspectContents.mockResolvedValueOnce({
            sessionId: 'device-1',
            targetId: 'disk',
            openable: false,
            writable: false,
            detectedFormat: 'Damaged Yamaha SFS',
            summary: 'Partition 0 extends beyond the input image.',
            partitions: [],
            warnings: ['Partition 0 extends beyond the input image.', 'SFS superblock declares 8388608 sectors.'],
        });
        const view = render(OpenSourceHarness, { transport, service });
        const tab = view.getByRole('tab', { name: 'Device' });
        await waitFor(() => expect((tab as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(tab);
        const panel = within(view.getByRole('tabpanel'));
        await selectValue(panel.getByRole('combobox', { name: 'Device' }), 'test');
        await fireEvent.click(panel.getByRole('button', { name: 'Inspect' }));

        expect(await panel.findByText('Not openable')).toBeTruthy();
        expect(await panel.findByText('Device inspected · Damaged Yamaha SFS')).toBeTruthy();
        expect(panel.getAllByText('Partition 0 extends beyond the input image.')).toHaveLength(1);
        expect(panel.getByText('SFS superblock declares 8388608 sectors.')).toBeTruthy();
        expect((panel.getByRole('button', { name: 'Read & write' }) as HTMLButtonElement).disabled).toBe(true);
    });
});
