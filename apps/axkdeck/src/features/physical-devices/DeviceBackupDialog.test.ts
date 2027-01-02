import { fireEvent, render, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import DeviceBackupDialog from './DeviceBackupDialog.svelte';
import { DeviceBackupWorkflow } from './backupWorkflow.svelte';
import { deviceIdentity } from '../../test/deviceFixture';
import type { DeviceService, DeviceSession } from '../../lib/httpDevices';
import type { DeviceBackupInspection, DeviceImagingService } from '../../lib/httpDeviceImaging';
import type { JobState } from '../../lib/transport';
import type { PickerController } from '../dialogs/picker';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';

const sampleSession: DeviceSession = {
    sessionId: 'sess-1',
    candidate: {
        identity: deviceIdentity,
        id: 'cf-1',
        model: 'CF Reader',
        serial: 'SN123',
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

function makeInspection(sfsAvailable: boolean): DeviceBackupInspection {
    return {
        sessionId: 'sess-1',
        targetId: 'disk',
        candidate: sampleSession.candidate,
        target: sampleSession.targets[0]!,
        sfsExtent: sfsAvailable
            ? {
                  available: true,
                  validated: true,
                  sizeBytes: 2 * 1024 * 1024,
                  sectorCount: 4096,
                  partitionCount: 1,
                  volumeCount: 2,
                  summary: 'Yamaha SFS — 1 partition · 2 volumes',
              }
            : {
                  available: false,
                  validated: false,
                  reason: 'No Yamaha SFS header found at sector 0.',
              },
        rawExtent: {
            sizeBytes: 4 * 1024 * 1024,
            sectorCount: 8192,
            sectorSize: 512,
        },
        recommendedScope: sfsAvailable ? 'LOGICAL_SFS' : 'FULL_RAW',
        mountedVolumes: [],
        warnings: [],
    };
}

function createFixture(sfsAvailable = true) {
    const imaging = {
        available: vi.fn(async () => true),
        inspectBackup: vi.fn(async () => makeInspection(sfsAvailable)),
        startWorkspaceBackup: vi.fn(async () => ({
            jobId: 42,
            serverJobId: 'job-42',
            kind: 'devices.backup.start',
            status: 'running' as const,
            progress: { phase: 0, completed: 0, total: 2 * 1024 * 1024, label: 'Reading physical media' },
        })),
        startLocalBackup: vi.fn(),
        inspectWorkspaceWrite: vi.fn(),
        inspectLocalWrite: vi.fn(),
        planWrite: vi.fn(),
        startWrite: vi.fn(),
        wait: vi.fn(async (): Promise<JobState> => ({
            jobId: 42,
            serverJobId: 'job-42',
            kind: 'devices.backup.start',
            status: 'completed',
            result: {
                sessionId: 'sess-1',
                targetId: 'disk',
                scope: sfsAvailable ? 'LOGICAL_SFS' : 'FULL_RAW',
                bytesRead: sfsAvailable ? 2 * 1024 * 1024 : 4 * 1024 * 1024,
                sectorCount: sfsAvailable ? 4096 : 8192,
                sectorSize: 512,
                durationMs: 120,
                sha256: 'a'.repeat(64),
                destination: { kind: 'WORKSPACE_FILE', file: { rootId: 'ws', relativePath: 'card.hds' } },
            },
        })),
        status: vi.fn(),
        cancel: vi.fn(async () => {}),
        resolveWrite: vi.fn(),
    } satisfies DeviceImagingService;

    const service = {
        imaging,
        available: vi.fn(async () => true),
        inspectXml: vi.fn(),
        list: vi.fn(async () => ({ devices: [sampleSession.candidate], writesSupported: true })),
        connect: vi.fn(async () => sampleSession),
        inspectContents: vi.fn(),
        status: vi.fn(async () => sampleSession),
        close: vi.fn(async () => {}),
        authorize: vi.fn(),
        recover: vi.fn(),
        operations: vi.fn(async () => ({ operations: [], uncertain: [] })),
    } satisfies DeviceService;

    const picker = {
        chooseLocation: vi.fn(async () => ({
            kind: 'server-file' as const,
            reference: { rootId: 'ws', relativePath: 'card.hds' },
            displayName: 'Workspace/card.hds',
        })),
    } as unknown as PickerController;

    const images = {
        open: vi.fn(async () => {}),
    } as unknown as ImageSessionWorkflow;

    const workflow = new DeviceBackupWorkflow(service, images, picker);
    return { workflow, service, imaging, picker, images };
}

describe('DeviceBackupDialog', () => {
    it('reuses a borrowed live session, runs Logical SFS backup, displays SHA-256, and never closes borrowed session', async () => {
        const { workflow, service, imaging, images } = createFixture(true);
        await workflow.open({ session: sampleSession, targetId: 'disk' });
        const view = render(DeviceBackupDialog, { workflow });

        expect(view.getByText(/Reusing the currently open USB device session/)).toBeTruthy();
        const sfsRadio = view.getByRole('radio', { name: /Logical Yamaha SFS extent/ }) as HTMLButtonElement;
        expect(sfsRadio.getAttribute('aria-checked')).toBe('true');
        expect(sfsRadio.disabled).toBe(false);

        const startBtn = view.getByRole('button', { name: 'Start backup' }) as HTMLButtonElement;
        expect(startBtn.disabled).toBe(true);

        await fireEvent.click(view.getByRole('button', { name: /Browse/ }));
        await waitFor(() => expect(startBtn.disabled).toBe(false));

        await fireEvent.click(startBtn);
        await waitFor(() => expect(view.getByText('Backup image saved')).toBeTruthy());
        expect(imaging.startWorkspaceBackup).toHaveBeenCalledWith(
            expect.objectContaining({
                sessionId: 'sess-1',
                targetId: 'disk',
                scope: 'LOGICAL_SFS',
                overwrite: false,
                computeSha256: true,
            }),
        );
        expect(view.getByText('a'.repeat(64))).toBeTruthy();

        const openImageButton = view.getByRole('button', { name: /Open image/ });
        const doneButton = view.getByRole('button', { name: 'Done' });
        expect(openImageButton.classList.contains('secondary-button')).toBe(true);
        expect(doneButton.classList.contains('primary-button')).toBe(true);
        expect(openImageButton.compareDocumentPosition(doneButton) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
        await waitFor(() => expect(document.activeElement).toBe(doneButton));

        await fireEvent.click(openImageButton);
        await waitFor(() => expect(images.open).toHaveBeenCalledOnce());
        expect(service.close).not.toHaveBeenCalled();
    });

    it('auto-selects Full raw target copy and disables Logical SFS when media is unrecognized', async () => {
        const { workflow } = createFixture(false);
        await workflow.open({ session: sampleSession, targetId: 'disk' });
        const view = render(DeviceBackupDialog, { workflow });

        const sfsRadio = view.getByRole('radio', { name: /Logical Yamaha SFS extent/ }) as HTMLButtonElement;
        const rawRadio = view.getByRole('radio', { name: /Full raw target copy/ }) as HTMLButtonElement;
        expect(sfsRadio.disabled).toBe(true);
        expect(rawRadio.getAttribute('aria-checked')).toBe('true');
        expect(view.getByText('No Yamaha SFS header found at sector 0.')).toBeTruthy();
    });

    it('handles clean cancellation and returns to setup', async () => {
        const { workflow, imaging } = createFixture(true);
        let finishWait!: (value: JobState) => void;
        imaging.wait.mockImplementationOnce(
            () =>
                new Promise<JobState>((resolve) => {
                    finishWait = resolve;
                }),
        );
        await workflow.open({ session: sampleSession, targetId: 'disk' });
        const view = render(DeviceBackupDialog, { workflow });

        await fireEvent.click(view.getByRole('button', { name: /Browse/ }));
        await fireEvent.click(view.getByRole('button', { name: 'Start backup' }));

        await waitFor(() => expect(view.getByRole('button', { name: 'Cancel backup' })).toBeTruthy());
        await fireEvent.click(view.getByRole('button', { name: 'Cancel backup' }));
        expect(imaging.cancel).toHaveBeenCalledWith(42);

        finishWait({
            jobId: 42,
            serverJobId: 'job-42',
            kind: 'devices.backup.start',
            status: 'cancelled',
            errorCode: 'operation_cancelled',
        });

        await waitFor(() => expect(view.getAllByText('Backup cancelled cleanly').length).toBeGreaterThanOrEqual(1));
        await fireEvent.click(view.getByRole('button', { name: 'Back to setup' }));
        await waitFor(() => expect(view.getByRole('button', { name: 'Start backup' })).toBeTruthy());
    });
});
