import { describe, expect, it, vi } from 'vitest';
import { fireEvent, render } from '@testing-library/svelte';
import { tick } from 'svelte';
import FloppyImportDialog from './FloppyImportDialog.svelte';
import { floppyDialogFixture } from '../../test/floppyDialogFixture';
import { capacityConflict } from '../../test/importCapacityFixture';

describe('Floppy import dialog', () => {
    it('puts retained warnings before a locked plan without suggesting another review', async () => {
        const workflow = floppyDialogFixture(5);
        const view = render(FloppyImportDialog, { workflow });
        workflow.completion.phase = 'warnings';
        workflow.completion.warnings = ['Retain recovery data.'];
        await tick();
        await tick();
        expect(view.getByText('Retain recovery data.')).toBeTruthy();
        expect(view.queryByText('Needs check')).toBeNull();
        expect(view.queryByRole('button', { name: 'Import' })).toBeNull();
        const doneButton = view.getByRole('button', { name: 'Done' });
        expect(doneButton.hasAttribute('disabled')).toBe(false);
        expect(document.activeElement).toBe(doneButton);
    });

    it('withholds stale totals and keeps compact opaque Sequence choices locked during a write', async () => {
        const workflow = floppyDialogFixture(5);
        const r = workflow.request!;
        r.plan!.opaqueSequences = [{ packageIndex: 0, nodeId: 'sequence-1', name: 'DEMO', action: null }];
        r.dirty = true;
        const view = render(FloppyImportDialog, { workflow });
        expect(view.queryByText('Insert')).toBeNull();
        expect(view.getByText('Needs check')).toBeTruthy();
        const sequence = view.getByRole('combobox', { name: /Sequence/ });
        expect(sequence.hasAttribute('disabled')).toBe(false);
        workflow.completion.phase = 'importing';
        await tick();
        expect(sequence.hasAttribute('disabled')).toBe(true);
    });
    it('shows source exclusions and requires an unchecked acknowledgement before review', async () => {
        const workflow = floppyDialogFixture(5);
        const r = workflow.request!;
        r.plan = null;
        r.inspection!.complete = false;
        r.inspection!.recoveryUsed = true;
        r.inspection!.requiresAcknowledgement = true;
        r.inspection!.excludedFiles.push({
            memberName: 'disk2.img',
            path: 'BAD.001',
            sizeBytes: 16,
            reason: 'Invalid Wave Data header',
            unreadableObject: true,
        });
        const view = render(FloppyImportDialog, { workflow });
        const acknowledgement = view.getByRole('checkbox', { name: 'Import available objects despite source issues' });
        expect((acknowledgement as HTMLInputElement).checked).toBe(false);
        expect(view.getByText(/5 available.*1 excluded/)).toBeTruthy();
        expect(view.getByText('Invalid Wave Data header')).toBeTruthy();
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
        expect(view.queryByRole('button', { name: 'Import' })).toBeNull();
        await fireEvent.click(acknowledgement);
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);
        await fireEvent.click(acknowledgement);
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
    });
    it('replaces incomplete totals with capacity summaries until a successful review', async () => {
        const workflow = floppyDialogFixture(5);
        const validPlan = workflow.request!.plan!;
        validPlan.allocation = [
            {
                partitionIndex: 0,
                groupName: '',
                volumeName: 'Target',
                rawGroup: '',
                rawVolume: '',
                insertedObjectCount: 5,
                reusedObjectCount: 0,
                blockedObjectCount: 0,
                payloadClusters: 5,
                payloadSectors: 0,
                continuationClusters: 0,
                directoryGrowthBytes: 0,
                directoryGrowthClusters: 0,
                directoryContinuationClusters: 0,
                infrastructureClusters: 0,
                additionalAllocatedBytes: 5120,
                remainingObjectIds: 10,
                remainingClusters: 100,
                projectedImageSectors: 0,
                projectedImageSizeBytes: 0,
            },
        ];
        workflow.request!.plan = {
            ...validPlan,
            valid: false,
            conflicts: Array.from({ length: 63 }, (_, i) => capacityConflict(0, `wave-${i}`)),
        };
        const view = render(FloppyImportDialog, { workflow });
        expect(view.getAllByText('Not enough space on Partition 1')).toHaveLength(1);
        expect(view.queryByText('Insert')).toBeNull();
        expect(view.queryByText('Reuse')).toBeNull();
        expect(view.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);
        workflow.request!.plan = validPlan;
        await tick();
        expect(view.queryByText(/Not enough space/)).toBeNull();
        expect(view.getByText('Insert')).toBeTruthy();
        expect(view.getByText('Reuse')).toBeTruthy();
        expect(view.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(false);
    });
    it('keeps direct source recovery free of the local/remote chooser', async () => {
        const workflow = floppyDialogFixture(5, true);
        workflow.request!.members = [];
        workflow.request!.inspection = null;
        workflow.request!.error = 'Picker failed';
        const choose = vi.spyOn(workflow, 'chooseWorkspace').mockResolvedValue();
        const view = render(FloppyImportDialog, { workflow });
        expect(view.queryByText('Storage location')).toBeNull();
        expect(view.queryByText('This computer')).toBeNull();
        expect(view.getByRole('alert').textContent).toBe('Picker failed');
        await fireEvent.click(view.getByRole('button', { name: 'Add disks...' }));
        expect(choose).toHaveBeenCalledWith(true);
    });
    it('offers one direct companion action after source selection', async () => {
        const workflow = floppyDialogFixture(5, true);
        const choose = vi.spyOn(workflow, 'chooseWorkspace').mockResolvedValue();
        const view = render(FloppyImportDialog, { workflow });
        expect(view.queryByRole('button', { name: 'Workspace' })).toBeNull();
        expect(view.queryByRole('button', { name: 'Computer' })).toBeNull();
        await fireEvent.click(view.getByRole('button', { name: 'Add disks...' }));
        expect(choose).toHaveBeenCalledWith();
    });
    it('keeps active footer actions visible and disabled during planning and writing', async () => {
        const workflow = floppyDialogFixture(5);
        workflow.request!.status = 'planning';
        const view = render(FloppyImportDialog, { workflow });
        expect(
            [...view.container.querySelectorAll('.dialog-footer-actions button')].map((b) => b.textContent?.trim()),
        ).toEqual(['Cancel', 'Review to proceed']);
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
        expect(view.getByRole('button', { name: 'Cancel' }).hasAttribute('disabled')).toBe(false);

        workflow.request!.status = 'applying';
        await tick();
        expect(
            [...view.container.querySelectorAll('.dialog-footer-actions button')].map((b) => b.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
        for (const name of ['Cancel', 'Import'])
            expect(view.getByRole('button', { name }).hasAttribute('disabled')).toBe(true);
        await fireEvent.keyDown(view.getByRole('dialog'), { key: 'Escape' });
        await workflow.close();
        expect(workflow.request).not.toBeNull();
        workflow.completion.phase = 'importing';
        await tick();
        expect(
            [...view.container.querySelectorAll('.dialog-footer-actions button')].map((b) => b.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
    });
    it('keeps progressive footer actions, shared controls and separately bounded rows', async () => {
        const workflow = floppyDialogFixture(5),
            view = render(FloppyImportDialog, { workflow });
        expect(
            [...view.container.querySelectorAll('.dialog-footer-actions button')].map((b) => b.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
        expect(view.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(false);
        expect(view.getByRole('button', { name: 'Existing' })).toBeTruthy();
        expect(view.getByRole('button', { name: /^New$/ })).toBeTruthy();
        expect(view.getByRole('checkbox', { name: 'Select all objects' }).classList.contains('dialog-checkbox')).toBe(
            true,
        );
        expect(view.container.querySelector('.floppy-rows .floppy-table-heading')).toBeNull();
        expect(view.getByRole('region', { name: 'Review' })).toBeTruthy();
        expect(view.container.querySelector('.disk-import-settings .import-capacity.compact')).toBeTruthy();

        workflow.completion.capacity.target = 'A4000_A5000';
        await tick();
        expect(
            [...view.container.querySelectorAll('.dialog-footer-actions button')].map((b) => b.textContent?.trim()),
        ).toEqual(['Cancel', 'Review to proceed']);
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);

        await fireEvent.click(view.getByRole('checkbox', { name: 'Select all objects' }));
        expect(workflow.request?.selected).toEqual([]);
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
        expect(view.queryByRole('button', { name: 'Import' })).toBeNull();
        await fireEvent.keyDown(view.getByRole('dialog'), { key: 'Escape' });
        await tick();
        expect(workflow.request).toBeNull();
    });
    it('uses the package source chooser before showing destination and review controls', () => {
        const workflow = floppyDialogFixture();
        workflow.request!.members = [];
        workflow.request!.inspection = null;
        const view = render(FloppyImportDialog, { workflow });
        expect(view.container.querySelector('.import-source-choice')).toBeTruthy();
        expect(view.getByRole('button', { name: /Storage location/ })).toBeTruthy();
        expect(view.getByRole('button', { name: /This computer/ })).toBeTruthy();
        expect(view.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
        expect(view.queryByRole('button', { name: 'Import' })).toBeNull();
        expect(view.queryByRole('button', { name: 'Existing' })).toBeNull();
    });
    it('renders Auto-added chips, trims blank 14-space labels, and offers Retry on companion discovery errors', async () => {
        const workflow = floppyDialogFixture(5);
        const r = workflow.request!;
        r.inspection!.label = '              ';
        r.members = [
            r.members[0]!,
            {
                ...r.members[0]!,
                id: 2,
                name: 'disk2.ima',
                sourceIdentity: 'disk-2',
                origin: 'AUTO_ADDED',
            },
        ];
        r.discovery = {
            state: 'error',
            message: 'Companion search incomplete. Retry or add disks explicitly.',
            error: 'Companion discovery timed out',
            requirements: [{ name: 'Disk 3', state: 'MISSING' }],
        };
        const retry = vi.spyOn(workflow, 'retryDiscovery').mockResolvedValue();
        const view = render(FloppyImportDialog, { workflow });
        expect(view.getByText('Auto-added')).toBeTruthy();
        expect(view.container.querySelector('.import-source-header strong')?.textContent?.trim()).toBe(
            'Sampler floppy.img',
        );
        const retryButton = view.getByRole('button', { name: 'Retry' });
        await fireEvent.click(retryButton);
        expect(retry).toHaveBeenCalledTimes(1);
    });

    it('renders progress bar during apply, clears aria-busy on refresh-failed and completion, and dismisses via Escape', async () => {
        const workflow = floppyDialogFixture(5);
        const close = vi.spyOn(workflow, 'close').mockResolvedValue();
        workflow.request!.status = 'applying';
        workflow.completion.phase = 'importing';
        workflow.completion.progressLabel = 'Importing floppy objects';
        workflow.completion.progressPercent = 75;
        workflow.completion.message = 'Importing floppy objects';

        const view = render(FloppyImportDialog, { workflow });
        const dialog = view.getByRole('dialog', { name: 'Import floppy' });
        expect(dialog.getAttribute('aria-busy')).toBe('true');
        expect((view.getByRole('progressbar') as HTMLProgressElement).value).toBe(75);
        expect(view.getAllByRole('status')).toHaveLength(1);

        workflow.completion.phase = 'refresh-failed';
        workflow.completion.message = 'Import saved; refresh failed';
        await tick();
        expect(dialog.getAttribute('aria-busy')).toBe('false');

        workflow.completion.phase = 'completed';
        workflow.completion.summary = {
            headline: 'Floppy imported',
            detail: 'Imported 2 samples · 2 Wave Data from Sampler floppy into Target.',
            rows: [
                { label: 'Source', value: 'Sampler floppy (1 disk)' },
                { label: 'Imported', value: '2 samples · 2 Wave Data' },
                { label: 'Destination', value: 'Target', mono: true },
            ],
            warnings: [],
        };
        workflow.completion.message = 'Import complete';
        await tick();
        await tick();
        expect(dialog.getAttribute('aria-busy')).toBe('false');
        expect(view.getByText('Floppy imported')).toBeTruthy();
        expect(view.getByText('2 samples · 2 Wave Data')).toBeTruthy();
        const doneButton = view.getByRole('button', { name: 'Done' });
        expect(document.activeElement).toBe(doneButton);

        await fireEvent.keyDown(dialog, { key: 'Escape' });
        expect(close).toHaveBeenCalledOnce();
    });
});
