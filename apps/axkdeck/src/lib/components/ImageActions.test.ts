import { fireEvent, render, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import ImageActionsHarness from '../../test/ImageActionsHarness.svelte';
import { deviceIdentity } from '../../test/deviceFixture';
import type { DeviceService, DeviceSession } from '../httpDevices';
import type { DeviceWorkflow } from '../../features/physical-devices/workflow.svelte';
import type { ImageSessionWorkflow } from '../../features/image-session/workflow.svelte';

const baseSession: DeviceSession = {
    sessionId: 'usb-1',
    candidate: {
        identity: deviceIdentity,
        id: 'cf-1',
        model: 'Generic MassStorageClass',
        serial: '000000001210',
        sizeBytes: 256_901_120,
        sectorSize: 512,
        removable: true,
        hostVolumes: [],
    },
    targets: [
        {
            id: 'disk',
            label: 'Whole disk',
            sizeBytes: 256_901_120,
            offsetBytes: 0,
            scsi: null,
            sectorSize: 512,
            readOnly: false,
            notices: [],
            recoveryConfirmationText: 'RESTORE /dev/synthetic',
        },
    ],
    writesSupported: true,
    writesAuthorized: false,
    invalidated: false,
};

describe('ImageActions live USB hardware state', () => {
    it('shows USB Device card, Eject device, and inline Enable Read & Write modal upgrading to LIVE USB · READ & WRITE', async () => {
        let currentSession = { ...baseSession };
        const service = {
            available: vi.fn(async () => true),
            inspectXml: vi.fn(),
            list: vi.fn(),
            connect: vi.fn(),
            inspectContents: vi.fn(),
            status: vi.fn(async () => currentSession),
            close: vi.fn(async () => {}),
            authorize: vi.fn(async () => {
                currentSession = { ...baseSession, writesAuthorized: true };
            }),
            recover: vi.fn(),
            operations: vi.fn(),
        } satisfies DeviceService;
        const location = {
            kind: 'device' as const,
            reference: { sessionId: 'usb-1', targetId: 'disk' },
            displayName: 'Generic MassStorageClass (000000001210) · Whole disk',
        };
        const images = {
            location,
            imageFormat: 'sfs',
            refresh: vi.fn(async () => {}),
            setStatus: vi.fn(),
        } as unknown as ImageSessionWorkflow;

        let workflow: DeviceWorkflow | undefined;
        const view = render(ImageActionsHarness, {
            service,
            images,
            image: location,
            onready: (value) => {
                workflow = value;
            },
        });
        await workflow!.live.sync(location);

        expect(view.getByText('USB Device')).toBeTruthy();
        expect(view.getByRole('button', { name: 'Eject device' })).toBeTruthy();
        expect(view.getByText('USB · READ-ONLY')).toBeTruthy();

        await fireEvent.click(view.getByRole('button', { name: 'Enable Read & Write…' }));
        const modal = view.getByRole('dialog', { name: 'Enable Read & Write on physical device' });
        const scoped = within(modal);
        expect(document.activeElement).toBe(scoped.getByRole('button', { name: 'Cancel' }));
        const enableButton = scoped.getByRole('button', { name: 'Enable Read & Write' }) as HTMLButtonElement;
        expect(enableButton.disabled).toBe(true);
        await fireEvent.click(scoped.getByRole('checkbox'));
        expect(enableButton.disabled).toBe(false);
        await fireEvent.click(enableButton);

        await waitFor(() => expect(view.getByText('LIVE USB · READ & WRITE')).toBeTruthy());
        expect(service.authorize).toHaveBeenCalledWith('usb-1', 'disk', expect.any(Function));
        expect(images.refresh).toHaveBeenCalledOnce();
        expect(view.queryByRole('button', { name: 'Enable Read & Write…' })).toBeNull();
    });
});
