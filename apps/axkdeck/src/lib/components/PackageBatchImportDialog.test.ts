import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { serverFileLocation } from '../storageLocations';
import type { ImageSessionPackageImportPlan } from '../transport';
import type { BatchPackageItem, BatchPackageSummary } from '../../features/import/packageBatchTypes';
import PackageBatchImportDialog from './PackageBatchImportDialog.svelte';
import { capacityConflict } from '../../test/importCapacityFixture';
import { ImportCompletion } from '../../features/import/importCompletion.svelte';
import { JobController } from '../../features/jobs/actions';

const dialogSource = readFileSync(resolve(process.cwd(), 'src/lib/components/PackageBatchImportDialog.svelte'), 'utf8');
const tableSource = readFileSync(resolve(process.cwd(), 'src/lib/components/PackageBatchItemsTable.svelte'), 'utf8');
const destinationSource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/PackageBatchDestinationChooser.svelte'),
    'utf8',
);
const appStyles = readFileSync(resolve(process.cwd(), 'src/app.css'), 'utf8');

function styleRule(styles: string, selector: string): string {
    const start = styles.indexOf(`${selector} {`);
    const end = styles.indexOf('}', start);
    return start < 0 || end < 0 ? '' : styles.slice(start, end + 1);
}

function summary(packageId: string, volumeName: string): BatchPackageSummary {
    return {
        packageId,
        packageKind: 'VOLUME',
        rootKind: 'VOLUME',
        rootDisplayName: volumeName,
        objectCount: 0,
        objectCounts: null,
        totalPayloadBytes: 4096,
        sourceVolumeName: volumeName,
        sourceImageIndex: null,
        stagedItemId: null,
        valid: true,
    };
}

const items: BatchPackageItem[] = ['one', 'two'].map((stem, packageIndex) => ({
    id: `item-${packageIndex}`,
    selected: true,
    source: serverFileLocation({ rootId: 'workspace', relativePath: `${stem}.axkvol` }, `${stem}.axkvol`),
    sourceName: `${stem}.axkvol`,
    summary: summary(`package-${packageIndex}`, 'Drums'),
    upload: null,
    localPath: null,
}));

const plan: ImageSessionPackageImportPlan = {
    capacity: { target: 'A3000', reports: [], allowed: true },
    schemaVersion: '1.0',
    imageId: 'image-1',
    documentId: 'document-a-series-source-1',
    sourceMemberId: 'source-1',
    revision: 1,
    planToken: 'plan-1',
    expiresInSeconds: 600,
    planId: 'plan-id',
    targetKind: 'SFS',
    targetSnapshotId: 'snapshot-1',
    packages: ['Drums', 'Drums 2'].map((destinationVolumeName, packageIndex) => ({
        packageIndex,
        packageId: `package-${packageIndex}`,
        sourceVolumeName: 'Drums',
        destinationVolumeName,
        objectCount: 15 + packageIndex,
        payloadBytes: 4096,
        objectCounts: {
            programs: 1,
            sampleBanks: 2,
            samples: 3,
            waveData: 8,
            sequences: 1,
        },
    })),
    valid: true,
    warnings: [],
    conflicts: [],
    actions: [],
    opaqueSequences: [],
    programAssignmentAdjustments: [],
    programSlotPlacements: [],
    allocation: [],
    sfsIndexCapacity: [
        {
            partitionIndex: 0,
            indexBlockCount: 358,
            recordsPerIndexBlock: 14,
            totalRecordSlots: 5012,
            reservedRecordSlots: 3,
            allocatableRecordSlots: 5009,
            usedRecordSlots: 4310,
            freeRecordSlots: 699,
            requiredRecordSlots: 37,
            allocatedRecordSlots: 37,
            shortfallRecordSlots: 0,
            remainingRecordSlots: 662,
            packages: [
                {
                    packageIndex: 0,
                    effectiveObjectRecordSlots: 15,
                    volumeScaffoldingRecordSlots: 6,
                    standaloneRequiredRecordSlots: 21,
                    plannedObjectRecordSlots: 15,
                    plannedRecordSlots: 21,
                    reusedObjectCount: 0,
                    allocatedRecordSlots: 21,
                    shortfallRecordSlots: 0,
                },
                {
                    packageIndex: 1,
                    effectiveObjectRecordSlots: 16,
                    volumeScaffoldingRecordSlots: 0,
                    standaloneRequiredRecordSlots: 16,
                    plannedObjectRecordSlots: 16,
                    plannedRecordSlots: 16,
                    reusedObjectCount: 0,
                    allocatedRecordSlots: 16,
                    shortfallRecordSlots: 0,
                },
            ],
        },
    ],
};

const callbacks = {
    onchooseworkspace: vi.fn(),
    onchooselocal: vi.fn(),
    ondestinationstrategy: vi.fn(),
    ondestinationmode: vi.fn(),
    ondestinationvolume: vi.fn(),
    ondestinationpartition: vi.fn(),
    ondestinationname: vi.fn(),
    onrenamevolume: vi.fn(),
    onrename: vi.fn(),
    onprogramslot: vi.fn(),
    onprogramstart: vi.fn(),
    ontoggleselected: vi.fn(),
    ontoggleall: vi.fn(),
    onopaquesequenceaction: vi.fn(),
    onreplan: vi.fn(),
    oncancel: vi.fn(),
    onconfirm: vi.fn(),
};

function props() {
    return {
        completion: new ImportCompletion(
            { waitForJob: vi.fn() },
            new JobController({ waitForJob: vi.fn(), cancelJob: vi.fn() }),
        ),
        onrecover: vi.fn(),
        desktop: false,
        canChangeSources: true,
        items,
        plan,
        destinationStrategy: 'separate' as const,
        destinationMode: 'create' as const,
        destinationPartitionIndex: 0,
        destinationVolumeName: '',
        partitionOptions: [{ partitionIndex: 0, name: 'Partition 1' }],
        volumeOptions: [
            {
                partitionIndex: 0,
                name: 'Partition 1',
                volumeName: 'Existing',
                label: 'Partition 1 / Existing',
            },
        ],
        separateVolumesAvailable: true,
        volumeNames: { 'item-0': 'Drums', 'item-1': 'Drums 2' },
        renames: {},
        programSlots: {},
        opaqueSequenceActions: {},
        hasUnvalidatedChanges: false,
        status: 'ready' as const,
        completedFiles: 2,
        totalFiles: 2,
        progress: 0,
        error: '',
        ...callbacks,
    };
}

function planWithRenameConflicts(): ImageSessionPackageImportPlan {
    const conflicted = structuredClone(plan);
    conflicted.valid = false;
    conflicted.conflicts = items.map((item, packageIndex) => ({
        code: 'SFS_NAME_CONFLICT',
        message: `Directory already contains entry Sample ${packageIndex + 1}`,
        packageIndex,
        rootIndex: 0,
        packageId: item.summary.packageId,
        nodeId: `sample-${packageIndex + 1}`,
        partitionIndex: 0,
        groupName: '',
        volumeName: conflicted.packages[packageIndex].destinationVolumeName,
        rawGroup: '',
        rawVolume: '',
    }));
    conflicted.actions = items.map((item, packageIndex) => ({
        actionId: `rename-${packageIndex + 1}`,
        actions: ['CONFLICT'],
        canonicalActionId: null,
        destinationName: `Sample ${packageIndex + 1}`,
        groupName: '',
        nodeId: `sample-${packageIndex + 1}`,
        objectType: 'SBNK',
        packageId: item.summary.packageId,
        packageIndex,
        partitionIndex: 0,
        rawGroup: '',
        rawVolume: '',
        rootIndex: 0,
        sourceName: `Sample ${packageIndex + 1}`,
        targetSfsId: null,
        targetWaveDataReferenceValue: null,
        volumeName: conflicted.packages[packageIndex].destinationVolumeName,
    }));
    return conflicted;
}

describe('PackageBatchImportDialog', () => {
    it('summarizes space failures while keeping unrelated blockers visible', () => {
        const blocked = structuredClone(plan);
        blocked.valid = false;
        blocked.conflicts = Array.from({ length: 63 }, (_, index) => capacityConflict(0, `wave-${index}`));
        blocked.conflicts.push({ ...capacityConflict(0), code: 'UNKNOWN', message: 'Other blocker' });
        render(PackageBatchImportDialog, { ...props(), plan: blocked });
        expect(screen.getAllByText('Not enough space on Partition 1')).toHaveLength(1);
        expect(screen.queryByText(/63 issues/)).toBeNull();
        expect(screen.getByText('Other blocker')).toBeTruthy();
        expect(screen.getByText('Technical details').closest('details')?.open).toBe(false);
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);
        expect(screen.getByText('SFS record capacity')).toBeTruthy();
    });
    beforeEach(() => vi.clearAllMocks());

    it('previews every destination and its object counts before one batch import', async () => {
        render(PackageBatchImportDialog, { props: props() });

        expect(screen.getByRole('heading', { name: 'Import packages' })).toBeTruthy();
        expect(screen.getByText('2 of 2 packages selected')).toBeTruthy();
        expect(screen.getByText(/2 volumes will be created/)).toBeTruthy();
        expect(screen.getAllByText('1 Programs')).toHaveLength(2);
        expect(screen.getAllByText('2 Sample Banks')).toHaveLength(2);
        expect(screen.getAllByText('3 Samples')).toHaveLength(2);
        expect(screen.getAllByText('8 Wave Data')).toHaveLength(2);
        expect(screen.getAllByText('1 Sequences')).toHaveLength(2);
        expect(screen.getByText('SFS record capacity')).toBeTruthy();
        expect(screen.getByText('699 free')).toBeTruthy();
        expect(screen.getByText('37 required')).toBeTruthy();
        expect(screen.getByText('662 remaining')).toBeTruthy();
        expect(screen.getByRole('columnheader', { name: 'SFS records' })).toBeTruthy();
        expect(screen.getByText('21')).toBeTruthy();
        expect(screen.getByText('16')).toBeTruthy();
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(false);

        await fireEvent.input(screen.getByLabelText('New volume name for two.axkvol'), {
            target: { value: 'Percussion' },
        });
        expect(callbacks.onrenamevolume).toHaveBeenCalledWith('item-1', 'Percussion');
    });

    it('uses the shared destination chooser for mixed package batches', async () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                destinationStrategy: 'shared',
                destinationMode: 'existing',
                destinationVolumeName: 'Existing',
                separateVolumesAvailable: false,
            },
        });

        expect(screen.getByText(/2 packages will be imported into one volume/)).toBeTruthy();
        expect(screen.getByRole('button', { name: 'One volume' }).getAttribute('aria-pressed')).toBe('true');
        expect(screen.getByRole('button', { name: 'Separate volumes' }).hasAttribute('disabled')).toBe(true);
        expect((screen.getByRole('combobox', { name: 'Destination partition' }) as HTMLSelectElement).value).toBe('0');
        expect((screen.getByRole('combobox', { name: 'Destination volume' }) as HTMLInputElement).value).toBe(
            'Existing',
        );

        await fireEvent.click(screen.getByRole('button', { name: 'New' }));
        expect(callbacks.ondestinationmode).toHaveBeenCalledWith('create');
    });

    it('changes native package selections with the native picker', async () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                items: items.map((item) => ({ ...item, localPath: `/packages/${item.sourceName}` })),
            },
        });

        await fireEvent.click(screen.getByRole('button', { name: 'Change files' }));

        expect(callbacks.onchooselocal).toHaveBeenCalledOnce();
        expect(callbacks.onchooseworkspace).not.toHaveBeenCalled();
    });

    it('keeps unchecked packages visible and exposes an indeterminate select-all control', async () => {
        const partiallySelected = items.map((item, index) => ({ ...item, selected: index === 0 }));
        render(PackageBatchImportDialog, {
            props: { ...props(), items: partiallySelected, hasUnvalidatedChanges: true },
        });

        const selectAll = screen.getByRole('checkbox', { name: 'Select all packages' }) as HTMLInputElement;
        await vi.waitFor(() => expect(selectAll.indeterminate).toBe(true));
        expect((screen.getByRole('checkbox', { name: 'Include one.axkvol' }) as HTMLInputElement).checked).toBe(true);
        expect((screen.getByRole('checkbox', { name: 'Include two.axkvol' }) as HTMLInputElement).checked).toBe(false);
        expect(screen.getByText('1 of 2 packages selected')).toBeTruthy();
        expect(screen.getByText('Not included')).toBeTruthy();
        expect(screen.queryByText('SFS record capacity')).toBeNull();
        expect(screen.getByRole('status').textContent).toContain('Review changes before importing');

        await fireEvent.click(screen.getByRole('checkbox', { name: 'Include two.axkvol' }));
        expect(callbacks.ontoggleselected).toHaveBeenCalledWith('item-1', true);
        await fireEvent.click(selectAll);
        expect(callbacks.ontoggleall).toHaveBeenCalledWith(true);
    });

    it('requires at least one package before conflicts can be checked', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                items: items.map((item) => ({ ...item, selected: false })),
                hasUnvalidatedChanges: true,
            },
        });

        expect(screen.getByRole('status').textContent).toContain('Select at least one package');
        expect(screen.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(true);
        expect(screen.queryByRole('button', { name: 'Review' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
    });

    it('requires edited destinations to be checked before import', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                volumeNames: { 'item-0': 'Drums', 'item-1': 'Percussion' },
                hasUnvalidatedChanges: true,
            },
        });

        const reviewButton = screen.getByRole('button', { name: 'Review to proceed' });
        expect(reviewButton.classList.contains('primary-button')).toBe(true);
        expect(reviewButton.hasAttribute('disabled')).toBe(false);
        expect(screen.queryByRole('button', { name: 'Review' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
    });

    it('prompts for the first explicit conflict check before any plan exists', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                plan: null,
                hasUnvalidatedChanges: true,
            },
        });

        expect(screen.getByRole('status').textContent).toContain('Review changes before importing');
        expect(callbacks.onreplan).not.toHaveBeenCalled();
        expect(screen.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
    });

    it('keeps every rename conflict editable while draft names await one explicit check', async () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                plan: planWithRenameConflicts(),
                renames: { 'item-0:sample-1': 'Kick fixed' },
                hasUnvalidatedChanges: true,
            },
        });

        expect(screen.getByText('Choose unused destination names')).toBeTruthy();
        expect((screen.getByLabelText('one.axkvol · Sample 1') as HTMLInputElement).value).toBe('Kick fixed');
        const secondRename = screen.getByLabelText('two.axkvol · Sample 2') as HTMLInputElement;
        expect(secondRename.value).toBe('Sample 2');
        expect(screen.getByText('SFS record capacity')).toBeTruthy();
        expect(screen.getByRole('status').textContent).toContain('Review import issues');
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();

        await fireEvent.input(secondRename, { target: { value: 'Snare fixed' } });
        expect(callbacks.onrename).toHaveBeenCalledWith('item-1', 'sample-2', 'Snare fixed');
        expect(callbacks.onreplan).not.toHaveBeenCalled();

        await fireEvent.click(screen.getByRole('button', { name: 'Review to proceed' }));
        expect(callbacks.onreplan).toHaveBeenCalledOnce();
    });

    it('hides indexed plan controls when the selected package set no longer matches the plan', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                items: items.map((item, index) => ({ ...item, selected: index === 0 })),
                plan: planWithRenameConflicts(),
                hasUnvalidatedChanges: true,
            },
        });

        expect(screen.queryByText('Choose unused destination names')).toBeNull();
        expect(screen.queryByText('SFS record capacity')).toBeNull();
        expect(screen.getByText('Pending check')).toBeTruthy();
    });

    it('keeps progressive primary action and readiness in the fixed footer', async () => {
        const currentProps = props();
        const rendered = render(PackageBatchImportDialog, { props: currentProps });

        const importButton = screen.getByRole('button', { name: 'Import' });
        const footer = importButton.closest('footer');
        expect(footer?.classList.contains('dialog-footer')).toBe(true);
        expect(
            Array.from(footer?.querySelectorAll('button') ?? []).map((button) => button.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
        expect(importButton.hasAttribute('disabled')).toBe(false);
        expect(footer?.querySelector('.dialog-footer-actions')).toBeTruthy();
        expect(footer?.querySelector('[role="status"]')?.textContent).toContain('Ready to import');
        expect(screen.queryByText('Ready to import', { selector: '.batch-package-content *' })).toBeNull();

        currentProps.completion.capacity.target = 'A4000_A5000';
        await waitFor(() =>
            expect(
                Array.from(footer?.querySelectorAll('button') ?? []).map((button) => button.textContent?.trim()),
            ).toEqual(['Cancel', 'Review to proceed']),
        );
        expect(screen.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);
        expect(footer?.querySelector('[role="status"]')?.textContent).toContain('Review changes before importing');

        currentProps.completion.capacity.target = 'A3000';
        await rendered.rerender({
            ...currentProps,
            plan: { ...plan, capacity: { target: 'A3000', reports: [], allowed: false } },
        });
        expect(
            Array.from(footer?.querySelectorAll('button') ?? []).map((button) => button.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);
        expect(footer?.querySelector('[role="status"]')?.textContent).toContain('Review import issues');

        await rendered.rerender({ ...currentProps, status: 'applying' });
        expect(
            Array.from(footer?.querySelectorAll('button') ?? []).map((button) => button.textContent?.trim()),
        ).toEqual(['Cancel', 'Import']);
        expect(screen.getByRole('button', { name: 'Cancel' }).hasAttribute('disabled')).toBe(true);
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);
    });

    it('disables conflict checking and reports progress while planning', () => {
        render(PackageBatchImportDialog, {
            props: { ...props(), status: 'planning' },
        });

        const checking = screen.getByRole('button', { name: 'Review to proceed' });
        expect(checking.hasAttribute('disabled')).toBe(true);
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        expect(screen.getByRole('status').textContent).toContain('Reviewing import');
    });

    it('resets the package and result scrollers after a successful conflict check', async () => {
        let completeCheck: (() => void) | undefined;
        callbacks.onreplan.mockReturnValueOnce(
            new Promise<void>((resolveCheck) => {
                completeCheck = resolveCheck;
            }),
        );
        render(PackageBatchImportDialog, {
            props: { ...props(), hasUnvalidatedChanges: true },
        });
        const rows = screen.getByRole('dialog').querySelector<HTMLElement>('.batch-table-rows');
        expect(rows).toBeTruthy();
        rows!.scrollTop = 480;

        await fireEvent.click(screen.getByRole('button', { name: 'Review to proceed' }));
        expect(rows!.scrollTop).toBe(480);
        completeCheck?.();

        await waitFor(() => expect(rows!.scrollTop).toBe(0));
    });

    it('keeps the current scroll position when conflict checking reports an error', async () => {
        const initialProps = { ...props(), hasUnvalidatedChanges: true };
        const rendered = render(PackageBatchImportDialog, { props: initialProps });
        callbacks.onreplan.mockImplementationOnce(async () => {
            await rendered.rerender({ ...initialProps, error: 'Conflict planning failed' });
        });
        const rows = screen.getByRole('dialog').querySelector<HTMLElement>('.batch-table-rows');
        expect(rows).toBeTruthy();
        rows!.scrollTop = 480;

        await fireEvent.click(screen.getByRole('button', { name: 'Review to proceed' }));

        await waitFor(() => expect(screen.getByRole('alert').textContent).toContain('Conflict planning failed'));
        expect(rows!.scrollTop).toBe(480);
    });

    it('uses compact shared dialog controls and a fixed-header scrolling package table', () => {
        render(PackageBatchImportDialog, { props: props() });

        const selectAll = screen.getByRole('checkbox', { name: 'Select all packages' });
        const packageCheckbox = screen.getByRole('checkbox', { name: 'Include one.axkvol' });
        expect(selectAll.classList).toContain('dialog-checkbox');
        expect(packageCheckbox.classList).toContain('dialog-checkbox');
        expect(screen.getByRole('group', { name: 'Package placement' }).classList).toContain(
            'dialog-segmented-control',
        );
        expect(screen.getByRole('rowgroup')).toBeTruthy();
        expect(screen.getByRole('columnheader', { name: 'Package' }).closest('.batch-table-header')).toBeTruthy();

        expect(appStyles).toContain('--dialog-body-font-size: 11px');
        expect(appStyles).toContain('--dialog-table-header-font-size: 10px');
        expect(appStyles).toMatch(/\.dialog-shell\s*\{[^}]*font-size:\s*var\(--dialog-body-font-size\)/s);
        expect(appStyles).toMatch(/\.dialog-checkbox\s*\{[^}]*appearance:\s*none/s);
        expect(appStyles).toMatch(/\.dialog-checkbox:indeterminate::before\s*\{/);
        expect(destinationSource).toContain('dialog-segmented-control');
        expect(styleRule(tableSource, '.batch-table-rows')).toContain('overflow-y: auto');
        expect(tableSource).toMatch(
            /\.batch-table-header\s*\{[^}]*font-size:\s*var\(--dialog-table-header-font-size\)/s,
        );
        expect(tableSource).toMatch(/\.batch-table-row\s*\{[^}]*align-items:\s*start/s);
        expect(tableSource).toMatch(/\.batch-table-row\s*\{[^}]*padding-block:\s*5px/s);
        expect(dialogSource).toMatch(/\.batch-package-content\s*\{[^}]*overflow:\s*hidden/s);
    });

    it('keeps detailed planning errors in a separately scrolling results panel', () => {
        render(PackageBatchImportDialog, {
            props: { ...props(), error: 'Alteration journal storage is full' },
        });

        const alert = screen.getByRole('alert');
        const results = alert.closest('.batch-results');
        expect(results).toBeTruthy();
        expect(results?.getAttribute('aria-label')).toBe('Import results');
        expect(screen.getByRole('status').textContent).toContain('Import failed');
        expect(styleRule(dialogSource, '.batch-results')).toContain('overflow-y: auto');
    });

    it('does not report readiness while an apply error is visible', () => {
        render(PackageBatchImportDialog, {
            props: { ...props(), error: 'Alteration journal storage is full' },
        });

        expect(screen.queryByText('Ready to import')).toBeNull();
        expect(screen.getByRole('alert').textContent).toContain('Alteration journal storage is full');
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        expect(screen.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);
    });

    it('summarizes record exhaustion without repeating every blocked object', () => {
        const constrainedPlan = structuredClone(plan);
        constrainedPlan.valid = false;
        constrainedPlan.conflicts = [
            {
                code: 'SFS_RECORD_CAPACITY_EXHAUSTED',
                message: 'Partition 0 has 10 free SFS record slots but this plan requires 37; short by 27',
                packageIndex: null,
                rootIndex: null,
                packageId: '',
                nodeId: '',
                partitionIndex: 0,
                groupName: '',
                volumeName: '',
                rawGroup: '',
                rawVolume: '',
            },
        ];
        const capacity = constrainedPlan.sfsIndexCapacity[0];
        capacity.freeRecordSlots = 10;
        capacity.allocatedRecordSlots = 10;
        capacity.shortfallRecordSlots = 27;
        capacity.remainingRecordSlots = 0;
        capacity.packages[0].standaloneRequiredRecordSlots = 5010;
        capacity.packages[0].allocatedRecordSlots = 10;
        capacity.packages[0].shortfallRecordSlots = 11;
        capacity.packages[1].allocatedRecordSlots = 0;
        capacity.packages[1].shortfallRecordSlots = 16;

        render(PackageBatchImportDialog, { props: { ...props(), plan: constrainedPlan } });

        const summary = screen.getByLabelText('SFS record capacity for partition 1');
        expect(summary.textContent).toContain('10 free');
        expect(summary.textContent).toContain('37 required');
        expect(summary.textContent).toContain('27 short');
        expect(screen.getByText(/15 objects \+ 6 volume · 11 short/)).toBeTruthy();
        expect(screen.getByText(/16 objects · 16 short/)).toBeTruthy();
        expect(screen.queryByText(constrainedPlan.conflicts[0].message)).toBeNull();
        expect(screen.getByTitle('Requires 5010 records on an empty partition; maximum 5009')).toBeTruthy();
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);
    });

    it('renders the staged ConvertWithMoss origin banner, granularity toggle, filter bar, and large-library guidance', async () => {
        const ongranularity = vi.fn();
        const onfilterquery = vi.fn();
        const onsetitemsselected = vi.fn();
        const stagedVolumes = [
            {
                stagedItemId: 'vol-1',
                sourceImageIndex: 0,
                sourceFilename: 'Akai.hds',
                packageKind: 'VOLUME' as const,
                rootKind: 'VOLUME' as const,
                displayName: 'Akai',
                sourceVolumeName: 'Akai',
                parentVolumeItemId: null,
                objectCount: 180,
                objectCounts: { programs: 35, sampleBanks: 35, samples: 55, waveData: 55, sequences: 0 },
                totalPayloadBytes: 120000,
                valid: true,
                issues: [],
            },
        ];
        const stagedPrograms = Array.from({ length: 35 }, (_, idx) => ({
            stagedItemId: `prog-${idx + 1}`,
            sourceImageIndex: 0,
            sourceFilename: 'Library.hds',
            packageKind: 'PROGRAM' as const,
            rootKind: 'PROG' as const,
            displayName: idx === 0 ? '001 STR Ensemble' : `${String(idx + 2).padStart(3, '0')} Brass ${idx}`,
            sourceVolumeName: 'Library',
            parentVolumeItemId: 'vol-1',
            objectCount: 14,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 6, waveData: 6, sequences: 0 },
            totalPayloadBytes: 4096,
            valid: true,
            issues: [],
        }));
        const programRows: BatchPackageItem[] = stagedPrograms.map((entry, idx) => ({
            id: `cwm-${idx}`,
            selected: false,
            source: serverFileLocation({ rootId: 'ws', relativePath: `${entry.displayName}.hds` }, entry.displayName),
            sourceName: entry.displayName,
            summary: {
                packageId: entry.stagedItemId,
                packageKind: 'PROGRAM',
                rootKind: 'PROG',
                rootDisplayName: entry.displayName,
                objectCount: entry.objectCount,
                objectCounts: entry.objectCounts,
                totalPayloadBytes: entry.totalPayloadBytes,
                sourceVolumeName: entry.sourceVolumeName,
                sourceImageIndex: 0,
                stagedItemId: entry.stagedItemId,
                valid: true,
            },
            upload: null,
            localPath: null,
        }));

        const oncancel = vi.fn();
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                oncancel,
                items: programRows,
                plan: null,
                destinationStrategy: 'shared',
                destinationMode: 'existing',
                destinationVolumeName: 'Strings',
                separateVolumesAvailable: false,
                hasUnvalidatedChanges: true,
                filterQuery: 'STR',
                stagedConvertWithMossOrigin: {
                    stagedImportId: 'staged-1',
                    sourceFormatLabel: 'Akai S1000 / S3000',
                    libraryName: 'Orchestral-Library',
                    volumes: stagedVolumes,
                    items: stagedPrograms,
                    granularity: 'programs',
                    warnings: ['Sample loop rounded to nearest frame'],
                },
                ongranularity,
                onfilterquery,
                onsetitemsselected,
            },
        });

        const banner = screen.getByLabelText('ConvertWithMoss source');
        const normalized = banner.textContent?.replace(/\s+/g, ' ').trim() ?? '';
        expect(normalized).toContain('Converted from Akai S1000 / S3000 via ConvertWithMoss');
        expect(normalized).toContain('Orchestral-Library');
        expect(normalized).toContain('35 programs across 1 volume in 1 deduplicated .hds');
        expect(normalized).toContain('Staging released automatically on close');
        expect(screen.getByLabelText('ConvertWithMoss warnings').textContent).toContain(
            'Sample loop rounded to nearest frame',
        );
        expect(screen.getByLabelText('Large library selection guidance')).toBeTruthy();
        expect(screen.getByText('Showing 1 of 35 programs')).toBeTruthy();
        expect(screen.getByText('1 Program · 1 Bank · 6 Samples · 6 Waves')).toBeTruthy();

        // Escape inside a non-empty filter input clears the filter without closing the dialog.
        const filterInput = screen.getByRole('textbox', { name: 'Filter programs' });
        await fireEvent.keyDown(filterInput, { key: 'Escape' });
        expect(onfilterquery).toHaveBeenCalledWith('');
        expect(oncancel).not.toHaveBeenCalled();

        // Clicking Clear filter clears and restores focus to the filter input.
        await fireEvent.click(screen.getByRole('button', { name: 'Clear filter' }));
        expect(document.activeElement).toBe(filterInput);

        await fireEvent.click(screen.getByRole('button', { name: 'Select visible (1)' }));
        expect(onsetitemsselected).toHaveBeenCalledWith(['cwm-0'], true);

        await fireEvent.click(screen.getByRole('button', { name: 'Switch to Volumes (1)' }));
        expect(ongranularity).toHaveBeenCalledWith('volumes');
    });
});
