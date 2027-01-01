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

    it('shows read-only inconsistency warning and hides Enable Read & Write when target is marked read-only', async () => {
        const readOnlySession: DeviceSession = {
            ...baseSession,
            targets: [
                {
                    ...baseSession.targets[0]!,
                    readOnly: true,
                    notices: ['Read-only: Partition 1 extends beyond the input image.'],
                },
            ],
        };
        const service = {
            available: vi.fn(async () => true),
            inspectXml: vi.fn(),
            list: vi.fn(),
            connect: vi.fn(),
            inspectContents: vi.fn(),
            status: vi.fn(async () => readOnlySession),
            close: vi.fn(async () => {}),
            authorize: vi.fn(),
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

        expect(view.getByText('USB · READ-ONLY')).toBeTruthy();
        expect(
            view.getByText(
                'Write access disabled: Partition 1 extends beyond the input image. Open Disk integrity for details.',
            ),
        ).toBeTruthy();
        expect(view.queryByRole('button', { name: 'Enable Read & Write…' })).toBeNull();
    });

    it('omits Disk integrity prompt for non-SFS read-only layout notices when no integrity issues exist', async () => {
        const layoutOnlySession: DeviceSession = {
            ...baseSession,
            targets: [
                {
                    ...baseSession.targets[0]!,
                    id: '0',
                    label: 'SCSI ID 0',
                    readOnly: true,
                    notices: ['Read-only: layout is not confirmed by the card’s primary V6 configuration.'],
                },
            ],
        };
        const service = {
            available: vi.fn(async () => true),
            inspectXml: vi.fn(),
            list: vi.fn(),
            connect: vi.fn(),
            inspectContents: vi.fn(),
            status: vi.fn(async () => layoutOnlySession),
            close: vi.fn(async () => {}),
            authorize: vi.fn(),
            recover: vi.fn(),
            operations: vi.fn(),
        } satisfies DeviceService;
        const location = {
            kind: 'device' as const,
            reference: { sessionId: 'usb-1', targetId: '0' },
            displayName: 'Generic MassStorageClass (000000001210) · SCSI ID 0',
        };
        const images = {
            location,
            imageFormat: 'sfs',
            integrityIssues: [],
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

        expect(
            view.getByText('Write access disabled: layout is not confirmed by the card’s primary V6 configuration.'),
        ).toBeTruthy();
        expect(view.queryByText(/Open Disk integrity for details/)).toBeNull();
    });

    it('exposes Read device to image, Write image to device, and live Back up to image when imaging is available', async () => {
        const service = {
            imaging: {
                available: vi.fn(async () => true),
                inspectBackup: vi.fn(async () => ({
                    sessionId: 'usb-1',
                    targetId: 'disk',
                    candidate: baseSession.candidate,
                    target: baseSession.targets[0]!,
                    sfsExtent: { available: false, validated: false, reason: 'Raw' },
                    rawExtent: { sizeBytes: 256_901_120, sectorCount: 501760, sectorSize: 512 },
                    recommendedScope: 'FULL_RAW' as const,
                    mountedVolumes: [],
                    warnings: [],
                })),
                startWorkspaceBackup: vi.fn(),
                startLocalBackup: vi.fn(),
                inspectWorkspaceWrite: vi.fn(),
                inspectLocalWrite: vi.fn(),
                planWrite: vi.fn(),
                startWrite: vi.fn(),
                wait: vi.fn(),
                status: vi.fn(),
                cancel: vi.fn(),
                resolveWrite: vi.fn(),
            },
            available: vi.fn(async () => true),
            inspectXml: vi.fn(),
            list: vi.fn(async () => ({ devices: [baseSession.candidate], writesSupported: true })),
            connect: vi.fn(),
            inspectContents: vi.fn(),
            status: vi.fn(async () => baseSession),
            close: vi.fn(async () => {}),
            authorize: vi.fn(),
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
            activeLocation: location,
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

        await fireEvent.click(view.getByRole('button', { name: 'Image options' }));
        expect(view.getByRole('menuitem', { name: /Read device to image/ })).toBeTruthy();
        expect(view.getByRole('menuitem', { name: /Write image to device/ })).toBeTruthy();

        await fireEvent.click(view.getByRole('button', { name: 'Back up to image…' }));
        await waitFor(() => expect(workflow!.backup.visible).toBe(true));
        expect(service.connect).not.toHaveBeenCalled();
        expect(workflow!.backup.selection.borrowedSession).toBe(true);
    });
});
