import { fireEvent, render, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import DeviceWriteDialog from './DeviceWriteDialog.svelte';
import { DeviceWorkflow } from './workflow.svelte';
import { DeviceWriteImageWorkflow } from './writeImageWorkflow.svelte';
import { deviceIdentity } from '../../test/deviceFixture';
import type { DeviceService, DeviceSession } from '../../lib/httpDevices';
import type { DeviceImagingService, DeviceWriteImageInspection } from '../../lib/httpDeviceImaging';
import type { FileLocation } from '../../lib/storageLocations';
import type { JobState } from '../../lib/transport';
import type { PickerController } from '../dialogs/picker';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';

const targetSession: DeviceSession = {
    sessionId: 'sess-w',
    candidate: {
        identity: deviceIdentity,
        id: 'cf-w',
        model: 'CF Card',
        serial: 'WR99',
        sizeBytes: 4 * 1024 * 1024,
        sectorSize: 512,
        removable: true,
        hostVolumes: [],
    },
    targets: [
        {
            id: 'disk',
            label: 'Whole disk',
            sizeBytes: 4 * 1024 * 1024,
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

function makeInspection(blockedReasons: string[] = []): DeviceWriteImageInspection {
    return {
        inspectionToken: 'insp-1',
        sessionId: 'sess-w',
        candidate: targetSession.candidate,
        target: targetSession.targets[0]!,
        sourceImage: {
            displayName: 'backup.hds',
            sizeBytes: 2 * 1024 * 1024,
            sectorCount: 4096,
            sectorAligned: true,
            formatKind: 'VALIDATED_SFS',
            summary: 'Yamaha SFS — 1 partition',
            partitionCount: 1,
            volumeCount: 1,
        },
        contents: [],
        mountedVolumes: [],
        warnings: [],
        blockedReasons,
        complete: true,
        writeBytes: 2 * 1024 * 1024,
        unusedTailBytes: 2 * 1024 * 1024,
        confirmationText: 'WRITE /dev/synthetic',
    };
}

const sourceFile: FileLocation = {
    kind: 'server-file',
    reference: { rootId: 'ws', relativePath: 'backup.hds' },
    displayName: 'Workspace/backup.hds',
};

function createFixture(options: { writesAvailable?: boolean; openDevice?: boolean; blockedReasons?: string[] } = {}) {
    const writesAvailable = options.writesAvailable ?? true;
    const inspection = makeInspection(options.blockedReasons ?? []);

    const imaging = {
        available: vi.fn(async () => true),
        inspectBackup: vi.fn(),
        startWorkspaceBackup: vi.fn(),
        startLocalBackup: vi.fn(),
        inspectWorkspaceWrite: vi.fn(async () => inspection),
        inspectLocalWrite: vi.fn(),
        planWrite: vi.fn(async () => ({
            planToken: 'plan-1',
            inspection,
            verifyReadback: true,
            nonJournaledWarning: true as const,
            expiresInSeconds: 900 as const,
        })),
        startWrite: vi.fn(async () => ({
            jobId: 77,
            serverJobId: 'job-77',
            kind: 'devices.write_image.start',
            status: 'running' as const,
            progress: { phase: 0, completed: 0, total: 2 * 1024 * 1024, label: 'Writing raw image' },
        })),
        wait: vi.fn(async (): Promise<JobState> => ({
            jobId: 77,
            serverJobId: 'job-77',
            kind: 'devices.write_image.start',
            status: 'completed',
            result: {
                operationId: 'op-77',
                sessionId: 'sess-w',
                targetId: 'disk',
                bytesWritten: 2 * 1024 * 1024,
                sectorCount: 4096,
                sectorSize: 512,
                unusedTailBytes: 2 * 1024 * 1024,
                sha256: 'b'.repeat(64),
                verified: true,
                verificationCancelled: false,
                durationMs: 250,
            },
        })),
        status: vi.fn(),
        cancel: vi.fn(async () => {}),
        resolveWrite: vi.fn(),
    } satisfies DeviceImagingService;

    const service = {
        formatting: {
            available: vi.fn(async () => writesAvailable),
            availability: vi.fn(async () =>
                writesAvailable
                    ? { available: true }
                    : { available: false, reason: 'Physical device writes are read-only on Linux ARM64.' },
            ),
            inspect: vi.fn(),
            plan: vi.fn(),
            start: vi.fn(),
            wait: vi.fn(),
            status: vi.fn(),
            cancel: vi.fn(),
            resolve: vi.fn(),
        },
        imaging,
        available: vi.fn(async () => true),
        inspectXml: vi.fn(),
        list: vi.fn(async () => ({ devices: [targetSession.candidate], writesSupported: writesAvailable })),
        connect: vi.fn(async () => targetSession),
        inspectContents: vi.fn(),
        status: vi.fn(async () => targetSession),
        close: vi.fn(async () => {}),
        authorize: vi.fn(async () => {}),
        recover: vi.fn(),
        operations: vi.fn(async () => ({ operations: [], uncertain: [] })),
    } satisfies DeviceService;

    const images = {
        activeLocation: options.openDevice
            ? { kind: 'device', reference: { sessionId: 'live', targetId: 'disk' }, displayName: 'Open CF' }
            : sourceFile,
        location: null as unknown,
        close: vi.fn(async () => {
            (images as { activeLocation: unknown }).activeLocation = null;
        }),
        open: vi.fn(async () => {}),
    } as unknown as ImageSessionWorkflow;

    const picker = {
        chooseLocation: vi.fn(async () => sourceFile),
    } as unknown as PickerController;

    const workflow = new DeviceWriteImageWorkflow(service, images, picker);
    return { workflow, service, imaging, images };
}

describe('DeviceWriteDialog', () => {
    it('shows upfront read-only platform notice when writes are unavailable', async () => {
        const { workflow } = createFixture({ writesAvailable: false });
        await workflow.open(sourceFile);
        const view = render(DeviceWriteDialog, { workflow });

        const notice = view.getByLabelText('Device writing unavailable');
        expect(within(notice).getByText('Writing to physical devices is unavailable on this platform')).toBeTruthy();
        expect(within(notice).getByText('Physical device writes are read-only on Linux ARM64.')).toBeTruthy();
        expect(view.queryByRole('button', { name: 'Proceed to review' })).toBeNull();
    });

    it('requires ejecting an active physical device before inspecting or writing', async () => {
        const { workflow, images } = createFixture({ openDevice: true });
        await workflow.open(sourceFile);
        const view = render(DeviceWriteDialog, { workflow });

        expect(view.getByText('Eject the currently open USB device first')).toBeTruthy();
        await fireEvent.click(view.getByRole('button', { name: /Eject open device/ }));
        await waitFor(() => expect(images.close).toHaveBeenCalledOnce());
    });

    it('enforces non-journaled typed confirmation, focuses Cancel, and completes verified write', async () => {
        const { workflow, imaging } = createFixture();
        await workflow.open(sourceFile);
        await workflow.selectCandidate('cf-w');
        const view = render(DeviceWriteDialog, { workflow });

        const proceedBtn = view.getByRole('button', { name: 'Proceed to review' }) as HTMLButtonElement;
        expect(proceedBtn.disabled).toBe(false);
        await fireEvent.click(proceedBtn);

        const confirmDialog = await view.findByRole('dialog', { name: 'Confirm write to physical media' });
        const scoped = within(confirmDialog);
        expect(document.activeElement).toBe(scoped.getByRole('button', { name: 'Cancel' }));
        expect(scoped.getByText(/No rollback journal/)).toBeTruthy();

        const submitBtn = scoped.getByRole('button', { name: 'Write image to device' }) as HTMLButtonElement;
        expect(submitBtn.disabled).toBe(true);

        const checkboxes = scoped.getAllByRole('checkbox');
        expect(checkboxes.length).toBe(3);
        for (const box of checkboxes) await fireEvent.click(box);
        const input = scoped.getByRole('textbox', { name: 'Physical device write confirmation' });
        await fireEvent.input(input, { target: { value: 'WRITE /dev/synthetic' } });
        expect(submitBtn.disabled).toBe(false);

        await fireEvent.keyDown(input, { key: 'Enter' });
        expect(imaging.startWrite).not.toHaveBeenCalled();

        await fireEvent.click(submitBtn);
        await waitFor(() => expect(view.getByText('Image written to physical device')).toBeTruthy());
        expect(imaging.startWrite).toHaveBeenCalledWith(
            expect.objectContaining({
                planToken: 'plan-1',
                confirmationText: 'WRITE /dev/synthetic',
                exclusiveUseAcknowledged: true,
                dataLossAcknowledged: true,
                nonJournaledAcknowledged: true,
            }),
            expect.any(String),
            expect.any(String),
        );
        expect(view.getByText('b'.repeat(64))).toBeTruthy();
    });

    it('renders danger partial-overwrite state when write is cancelled mid-transfer', async () => {
        const { workflow, imaging } = createFixture();
        imaging.wait.mockResolvedValueOnce({
            jobId: 77,
            serverJobId: 'job-77',
            kind: 'devices.write_image.start',
            status: 'failed',
            errorCode: 'device_write_cancelled_partial',
            error: 'Write cancelled after writing 1048576 of 2097152 bytes.',
        });
        await workflow.open(sourceFile);
        await workflow.selectCandidate('cf-w');
        const view = render(DeviceWriteDialog, { workflow });

        await fireEvent.click(view.getByRole('button', { name: 'Proceed to review' }));
        const confirmDialog = await view.findByRole('dialog', { name: 'Confirm write to physical media' });
        const scoped = within(confirmDialog);
        for (const box of scoped.getAllByRole('checkbox')) await fireEvent.click(box);
        await fireEvent.input(scoped.getByRole('textbox', { name: 'Physical device write confirmation' }), {
            target: { value: 'WRITE /dev/synthetic' },
        });
        await fireEvent.click(scoped.getByRole('button', { name: 'Write image to device' }));

        await waitFor(() => expect(view.getByText('Write interrupted — target partially overwritten')).toBeTruthy());
        expect(view.getByRole('button', { name: 'Write again…' })).toBeTruthy();
    });

    it('retains operation identity in unconfirmed state on transport drop and reconciles via Check status', async () => {
        const { workflow, imaging } = createFixture();
        imaging.wait.mockRejectedValueOnce(new Error('WebSocket disconnected'));
        imaging.status.mockResolvedValueOnce({
            jobId: 77,
            serverJobId: 'job-77',
            kind: 'devices.write_image.start',
            status: 'completed',
            result: {
                operationId: 'op-77',
                sessionId: 'sess-w',
                targetId: 'disk',
                bytesWritten: 2 * 1024 * 1024,
                sectorCount: 4096,
                sectorSize: 512,
                unusedTailBytes: 2 * 1024 * 1024,
                sha256: 'c'.repeat(64),
                verified: true,
                verificationCancelled: false,
                durationMs: 300,
            },
        });
        await workflow.open(sourceFile);
        await workflow.selectCandidate('cf-w');
        const view = render(DeviceWriteDialog, { workflow });

        await fireEvent.click(view.getByRole('button', { name: 'Proceed to review' }));
        const confirmDialog = await view.findByRole('dialog', { name: 'Confirm write to physical media' });
        const scoped = within(confirmDialog);
        for (const box of scoped.getAllByRole('checkbox')) await fireEvent.click(box);
        await fireEvent.input(scoped.getByRole('textbox', { name: 'Physical device write confirmation' }), {
            target: { value: 'WRITE /dev/synthetic' },
        });
        await fireEvent.click(scoped.getByRole('button', { name: 'Write image to device' }));

        await waitFor(() =>
            expect(view.getByText('Write status unconfirmed — do not disconnect or resubmit')).toBeTruthy(),
        );
        expect(workflow.canDismiss).toBe(false);
        expect(view.queryByRole('button', { name: 'Write again…' })).toBeNull();

        await fireEvent.click(view.getByRole('button', { name: /Check status/ }));
        await waitFor(() => expect(view.getByText('Image written to physical device')).toBeTruthy());
        expect(imaging.status).toHaveBeenCalledWith(77);
    });

    it('does not self-block EditorBoundary when opening a freshly written device, while still blocking active and unconfirmed writes', async () => {
        const { service, images } = createFixture();
        const physicalDevices = new DeviceWorkflow(service, images);
        const workflow = physicalDevices.writeImage;
        const mutableImages = images as unknown as {
            location: unknown;
            status: string;
            open: ReturnType<typeof vi.fn>;
        };
        mutableImages.open = vi.fn(async (locations: Array<{ kind: string; reference: unknown }>, _pref, prepare) => {
            if (physicalDevices.operationBlocked) {
                mutableImages.status = 'Resolve the active or uncertain device operation before continuing';
                return;
            }
            if (prepare) await prepare({ format: 'sfs' });
            mutableImages.location = locations[0];
        });

        await workflow.open(sourceFile);
        await workflow.selectCandidate('cf-w');
        const view = render(DeviceWriteDialog, { workflow });

        await fireEvent.click(view.getByRole('button', { name: 'Proceed to review' }));
        const confirmDialog = await view.findByRole('dialog', { name: 'Confirm write to physical media' });
        const scoped = within(confirmDialog);
        for (const box of scoped.getAllByRole('checkbox')) await fireEvent.click(box);
        await fireEvent.input(scoped.getByRole('textbox', { name: 'Physical device write confirmation' }), {
            target: { value: 'WRITE /dev/synthetic' },
        });
        await fireEvent.click(scoped.getByRole('button', { name: 'Write image to device' }));
        await waitFor(() => expect(view.getByText('Image written to physical device')).toBeTruthy());

        // Active/uncertain phases still block leaving, while complete/opening do not.
        workflow.phase = 'unconfirmed';
        expect(physicalDevices.operationBlocked).toBe(true);
        workflow.phase = 'complete';
        expect(physicalDevices.operationBlocked).toBe(false);
        physicalDevices.backup.phase = 'running';
        expect(physicalDevices.operationBlocked).toBe(true);
        physicalDevices.backup.phase = 'setup';
        expect(physicalDevices.operationBlocked).toBe(false);

        await fireEvent.click(view.getByRole('button', { name: 'Open Read & Write' }));
        await waitFor(() => expect(workflow.visible).toBe(false));
        expect(mutableImages.open).toHaveBeenCalledOnce();
        expect(service.authorize).toHaveBeenCalledWith('sess-w', 'disk', expect.any(Function));
    });
});
