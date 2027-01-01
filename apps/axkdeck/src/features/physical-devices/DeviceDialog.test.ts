import { deviceIdentity } from '../../test/deviceFixture';
import { selectValue } from '../../test/selectControl';
import { fireEvent, render, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import DeviceDialog from './DeviceDialog.svelte';
import { DeviceWorkflow } from './workflow.svelte';
import type { DeviceService } from '../../lib/httpDevices';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
function fixture() {
    const service = {
        close: vi.fn(async () => {}),
        abandon: vi.fn(async (operationId: string) => ({
            operationId,
            kind: 'EDIT' as const,
            state: 'ABANDONED' as const,
            model: 'Test',
            serial: '1',
            targetLabel: 'Disk',
            targetSize: 1024,
        })),
        operations: vi.fn(async () => ({ operations: [], uncertain: [] })),
    } as unknown as DeviceService;
    const workflow = new DeviceWorkflow(service, {} as ImageSessionWorkflow);
    workflow.mode = 'recovery';
    workflow.candidates = [
        {
            identity: deviceIdentity,
            id: 'small',
            model: 'Test',
            serial: '1',
            sizeBytes: 1024,
            sectorSize: 512,
            removable: true,
            hostVolumes: [],
        },
        {
            identity: deviceIdentity,
            id: 'carrier',
            model: 'Large carrier',
            serial: '2',
            sizeBytes: 32_000_000_000,
            sectorSize: 512,
            removable: true,
            hostVolumes: [],
        },
    ];
    return { workflow, service };
}
describe('device dialog safety controls', () => {
    it('uses the shared dark field styling for recovery selectors', () => {
        const { workflow } = fixture();
        const view = render(DeviceDialog, { workflow });
        const selects = [...view.container.querySelectorAll('[role="combobox"]')];
        expect(selects.length).toBeGreaterThanOrEqual(2);
        for (const select of selects) expect(select.classList.contains('select-control')).toBe(true);
    });

    it('has no preselected device and exposes large carriers only for sliced layouts', async () => {
        const { workflow } = fixture();
        const view = render(DeviceDialog, { workflow });
        expect((view.getByLabelText('Device') as HTMLButtonElement).value).toBe('');
        expect((view.getByRole('button', { name: 'Connect read-only' }) as HTMLButtonElement).disabled).toBe(true);
        expect(view.queryByRole('option', { name: /Large carrier/ })).toBeNull();
        await selectValue(view.getByLabelText('Layout'), 'SCSI2SD_V6');
        await fireEvent.click(view.getByLabelText('Device'));
        expect(view.getByRole('option', { name: /Large carrier/ })).not.toBeNull();
    });
    it('releases an unopened connection on cancellation but blocks dismissal while busy', async () => {
        const { workflow, service } = fixture();
        workflow.connection = {
            sessionId: 'owned',
            candidate: workflow.candidates[0]!,
            targets: [],
            writesSupported: true,
            writesAuthorized: false,
            invalidated: false,
        };
        workflow.busy = true;
        const view = render(DeviceDialog, { workflow });
        expect((view.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(true);
        workflow.busy = false;
        await waitFor(() =>
            expect((view.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(false),
        );
        await fireEvent.click(view.getByRole('button', { name: 'Cancel' }));
        await waitFor(() => expect(service.close).toHaveBeenCalledWith('owned'));
    });
    it('opens the Abandon confirmation modal with safe Cancel focus and requires typed ABANDON', async () => {
        const { workflow, service } = fixture();
        workflow.operations = [
            {
                operationId: 'deadlocked-op',
                kind: 'EDIT',
                state: 'RECOVERY_REQUIRED',
                model: 'Test',
                serial: '1',
                targetLabel: 'Disk',
                targetSize: 1024,
            },
        ];
        workflow.selectOperation('deadlocked-op');
        const view = render(DeviceDialog, { workflow });
        await fireEvent.click(view.getByRole('button', { name: 'Abandon…' }));
        const modal = view.getByRole('dialog', { name: 'Abandon interrupted operation' });
        const scoped = within(modal);
        expect(document.activeElement).toBe(scoped.getByRole('button', { name: 'Cancel' }));
        const submit = scoped.getByRole('button', { name: 'Abandon operation' }) as HTMLButtonElement;
        expect(submit.disabled).toBe(true);
        await fireEvent.click(scoped.getByRole('checkbox'));
        await fireEvent.input(scoped.getByRole('textbox', { name: 'Abandon confirmation' }), {
            target: { value: 'ABANDON' },
        });
        expect(submit.disabled).toBe(false);
        await fireEvent.click(submit);
        await waitFor(() => expect(service.abandon).toHaveBeenCalledWith('deadlocked-op'));
    });
    it('shows the torn-sector warning and consent checkbox only after torn sectors are detected', async () => {
        const { workflow } = fixture();
        workflow.connection = {
            sessionId: 'owned',
            candidate: workflow.candidates[0]!,
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: 'disk',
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
        };
        workflow.selectTarget('disk');
        const view = render(DeviceDialog, { workflow });
        expect(view.queryByText('Torn sectors detected in interrupted write range')).toBeNull();
        workflow.tornSectorsDetected = true;
        await waitFor(() => expect(view.getByText('Torn sectors detected in interrupted write range')).toBeTruthy());
    });
    it('disables Recover and offers non-journaled Abandon for interrupted WRITE_IMAGE operations', async () => {
        const { workflow, service } = fixture();
        workflow.connection = {
            sessionId: 'owned',
            candidate: workflow.candidates[0]!,
            targets: [
                {
                    recoveryConfirmationText: 'RESTORE /dev/synthetic',
                    id: 'disk',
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
        };
        workflow.operations = [
            {
                operationId: 'crashed-write',
                kind: 'WRITE_IMAGE',
                state: 'WRITING',
                journaled: false,
                bytesWritten: 512,
                model: 'Test',
                serial: '1',
                targetLabel: 'Disk',
                targetSize: 1024,
            },
        ];
        workflow.selectTarget('disk');
        workflow.selectOperation('crashed-write');
        workflow.acknowledged = true;
        const view = render(DeviceDialog, { workflow });

        expect((view.getByRole('button', { name: 'Recover' }) as HTMLButtonElement).disabled).toBe(true);
        expect(view.getByText(/interrupted raw image write was not journaled/i)).toBeTruthy();
        await fireEvent.click(view.getByRole('button', { name: 'Abandon…' }));
        const modal = view.getByRole('dialog', { name: 'Abandon interrupted operation' });
        const scoped = within(modal);
        expect(scoped.getByText(/interrupted non-journaled raw image write/i)).toBeTruthy();
        await fireEvent.click(scoped.getByRole('checkbox'));
        await fireEvent.input(scoped.getByRole('textbox', { name: 'Abandon confirmation' }), {
            target: { value: 'ABANDON' },
        });
        await fireEvent.click(scoped.getByRole('button', { name: 'Abandon operation' }));
        await waitFor(() => expect(service.abandon).toHaveBeenCalledWith('crashed-write'));
    });
});
