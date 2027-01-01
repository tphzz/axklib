import { fireEvent, render, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import CreateDialog from './CreateDialog.svelte';
import { CreateWorkflow } from './workflow.svelte';
import { deviceFormatInspection, deviceFormatSession } from '../../test/deviceFormatFixture';
import { storagePickerFixture } from '../../test/storagePickerFixture';
import type { DeviceService } from '../../lib/httpDevices';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import type { ImageLocation } from '../../lib/storageLocations';
import type { ImageSessionPreparation } from '../image-session/actions';
import type { OpenedImage } from '../../lib/transport';

function makeWorkflow(platformUnsupported: boolean) {
    const session = deviceFormatSession();
    const inspection = deviceFormatInspection(session);
    const formatting = {
        available: vi.fn(async () => !platformUnsupported),
        availability: vi.fn(async () =>
            platformUnsupported
                ? {
                      available: false,
                      platformUnsupported: true,
                      reason: 'Windows formatting is unavailable: non-dismounting mount inspection is not qualified.',
                  }
                : { available: true, platformUnsupported: false },
        ),
        inspect: vi.fn(async () => inspection),
        plan: vi.fn(async () => ({
            planToken: 'plan',
            inspection,
            partitionCount: 2,
            expiresInSeconds: 900 as const,
        })),
        start: vi.fn(async () => ({ jobId: 1, kind: 'devices.sfs.format', status: 'queued' as const })),
        wait: vi.fn(async () => ({
            jobId: 1,
            kind: 'devices.sfs.format',
            status: 'completed' as const,
            result: {
                operationId: 'op-123',
                sessionId: session.sessionId,
                targetId: 'disk',
                sizeBytes: inspection.formattedSizeBytes,
                partitionCount: 2,
            },
        })),
        status: vi.fn(),
        cancel: vi.fn(async () => {}),
        resolve: vi.fn(),
    };
    const service = {
        formatting,
        available: vi.fn(async () => true),
        list: vi.fn(async () => ({ devices: [session.candidate], writesSupported: true })),
        connect: vi.fn(async () => session),
        inspectContents: vi.fn(),
        status: vi.fn(async () => session),
        close: vi.fn(async () => {}),
        authorize: vi.fn(async () => {}),
        inspectXml: vi.fn(),
        recover: vi.fn(),
        operations: vi.fn(),
    } satisfies DeviceService;
    const images = {
        confirmEditorLeave: vi.fn(async () => true),
        location: null as ImageLocation | null,
        status: '',
        openProgressCancellable: false,
        openProgressLabel: '',
        openProgressCompleted: 0,
        openProgressTotal: undefined as number | undefined,
        open: vi.fn(async ([location]: ImageLocation[], _preferred?: unknown, prepare?: ImageSessionPreparation) => {
            await prepare?.({ sessionId: 1, format: 'sfs' } as OpenedImage);
            images.location = location!;
        }),
        cleanupOpen: vi.fn(async () => {}),
        setStatus: vi.fn(),
    };
    const workflow = new CreateWorkflow(service, images as unknown as ImageSessionWorkflow);
    return { workflow, service, images, inspection };
}

describe('CreateDialog physical disk safety UX', () => {
    it('renders upfront Windows unavailability banner on Device tab with zero list/connect calls', async () => {
        const { workflow, service } = makeWorkflow(true);
        await workflow.show();
        const view = render(CreateDialog, {
            workflow,
            transport: storagePickerFixture(),
            directory: null,
            onbrowse: () => {},
            onsuccess: () => {},
            onrecovery: () => {},
        });
        await fireEvent.click(view.getByRole('tab', { name: 'Device' }));
        const banner = await view.findByLabelText('Device formatting unavailable');
        expect(within(banner).getByText('Physical device formatting is not available on Windows')).toBeTruthy();
        expect(service.list).not.toHaveBeenCalled();
        expect(service.connect).not.toHaveBeenCalled();
        expect((view.getByRole('button', { name: 'Proceed to review' }) as HTMLButtonElement).disabled).toBe(true);
    });

    it('renders post-format completion summary with Done, Open Read-Only, and Open Read & Write', async () => {
        const { workflow, service, images, inspection } = makeWorkflow(false);
        await workflow.show();
        await workflow.activate('Device');
        await workflow.select('card');
        await workflow.review();
        workflow.confirmationText = inspection.confirmationText;
        workflow.dataLossAcknowledged = true;
        workflow.exclusiveUseAcknowledged = true;
        await workflow.format();

        const view = render(CreateDialog, {
            workflow,
            transport: storagePickerFixture(),
            directory: null,
            onbrowse: () => {},
            onsuccess: () => {},
            onrecovery: () => {},
        });
        expect(view.getByText('Yamaha SFS format complete')).toBeTruthy();
        expect(view.getByRole('button', { name: 'Done' })).toBeTruthy();
        expect(view.getByRole('button', { name: 'Open Read-Only' })).toBeTruthy();
        const openRw = view.getByRole('button', { name: 'Open Read & Write' });
        await fireEvent.click(openRw);
        await waitFor(() => expect(workflow.visible).toBe(false));
        expect(service.authorize).toHaveBeenCalledOnce();
        expect(images.open).toHaveBeenCalledOnce();
    });

    it('clears partition selection and disables partition buttons when inspection is blocked', async () => {
        const { workflow, inspection } = makeWorkflow(false);
        inspection.blockedReasons = [
            'Windows volumes are present on this device.',
            'An existing operating-system filesystem (exFAT) was detected on this device.',
        ];
        await workflow.show();
        await workflow.activate('Device');
        await workflow.select('card');

        expect(workflow.partitionCount).toBeNull();
        workflow.setPartitions(8);
        expect(workflow.partitionCount).toBeNull();

        const view = render(CreateDialog, {
            workflow,
            transport: storagePickerFixture(),
            directory: null,
            onbrowse: () => {},
            onsuccess: () => {},
            onrecovery: () => {},
        });
        const scope = view.getByLabelText('Formatting scope');
        expect(within(scope).getByText('Formatting blocked')).toBeTruthy();
        expect(within(scope).queryByText(/8 partitions/)).toBeNull();

        for (let count = 1; count <= 8; count++) {
            const button = view.getByRole('button', {
                name: `${count} ${count === 1 ? 'partition' : 'partitions'}`,
            }) as HTMLButtonElement;
            expect(button.disabled).toBe(true);
            expect(button.getAttribute('aria-pressed')).toBe('false');
        }
        expect(view.queryByText(/GiB each/)).toBeNull();
    });
});
