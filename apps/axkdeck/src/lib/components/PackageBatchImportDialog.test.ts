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
const resultsSectionSource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/PackageBatchResultsSection.svelte'),
    'utf8',
);
const errorCalloutSource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/PackageBatchErrorCallout.svelte'),
    'utf8',
);
const conflictsCardSource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/PackageBatchConflictsCard.svelte'),
    'utf8',
);
const capacitySummarySource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/ImportCapacitySummary.svelte'),
    'utf8',
);
const capacityIssuesSource = readFileSync(
    resolve(process.cwd(), 'src/lib/components/ImportCapacityIssues.svelte'),
    'utf8',
);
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
        const blockedStatus = footer?.querySelector('[role="status"]');
        expect(blockedStatus?.textContent).toContain('Does not fit a3k sampler load target');
        expect(blockedStatus?.classList.contains('error-status')).toBe(true);
        expect(blockedStatus?.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
        const blockedAlert = screen.getByRole('alert', { name: 'Sampler load capacity' });
        expect(blockedAlert.classList.contains('capacity-summary-blocked')).toBe(true);
        expect(blockedAlert.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();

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

    it('pins review errors above the separately scrolling results region with stage-accurate copy', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                error: 'Package closure requires one known PROG_ASSIGNMENT_TO_SBNK relationship',
                errorStage: 'review' as const,
            },
        });

        const alert = screen.getByRole('alert');
        expect(alert.classList.contains('batch-error-card')).toBe(true);
        expect(alert.textContent).toContain('Import review failed');
        expect(alert.textContent).toContain('Package closure requires one known PROG_ASSIGNMENT_TO_SBNK relationship');
        expect(alert.textContent).toContain('No changes were written to the open image.');
        expect(alert.querySelector('.batch-error-message')?.getAttribute('tabindex')).toBe('0');
        expect(alert.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();

        const results = alert.closest('.batch-results');
        expect(results).toBeTruthy();
        expect(results?.getAttribute('aria-label')).toBe('Import results');
        expect(alert.closest('.batch-results-scroll')).toBeNull();

        const statusEl = screen.getByRole('status');
        expect(statusEl.textContent).toContain('Review failed — see error details above');
        expect(statusEl.classList.contains('error-status')).toBe(true);
        expect(statusEl.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();

        expect(styleRule(resultsSectionSource, '.batch-results')).toContain('overflow: hidden');
        expect(styleRule(resultsSectionSource, '.batch-results-scroll')).toContain('overflow-y: auto');
        expect(styleRule(resultsSectionSource, '.batch-results-scroll')).toContain('max-height: min(180px, 26vh)');
        expect(styleRule(errorCalloutSource, '.batch-error-message')).toContain('max-height: 96px');
        expect(styleRule(errorCalloutSource, '.batch-error-message')).toContain('overflow-y: auto');
        expect(styleRule(errorCalloutSource, '.batch-copy-button')).toContain('min-width: 96px');
        expect(errorCalloutSource).toContain('@media (forced-colors: active)');
        expect(errorCalloutSource).toContain('border: 2px solid Highlight');
        expect(conflictsCardSource).toContain('@media (forced-colors: active)');
        expect(conflictsCardSource).toContain('border: 1px solid ButtonBorder');
    });

    it('does not report readiness and shows rollback assurance on confirmed apply failure', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                error: 'Alteration journal storage is full',
                errorStage: 'apply' as const,
            },
        });

        expect(screen.queryByText('Ready to import')).toBeNull();
        const alert = screen.getByRole('alert');
        expect(alert.textContent).toContain('Import failed');
        expect(alert.textContent).toContain('Alteration journal storage is full');
        expect(alert.textContent).toContain('Original image was left unchanged.');
        expect(screen.getByRole('status').textContent).toContain('Import failed — no changes were written');
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        expect(screen.getByRole('button', { name: 'Review to proceed' }).hasAttribute('disabled')).toBe(false);
    });

    it('pins the error card above scrollable conflicts and supports Copy details with clipboard fallback', async () => {
        const writeText = vi.fn().mockResolvedValue(undefined);
        const originalClipboard = Object.getOwnPropertyDescriptor(navigator, 'clipboard');
        Object.defineProperty(navigator, 'clipboard', {
            value: { writeText },
            configurable: true,
        });
        try {
            const rendered = render(PackageBatchImportDialog, {
                props: {
                    ...props(),
                    plan: planWithRenameConflicts(),
                    error: 'Package closure failed',
                    errorStage: 'review' as const,
                },
            });

            const results = screen.getByLabelText('Import results');
            const errorCard = results.querySelector('.batch-error-card');
            const scrollRegion = results.querySelector('.batch-results-scroll');
            expect(errorCard).toBeTruthy();
            expect(scrollRegion).toBeTruthy();
            expect(scrollRegion?.getAttribute('tabindex')).toBe('0');
            expect(scrollRegion?.getAttribute('aria-label')).toBe('Import details');
            expect(errorCard?.parentElement).toBe(results);
            expect(scrollRegion?.contains(errorCard!)).toBe(false);
            expect(errorCard?.querySelector('[aria-live="polite"]')).toBeNull();

            const copyButton = screen.getByRole('button', { name: 'Copy details' });
            expect(copyButton.textContent).toContain('Copy details');
            await fireEvent.click(copyButton);
            await waitFor(() => expect(writeText).toHaveBeenCalledWith('Import review failed\nPackage closure failed'));
            expect(copyButton.textContent).toContain('Copied');
            const liveRegion = results.querySelector(':scope > span[aria-live="polite"]');
            expect(liveRegion?.textContent).toContain('Error details copied to clipboard');

            // Changing the error message resets copied state cleanly.
            await rendered.rerender({
                ...props(),
                plan: planWithRenameConflicts(),
                error: 'Different failure',
                errorStage: 'review' as const,
            });
            expect(screen.getByRole('button', { name: 'Copy details' }).textContent).toContain('Copy details');

            // Rejected clipboard write announces failure without entering Copied state.
            writeText.mockRejectedValueOnce(new Error('Clipboard denied'));
            await fireEvent.click(screen.getByRole('button', { name: 'Copy details' }));
            await waitFor(() => expect(liveRegion?.textContent).toContain('Could not copy error details'));
            expect(screen.getByRole('button', { name: 'Copy details' }).textContent).not.toContain('Copied');

            // Stale async clipboard resolution after prop change must not mark the new error as Copied.
            let resolveStaleCopy: (() => void) | undefined;
            writeText.mockImplementationOnce(
                () =>
                    new Promise<void>((resolveCopy) => {
                        resolveStaleCopy = resolveCopy;
                    }),
            );
            await fireEvent.click(screen.getByRole('button', { name: 'Copy details' }));
            await rendered.rerender({
                ...props(),
                plan: planWithRenameConflicts(),
                error: 'Newer error after click',
                errorStage: 'review' as const,
            });
            resolveStaleCopy?.();
            await Promise.resolve();
            expect(screen.getByRole('button', { name: 'Copy details' }).textContent).toContain('Copy details');
            expect(liveRegion?.textContent).toBe('');

            rendered.unmount();

            Object.defineProperty(navigator, 'clipboard', {
                value: undefined,
                configurable: true,
            });
            render(PackageBatchImportDialog, {
                props: {
                    ...props(),
                    error: 'Package closure failed',
                    errorStage: 'review' as const,
                },
            });
            expect(screen.queryByRole('button', { name: 'Copy details' })).toBeNull();
        } finally {
            if (originalClipboard) {
                Object.defineProperty(navigator, 'clipboard', originalClipboard);
            } else {
                Object.defineProperty(navigator, 'clipboard', { value: undefined, configurable: true });
            }
        }
    });

    it('renders choosing-stage upload and inspection errors alongside the source chooser', () => {
        render(PackageBatchImportDialog, {
            props: {
                ...props(),
                items: [],
                plan: null,
                status: 'choosing' as const,
                error: 'Select at most 256 packages at once',
                errorStage: 'choosing' as const,
            },
        });

        expect(screen.getByText('Choose packages')).toBeTruthy();
        const alert = screen.getByRole('alert');
        expect(alert.classList.contains('batch-error-card')).toBe(true);
        expect(alert.textContent).toContain('Could not load packages');
        expect(alert.textContent).toContain('Select at most 256 packages at once');
        expect(screen.getByRole('status').textContent).toContain('Could not load packages — see error details above');
        expect(screen.getByRole('status').querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
    });

    it('enforces DS-10 amber recovery callouts instead of rollback claims across unconfirmed, checking, refreshing, refresh-failed, and idle transitions', async () => {
        const currentProps = props();
        const checkableCompletion = new ImportCompletion({ waitForJob: vi.fn() }, {
            run: vi.fn(async (start: () => Promise<unknown>) => {
                await start();
                throw new Error('Connection closed');
            }),
        } as never);
        await checkableCompletion.run(
            async () => ({ jobId: 42, kind: 'import', status: 'running' }) as never,
            async () => undefined,
        );
        expect(checkableCompletion.phase).toBe('unconfirmed');
        expect(checkableCompletion.canCheck).toBe(true);

        const rendered = render(PackageBatchImportDialog, {
            props: {
                ...currentProps,
                completion: checkableCompletion,
                status: 'applying' as const,
                error: checkableCompletion.message,
                errorStage: 'apply' as const,
            },
        });

        const alert = screen.getByRole('alert');
        expect(alert.classList.contains('batch-error-card')).toBe(true);
        expect(alert.classList.contains('is-warning')).toBe(true);
        expect(alert.textContent).toContain('Import outcome unconfirmed');
        expect(alert.textContent).toContain('Choose Check status below.');
        expect(alert.textContent).not.toContain('Original image was left unchanged');
        expect(screen.getByRole('status').classList.contains('warning-status')).toBe(true);
        expect(screen.getByRole('status').textContent).toContain('Import outcome unconfirmed: Connection closed');
        expect(screen.getByRole('button', { name: 'Cancel' }).hasAttribute('disabled')).toBe(true);
        expect(screen.getByRole('button', { name: 'Check status' }).hasAttribute('disabled')).toBe(false);
        expect(screen.queryByRole('button', { name: 'Review to proceed' })).toBeNull();

        // Intermediate checking phase stays amber and disables Check status.
        checkableCompletion.phase = 'checking';
        checkableCompletion.message = 'Checking import status';
        await rendered.rerender({
            ...currentProps,
            completion: checkableCompletion,
            status: 'applying' as const,
            error: 'Import outcome unconfirmed: Connection closed',
            errorStage: 'apply' as const,
        });
        expect(screen.getByRole('alert').classList.contains('is-warning')).toBe(true);
        expect(screen.getByRole('alert').textContent).toContain('Checking import status');
        expect(screen.getByRole('button', { name: 'Check status' }).hasAttribute('disabled')).toBe(true);

        // Unconfirmed without a job reference disables Check status and uses fallback hint.
        currentProps.completion.phase = 'unconfirmed';
        currentProps.completion.message = 'Import outcome unconfirmed: Lost transport';
        await rendered.rerender({
            ...currentProps,
            status: 'applying' as const,
            error: currentProps.completion.message,
            errorStage: 'apply' as const,
        });
        expect(screen.getByRole('alert').textContent).toContain('until you verify whether the image was updated');
        expect(screen.getByRole('button', { name: 'Check status' }).hasAttribute('disabled')).toBe(true);

        // Post-write refreshing and refresh-failed phases stay amber and never claim unchanged.
        currentProps.completion.phase = 'refreshing';
        currentProps.completion.message = 'Import saved; refreshing workspace';
        await rendered.rerender({
            ...currentProps,
            status: 'applying' as const,
            error: currentProps.completion.message,
            errorStage: 'apply' as const,
        });
        expect(screen.getByRole('alert').classList.contains('is-warning')).toBe(true);
        expect(screen.getByRole('alert').textContent).toContain('Import saved — refreshing workspace');
        expect(screen.getByRole('button', { name: 'Refresh' }).hasAttribute('disabled')).toBe(true);

        currentProps.completion.phase = 'refresh-failed';
        currentProps.completion.message = 'Import saved; refresh failed: Timed out';
        await rendered.rerender({
            ...currentProps,
            status: 'applying' as const,
            error: currentProps.completion.message,
            errorStage: 'apply' as const,
        });

        const refreshAlert = screen.getByRole('alert');
        expect(refreshAlert.classList.contains('is-warning')).toBe(true);
        expect(refreshAlert.textContent).toContain('Import saved — refresh failed');
        expect(refreshAlert.textContent).toContain('Your changes were written to the image.');
        expect(refreshAlert.textContent).not.toContain('Original image was left unchanged');
        expect(screen.getByRole('status').classList.contains('warning-status')).toBe(true);
        const refreshFooter = screen.getByRole('button', { name: 'Refresh' }).closest('footer');
        expect(
            Array.from(refreshFooter?.querySelectorAll('button') ?? []).map((button) => button.textContent?.trim()),
        ).toEqual(['Close', 'Refresh']);

        // Settling back to idle confirmed failure switches cleanly to crimson Import failed with rollback assurance.
        currentProps.completion.phase = 'idle';
        currentProps.completion.message = '';
        await rendered.rerender({
            ...currentProps,
            status: 'ready' as const,
            error: 'Alteration journal storage is full',
            errorStage: 'apply' as const,
        });
        const settledAlert = screen.getByRole('alert');
        expect(settledAlert.classList.contains('is-warning')).toBe(false);
        expect(settledAlert.textContent).toContain('Import failed');
        expect(settledAlert.textContent).toContain('Original image was left unchanged.');
        expect(screen.getByRole('status').textContent).toContain('Import failed — no changes were written');
    });

    it('renders blocking plan issues in a crimson card with optional source labels and Copy issues', async () => {
        const writeText = vi.fn().mockResolvedValue(undefined);
        const originalClipboard = Object.getOwnPropertyDescriptor(navigator, 'clipboard');
        Object.defineProperty(navigator, 'clipboard', {
            value: { writeText },
            configurable: true,
        });
        try {
            const blocked = structuredClone(plan);
            blocked.valid = false;
            blocked.conflicts = [
                {
                    code: 'PROGRAM_LIMIT_EXCEEDED',
                    message: 'Destination volume already has 128 programs',
                    packageIndex: 0,
                    rootIndex: 0,
                    packageId: 'package-0',
                    nodeId: 'prog-1',
                    partitionIndex: 0,
                    groupName: '',
                    volumeName: 'L-CD701 Rhythm 6',
                    rawGroup: '',
                    rawVolume: '',
                },
                {
                    code: 'PARTITION_READ_ONLY',
                    message: 'Target partition metadata is read-only',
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

            const rendered = render(PackageBatchImportDialog, { props: { ...props(), plan: blocked } });

            const card = screen.getByRole('alert');
            expect(card.classList.contains('batch-conflicts')).toBe(true);
            expect(card.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
            expect(card.textContent).toContain('2 issues prevent import');
            expect(card.querySelector('[aria-live="polite"]')).toBeNull();

            const rows = Array.from(card.querySelectorAll('.batch-conflict-row'));
            expect(rows).toHaveLength(2);
            expect(rows[0]?.querySelector('.batch-conflict-source')?.textContent).toBe('L-CD701 Rhythm 6');
            expect(rows[0]?.textContent).toContain('Destination volume already has 128 programs');
            expect(rows[1]?.querySelector('.batch-conflict-source')).toBeNull();
            expect(rows[1]?.textContent).toContain('Target partition metadata is read-only');

            const statusEl = screen.getByRole('status');
            expect(statusEl.textContent).toContain('2 issues prevent import');
            expect(statusEl.classList.contains('error-status')).toBe(true);
            expect(statusEl.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
            expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);

            const copyButton = screen.getByRole('button', { name: 'Copy issues' });
            await fireEvent.click(copyButton);
            await waitFor(() =>
                expect(writeText).toHaveBeenCalledWith(
                    '2 issues prevent import\n[L-CD701 Rhythm 6] Destination volume already has 128 programs\nTarget partition metadata is read-only',
                ),
            );
            expect(copyButton.textContent).toContain('Copied');

            // Singular grammar ("1 issue prevents import") and fallback source label from conflictItems[packageIndex].
            const singleBlocked = structuredClone(plan);
            singleBlocked.valid = false;
            singleBlocked.conflicts = [
                {
                    code: 'PROGRAM_LIMIT_EXCEEDED',
                    message: 'Only one blocker remains',
                    packageIndex: 0,
                    rootIndex: 0,
                    packageId: 'package-0',
                    nodeId: 'prog-1',
                    partitionIndex: 0,
                    groupName: '',
                    volumeName: '',
                    rawGroup: '',
                    rawVolume: '',
                },
            ];
            await rendered.rerender({ ...props(), plan: singleBlocked });
            const singleCard = screen.getByRole('alert');
            expect(singleCard.textContent).toContain('1 issue prevents import');
            expect(singleCard.querySelector('.batch-conflict-source')?.textContent).toBe('Drums');
            expect(screen.getByRole('status').textContent).toContain('1 issue prevents import');
            expect(screen.getByRole('button', { name: 'Copy issues' }).textContent).toContain('Copy issues');

            writeText.mockRejectedValueOnce(new Error('Clipboard unavailable'));
            await fireEvent.click(screen.getByRole('button', { name: 'Copy issues' }));
            await waitFor(() =>
                expect(
                    screen.getByLabelText('Import details').querySelector('span[aria-live="polite"]')?.textContent,
                ).toContain('Could not copy import issues'),
            );
        } finally {
            if (originalClipboard) {
                Object.defineProperty(navigator, 'clipboard', originalClipboard);
            } else {
                Object.defineProperty(navigator, 'clipboard', { value: undefined, configurable: true });
            }
        }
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
        const statusEl = screen.getByRole('status');
        expect(statusEl.classList.contains('error-status')).toBe(true);
        expect(statusEl.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
        expect(tableSource).toContain('border-color: var(--color-danger-border)');
    });

    it('highlights sampler load capacity rejections in a crimson callout and danger footer status', async () => {
        const capacityBlocked = structuredClone(plan);
        capacityBlocked.capacity = {
            target: 'A3000',
            allowed: false,
            reports: [
                {
                    baseline: 'FRESH_POWER_ON_WIPE_VOLUME_LOAD',
                    objectCounts: [],
                    partitionIndex: 0,
                    volumeDirectoryId: 1,
                    volumeName: 'foo4',
                    profiles: [
                        {
                            target: 'A3000',
                            status: 'DOES_NOT_FIT',
                            baselineBytes: 0,
                            baselineSlots: 0,
                            peakBytes: null,
                            minimumResidentBytes: 0,
                            minimumResidentSlots: null,
                            residentBytes: null,
                            parameterByteLimit: 524288,
                            peakSlots: null,
                            sharedObjectSlotLimit: 128,
                            reasons: [
                                {
                                    code: 'SHARED_SLOTS_EXHAUSTED',
                                    message: 'A clean load cannot allocate SBNK/GUF109 2 (object metadata).',
                                },
                            ],
                        },
                    ],
                },
            ],
        };

        const currentProps = props();
        const rendered = render(PackageBatchImportDialog, { props: { ...currentProps, plan: capacityBlocked } });

        const alert = screen.getByRole('alert', { name: 'Sampler load capacity' });
        expect(alert.classList.contains('capacity-summary-blocked')).toBe(true);
        expect(alert.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
        expect(alert.textContent).toContain('Does not fit a3k sampler load target');
        expect(alert.textContent).toContain(
            'foo4: Does not fit · at least 0 B / 512 KiB · shared slots unavailable. A clean load cannot allocate SBNK/GUF109 2 (object metadata).',
        );
        expect(alert.textContent).toContain('Switch Sampler load target to a4k/a5k above');
        expect(alert.querySelector('.capacity-alert-detail')?.getAttribute('tabindex')).toBe('0');

        const statusEl = screen.getByRole('status');
        expect(statusEl.textContent).toContain('Does not fit a3k sampler load target');
        expect(statusEl.classList.contains('error-status')).toBe(true);
        expect(statusEl.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
        expect(screen.getByRole('button', { name: 'Import' }).hasAttribute('disabled')).toBe(true);

        // Switching to a4k/a5k clears the stale a3k danger alert and shows a4k/a5k guidance if rejected too.
        currentProps.completion.capacity.target = 'A4000_A5000';
        const a4kBlocked = structuredClone(capacityBlocked);
        a4kBlocked.capacity = {
            target: 'A4000_A5000',
            allowed: false,
            reports: [
                {
                    baseline: 'FRESH_POWER_ON_WIPE_VOLUME_LOAD',
                    objectCounts: [],
                    partitionIndex: 0,
                    volumeDirectoryId: 1,
                    volumeName: 'foo4',
                    profiles: [
                        {
                            target: 'A4000_A5000',
                            status: 'DOES_NOT_FIT',
                            baselineBytes: 0,
                            baselineSlots: 0,
                            peakBytes: 1200000,
                            minimumResidentBytes: 1200000,
                            minimumResidentSlots: 512,
                            residentBytes: 1200000,
                            parameterByteLimit: 1048576,
                            peakSlots: 512,
                            sharedObjectSlotLimit: 512,
                            reasons: [
                                {
                                    code: 'PARAMETER_MEMORY_EXCEEDED',
                                    message: 'Parameter memory exceeds 1 MiB.',
                                },
                            ],
                        },
                    ],
                },
            ],
        };
        await rendered.rerender({ ...currentProps, plan: a4kBlocked });
        const a4kAlert = screen.getByRole('alert', { name: 'Sampler load capacity' });
        expect(a4kAlert.textContent).toContain('Does not fit a4k/a5k sampler load target');
        expect(a4kAlert.textContent).toContain('Reduce selected items or split across volumes, then review again.');
        expect(screen.getByRole('status').textContent).toContain('Does not fit a4k/a5k sampler load target');

        expect(capacitySummarySource).toContain('border-left: 3px solid var(--color-danger-border)');
        expect(capacitySummarySource).toContain('@media (forced-colors: active)');
        expect(capacitySummarySource).toContain('border: 2px solid Highlight');
    });

    it('renders partition space issues in a crimson danger card and sets danger footer status', () => {
        const spaceBlocked = structuredClone(plan);
        spaceBlocked.valid = false;
        spaceBlocked.conflicts = [capacityConflict(0, 'wave-0'), capacityConflict(0, 'wave-1')];

        render(PackageBatchImportDialog, { props: { ...props(), plan: spaceBlocked } });

        const spaceAlert = screen.getByRole('alert', { name: 'Partition space issues' });
        expect(spaceAlert.classList.contains('capacity-issues-card')).toBe(true);
        expect(spaceAlert.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();
        expect(spaceAlert.textContent).toContain('Not enough space on Partition 1');

        const statusEl = screen.getByRole('status');
        expect(statusEl.textContent).toContain('Not enough space on destination partition');
        expect(statusEl.classList.contains('error-status')).toBe(true);
        expect(statusEl.querySelector('[data-icon="triangle-alert"]')).toBeTruthy();

        expect(capacityIssuesSource).toContain('border-left: 3px solid var(--color-danger-border)');
        expect(capacityIssuesSource).toContain('@media (forced-colors: active)');
        expect(capacityIssuesSource).toContain('border: 2px solid Highlight');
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
        expect(screen.queryByLabelText('Large library selection guidance')).toBeNull();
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

        await fireEvent.click(screen.getByRole('button', { name: 'Volumes (1)' }));
        expect(ongranularity).toHaveBeenCalledWith('volumes');
    });

    it('virtualizes large staged program lists (2,000 rows) into a bounded DOM window that updates on scroll', async () => {
        const stagedPrograms = Array.from({ length: 2000 }, (_, idx) => ({
            stagedItemId: `prog-${idx + 1}`,
            sourceImageIndex: Math.floor(idx / 500),
            sourceFilename: `Akai ${Math.floor(idx / 500) + 1}.hds`,
            packageKind: 'PROGRAM' as const,
            rootKind: 'PROG' as const,
            displayName: `${String(idx + 1).padStart(4, '0')} Patch ${idx + 1}`,
            sourceVolumeName: `Vol ${Math.floor(idx / 125) + 1}`,
            parentVolumeItemId: `vol-${Math.floor(idx / 125) + 1}`,
            objectCount: 4,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 1, waveData: 1, sequences: 0 },
            totalPayloadBytes: 4096,
            valid: true,
            issues: [],
        }));
        const programRows: BatchPackageItem[] = stagedPrograms.map((entry, idx) => ({
            id: `cwm-big-${idx}`,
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
                sourceImageIndex: entry.sourceImageIndex,
                stagedItemId: entry.stagedItemId,
                valid: true,
            },
            upload: null,
            localPath: null,
        }));

        const baseProps = {
            ...props(),
            items: programRows,
            plan: null,
            destinationStrategy: 'shared' as const,
            destinationMode: 'existing' as const,
            destinationVolumeName: 'Existing',
            separateVolumesAvailable: false,
            hasUnvalidatedChanges: true,
            filterQuery: '',
            stagedConvertWithMossOrigin: {
                stagedImportId: 'staged-2000',
                sourceFormatLabel: 'Akai S1000 / S3000',
                libraryName: 'Akai-CDROM-1XL',
                volumes: [],
                items: stagedPrograms,
                granularity: 'programs' as const,
                warnings: [],
            },
            onfilterquery: vi.fn(),
        };

        const rendered = render(PackageBatchImportDialog, { props: baseProps });

        const table = screen.getByRole('table', { name: 'Programs to import' });
        expect(table.getAttribute('aria-rowcount')).toBe('2001');
        expect(screen.getByText('Showing 2000 of 2000 programs')).toBeTruthy();

        const rowsContainer = table.querySelector<HTMLElement>('.batch-table-rows')!;
        Object.defineProperty(rowsContainer, 'clientHeight', { value: 360, configurable: true });
        const initialRows = rowsContainer.querySelectorAll('.batch-table-row');
        expect(initialRows.length).toBeGreaterThan(0);
        expect(initialRows.length).toBeLessThan(60);
        expect(screen.getByText('0001 Patch 1')).toBeTruthy();
        expect(screen.queryByText('1500 Patch 1500')).toBeNull();

        // Scrolling down renders rows near the middle while keeping DOM row count bounded.
        rowsContainer.scrollTop = 30000;
        await fireEvent.scroll(rowsContainer);
        await waitFor(() => {
            expect(screen.queryByText('0001 Patch 1')).toBeNull();
            expect(rowsContainer.querySelectorAll('.batch-table-row').length).toBeLessThan(60);
        });

        // Scrolling all the way past the nominal estimated scrollHeight (e.g. due to 1px borders or wrapped rows)
        // must stay pinned at the bottom showing the final row and NEVER snap back to scrollTop = 0.
        rowsContainer.scrollTop = 60250;
        await fireEvent.scroll(rowsContainer);
        await waitFor(() => {
            expect(screen.getByText('2000 Patch 2000')).toBeTruthy();
        });
        expect(rowsContainer.scrollTop).toBe(60250);

        // Filtering a scrolled 2,000-row list down to <=60 matches resets scrollTop cleanly to 0.
        await rendered.rerender({ ...baseProps, filterQuery: '0001 Patch 1' });
        await waitFor(() => {
            expect(screen.getByText('0001 Patch 1')).toBeTruthy();
            expect(rowsContainer.scrollTop).toBe(0);
        });
    });

    it('renders progress bar while applying and completion panel with focused Done and Escape dismissal', async () => {
        const completion = new ImportCompletion(
            { waitForJob: vi.fn() },
            new JobController({ waitForJob: vi.fn(), cancelJob: vi.fn() }),
        );
        completion.phase = 'importing';
        completion.progressLabel = 'Importing portable package object';
        completion.progressPercent = 65;
        const oncancel = vi.fn();
        const base = {
            ...props(),
            completion,
            status: 'applying' as const,
            oncancel,
        };
        const rendered = render(PackageBatchImportDialog, { props: base });

        expect(screen.getByRole('progressbar', { name: 'Importing portable package object: 65%' })).toBeTruthy();
        expect(screen.getByText('65%')).toBeTruthy();
        expect(screen.getAllByRole('status')).toHaveLength(1);

        completion.phase = 'completed';
        completion.progressPercent = 100;
        completion.message = 'Import complete';
        completion.summary = {
            headline: 'Packages imported',
            detail: 'Imported 2 programs · 8 samples from 2 packages into Drums.',
            rows: [
                { label: 'Imported', value: '2 programs · 8 samples' },
                { label: 'Destination', value: 'Drums', mono: true },
            ],
            warnings: ['Skipped 1 duplicate wave'],
        };
        await rendered.rerender({ ...base, completion });

        expect(screen.getByText('Packages imported')).toBeTruthy();
        expect(screen.getByText('Skipped 1 duplicate wave')).toBeTruthy();
        const doneButton = screen.getByRole('button', { name: 'Done' });
        expect(doneButton.classList.contains('primary-button')).toBe(true);
        await waitFor(() => expect(document.activeElement).toBe(doneButton));
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        expect(oncancel).toHaveBeenCalledOnce();
    });
});
