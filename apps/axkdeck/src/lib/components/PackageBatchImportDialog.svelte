<script lang="ts">
    import { importCapacityGroups, isImportSpaceConflict } from '../importCapacity';
    import ImportCapacityIssues from './ImportCapacityIssues.svelte';
    import type { ImportCompletion } from '../../features/import/importCompletion.svelte';
    import { tick } from 'svelte';
    import type {
        BatchPackageItem,
        PackageBatchDestinationStrategy,
        StagedConvertWithMossOrigin,
    } from '../../features/import/packageBatchTypes';
    import type {
        ImportDestinationMode,
        ImportPartitionOption,
        ImportVolumeOption,
    } from '../../features/import/packageDestinations';
    import { formatStoredSize } from '../formatBytes';
    import { modal } from '../modal';
    import type { ImageSessionPackageImportPlan, PackageOpaqueSequenceDecision } from '../transport';
    import Icon from './Icon.svelte';
    import ImportSourceChoice from './ImportSourceChoice.svelte';
    import PackageBatchConflictControls from './PackageBatchConflictControls.svelte';
    import PackageBatchDestinationChooser from './PackageBatchDestinationChooser.svelte';
    import ImportCapacityControl from './ImportCapacityControl.svelte';
    import PackageBatchItemsTable from './PackageBatchItemsTable.svelte';

    const renameConflictCodes = new Set([
        'SFS_NAME_CONFLICT',
        'SFS_TARGET_NAME_AMBIGUOUS',
        'FAT12_NAME_CONFLICT',
        'FAT12_TARGET_NAME_AMBIGUOUS',
        'ISO9660_NAME_CONFLICT',
        'ISO9660_TARGET_NAME_AMBIGUOUS',
    ]);

    interface Props {
        completion: ImportCompletion;
        onrecover: () => void;
        desktop: boolean;
        canChangeSources: boolean;
        stagedConvertWithMossOrigin?: StagedConvertWithMossOrigin | null;
        items: BatchPackageItem[];
        plan: ImageSessionPackageImportPlan | null;
        destinationStrategy: PackageBatchDestinationStrategy;
        destinationMode: ImportDestinationMode;
        destinationPartitionIndex: number | null;
        destinationVolumeName: string;
        partitionOptions: ImportPartitionOption[];
        volumeOptions: ImportVolumeOption[];
        separateVolumesAvailable: boolean;
        volumeNames: Record<string, string>;
        renames: Record<string, string>;
        programSlots: Record<string, number>;
        opaqueSequenceActions: Record<string, PackageOpaqueSequenceDecision['action']>;
        hasUnvalidatedChanges: boolean;
        status: 'choosing' | 'loading' | 'planning' | 'ready' | 'applying';
        completedFiles: number;
        totalFiles: number;
        progress: number;
        error: string;
        onchooseworkspace: () => void;
        onchooselocal: () => void;
        ondestinationstrategy: (strategy: PackageBatchDestinationStrategy) => void;
        ondestinationmode: (mode: ImportDestinationMode) => void;
        ondestinationvolume: (partitionIndex: number | null, volumeName: string) => void;
        ondestinationpartition: (partitionIndex: number) => void;
        ondestinationname: (name: string) => void;
        onrenamevolume: (itemId: string, name: string) => void;
        onrename: (itemId: string, nodeId: string, name: string) => void;
        onprogramslot: (itemId: string, nodeId: string, slot: number) => void;
        onprogramstart: (placementId: string, start: number) => void;
        ontoggleselected: (itemId: string, selected: boolean) => void;
        ontoggleall: (selected: boolean) => void;
        onopaquesequenceaction: (
            itemId: string,
            nodeId: string,
            action: PackageOpaqueSequenceDecision['action'],
        ) => void;
        onreplan: () => Promise<void>;
        oncancel: () => void;
        onconfirm: () => void;
    }

    let {
        completion,
        onrecover,
        desktop,
        canChangeSources,
        stagedConvertWithMossOrigin = null,
        items,
        plan,
        destinationStrategy,
        destinationMode,
        destinationPartitionIndex,
        destinationVolumeName,
        partitionOptions,
        volumeOptions,
        separateVolumesAvailable,
        volumeNames,
        renames,
        programSlots,
        opaqueSequenceActions,
        hasUnvalidatedChanges,
        status,
        completedFiles,
        totalFiles,
        progress,
        error,
        onchooseworkspace,
        onchooselocal,
        ondestinationstrategy,
        ondestinationmode,
        ondestinationvolume,
        ondestinationpartition,
        ondestinationname,
        onrenamevolume,
        onrename,
        onprogramslot,
        onprogramstart,
        ontoggleselected,
        ontoggleall,
        onopaquesequenceaction,
        onreplan,
        oncancel,
        onconfirm,
    }: Props = $props();
    let batchPackageContent = $state<HTMLDivElement>();
    let batchResults = $state<HTMLElement>();

    const busy = $derived(status === 'loading' || status === 'planning' || status === 'applying');
    const locked = $derived(completion.phase !== 'refresh-failed' && (completion.locked || status === 'applying'));
    const changeSources = $derived(items.some((item) => item.localPath !== null) ? onchooselocal : onchooseworkspace);
    const selectedItems = $derived(items.filter((item) => item.selected));
    const selectedCount = $derived(selectedItems.length);
    const displayPlan = $derived.by(() => {
        if (!plan || plan.packages.length !== selectedItems.length) return null;
        return plan.packages.every(
            (summary, packageIndex) =>
                summary.packageIndex === packageIndex &&
                summary.packageId === selectedItems[packageIndex]?.inspection.packageId,
        )
            ? plan
            : null;
    });
    const canImport = $derived(
        !locked &&
            !busy &&
            status === 'ready' &&
            Boolean(plan?.valid) &&
            !hasUnvalidatedChanges &&
            selectedCount > 0 &&
            !error &&
            !!plan &&
            plan.capacity.target === completion.capacity.target &&
            plan.capacity.allowed,
    );
    const needsReview = $derived(
        status !== 'applying' &&
            completion.phase !== 'importing' &&
            (status === 'loading' ||
                status === 'planning' ||
                hasUnvalidatedChanges ||
                selectedCount === 0 ||
                !plan ||
                Boolean(error) ||
                plan.capacity.target !== completion.capacity.target),
    );
    const summaries = $derived(displayPlan?.packages ?? []);
    const totalObjects = $derived(
        displayPlan
            ? summaries.reduce((total, item) => total + item.objectCount, 0)
            : selectedItems.reduce((total, item) => total + item.inspection.objects.length, 0),
    );
    const totalPayload = $derived(
        displayPlan
            ? summaries.reduce((total, item) => total + item.payloadBytes, 0)
            : selectedItems.reduce((total, item) => total + item.inspection.totalPayloadBytes, 0),
    );
    const placementNodes = $derived(
        new Set(
            displayPlan?.programSlotPlacements.flatMap((placement) =>
                placement.mappings.map((mapping) => `${mapping.packageIndex}:${mapping.nodeId}`),
            ) ?? [],
        ),
    );
    const actionableRenameNodes = $derived(
        new Set(
            displayPlan?.actions
                .filter((action) => action.actions.includes('CONFLICT'))
                .map((action) => `${action.packageIndex}:${action.nodeId}`) ?? [],
        ),
    );
    const visibleConflicts = $derived(
        displayPlan?.conflicts.filter(
            (conflict) =>
                !isImportSpaceConflict(conflict) &&
                conflict.code !== 'OPAQUE_SEQUENCE_DECISION_REQUIRED' &&
                conflict.code !== 'SFS_RECORD_CAPACITY_EXHAUSTED' &&
                !(
                    renameConflictCodes.has(conflict.code) &&
                    (placementNodes.has(`${conflict.packageIndex}:${conflict.nodeId}`) ||
                        actionableRenameNodes.has(`${conflict.packageIndex}:${conflict.nodeId}`))
                ),
        ) ?? [],
    );
    const capacityGroups = $derived(importCapacityGroups(displayPlan?.conflicts ?? [], partitionOptions));
    const showResults = $derived(
        Boolean(error) ||
            (Boolean(displayPlan) &&
                (capacityGroups.length > 0 ||
                    visibleConflicts.length > 0 ||
                    actionableRenameNodes.size > 0 ||
                    (displayPlan?.opaqueSequences.length ?? 0) > 0 ||
                    (displayPlan?.programSlotPlacements.length ?? 0) > 0)),
    );
    const footerStatus = $derived.by(() => {
        if (status === 'loading') return 'Preparing packages…';
        if (status === 'planning') return 'Reviewing import';
        if (status === 'applying') return 'Importing packages…';
        if (error) return 'Import failed';
        if (hasUnvalidatedChanges) {
            if (selectedCount === 0) return 'Select at least one package';
            return displayPlan ? 'Review import issues' : 'Review changes before importing';
        }
        if (plan && plan.capacity.target !== completion.capacity.target) {
            return selectedCount === 0 ? 'Select at least one package' : 'Review changes before importing';
        }
        if (visibleConflicts.length > 0) {
            return `${visibleConflicts.length} issue${visibleConflicts.length === 1 ? '' : 's'} prevent import`;
        }
        if (canImport) return 'Ready to import';
        if (plan) return 'Review import issues';
        return 'Choose packages to import';
    });

    function opaqueKey(itemId: string, nodeId: string): string {
        return `${itemId}:${nodeId}`;
    }

    async function replanAndRevealSummary(): Promise<void> {
        try {
            await onreplan();
        } catch {
            return;
        }
        await tick();
        if (error) return;
        const tableRows = batchPackageContent?.querySelector<HTMLElement>('.batch-table-rows');
        if (tableRows) tableRows.scrollTop = 0;
        if (batchResults) batchResults.scrollTop = 0;
    }
</script>

<div class="dialog-backdrop" role="presentation">
    <div
        class="dialog-shell dialog-shell-wide batch-package-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="batch-package-title"
        use:modal={{ onescape: locked ? undefined : oncancel }}
    >
        <header class="dialog-header">
            <div>
                <Icon name="archive" size={16} />
                <h2 id="batch-package-title">Import packages</h2>
            </div>
            <button class="icon-button" type="button" aria-label="Close" disabled={locked} onclick={oncancel}
                ><Icon name="close" size={15} /></button
            >
        </header>

        <div class="batch-package-content" bind:this={batchPackageContent}>
            {#if items.length === 0 && status === 'choosing'}
                <ImportSourceChoice
                    label="Package sources"
                    heading="Choose packages"
                    description="Import portable axklib packages or A3K archives into the open SFS image."
                    workspaceDetail="Select one or more package files"
                    computerDetail="Select local package files and upload them"
                    computerAvailable={desktop}
                    {onchooseworkspace}
                    {onchooselocal}
                />
            {:else if status === 'loading'}
                <section class="batch-progress" aria-live="polite">
                    <strong>Preparing packages</strong>
                    <progress value={Math.max(completedFiles, progress)} max={Math.max(1, totalFiles)}></progress>
                    <small>{completedFiles} of {totalFiles} files inspected</small>
                </section>
            {:else}
                {#if stagedConvertWithMossOrigin}
                    <section class="batch-cwm-origin" aria-label="ConvertWithMoss source">
                        <div class="batch-cwm-origin-main">
                            <Icon name="check" size={14} />
                            <strong
                                >Converted from {stagedConvertWithMossOrigin.sourceFormatLabel} via ConvertWithMoss · {items.length}
                                A-Series {items.length === 1 ? 'volume' : 'volumes'} staged for import</strong
                            >
                        </div>
                        <small>Staging released automatically on close</small>
                        {#if stagedConvertWithMossOrigin.warnings.length > 0}
                            <ul class="batch-cwm-warnings" aria-label="ConvertWithMoss warnings">
                                {#each stagedConvertWithMossOrigin.warnings as warning, index (index)}
                                    <li>
                                        <Icon name="triangle-alert" size={12} />
                                        <span>Warning: {warning}</span>
                                    </li>
                                {/each}
                            </ul>
                        {/if}
                    </section>
                {/if}
                <section class="batch-summary" aria-label="Batch summary">
                    <div>
                        <strong
                            >{selectedCount} of {items.length} package{items.length === 1 ? '' : 's'} selected</strong
                        >
                        <small>
                            {destinationStrategy === 'separate'
                                ? `${selectedCount} volume${selectedCount === 1 ? '' : 's'} will be created`
                                : `${selectedCount} package${selectedCount === 1 ? '' : 's'} will be imported into one volume`}
                            · {totalObjects} objects · {formatStoredSize(totalPayload)}
                        </small>
                    </div>
                    {#if canChangeSources}<button
                            class="secondary-button"
                            type="button"
                            disabled={busy}
                            onclick={changeSources}>Change files</button
                        >{/if}
                </section>

                <ImportCapacityControl
                    review={completion.capacity}
                    admission={plan?.capacity}
                    disabled={busy || locked}
                    onchange={() => void onreplan()}
                />
                <PackageBatchDestinationChooser
                    strategy={destinationStrategy}
                    mode={destinationMode}
                    partitionIndex={destinationPartitionIndex}
                    volumeName={destinationVolumeName}
                    partitions={partitionOptions}
                    volumes={volumeOptions}
                    separateAvailable={separateVolumesAvailable}
                    disabled={busy}
                    onstrategy={ondestinationstrategy}
                    onmode={ondestinationmode}
                    onvolume={ondestinationvolume}
                    onpartition={ondestinationpartition}
                    onname={ondestinationname}
                />

                <div class="batch-workspace">
                    <div class="batch-table-region">
                        <PackageBatchItemsTable
                            {items}
                            plan={displayPlan}
                            {destinationStrategy}
                            {destinationVolumeName}
                            {volumeNames}
                            {hasUnvalidatedChanges}
                            {busy}
                            {onrenamevolume}
                            {ontoggleselected}
                            {ontoggleall}
                        />
                    </div>

                    {#if showResults}
                        <section class="batch-results" aria-label="Import results" bind:this={batchResults}>
                            <ImportCapacityIssues groups={capacityGroups} />
                            {#if displayPlan?.opaqueSequences.length}
                                <section class="batch-sequence-decisions" aria-label="Sequence decisions">
                                    {#each displayPlan.opaqueSequences as sequence (`${sequence.packageIndex}:${sequence.nodeId}`)}
                                        {@const packageIndex = sequence.packageIndex ?? 0}
                                        {@const item = selectedItems[packageIndex]}
                                        {@const selected = item
                                            ? (opaqueSequenceActions[opaqueKey(item.id, sequence.nodeId)] ??
                                              sequence.action)
                                            : sequence.action}
                                        {#if item}<fieldset>
                                                <legend
                                                    >Sequence “{sequence.name || 'Unnamed'}” could not be decoded</legend
                                                >
                                                <small
                                                    >Choose whether to preserve its original bytes or leave it out.</small
                                                >
                                                <label>
                                                    <input
                                                        type="radio"
                                                        name={`batch-sequence-${packageIndex}-${sequence.nodeId}`}
                                                        checked={selected === 'PRESERVE_UNCHANGED'}
                                                        disabled={busy}
                                                        onchange={() =>
                                                            onopaquesequenceaction(
                                                                item.id,
                                                                sequence.nodeId,
                                                                'PRESERVE_UNCHANGED',
                                                            )}
                                                    />
                                                    Preserve unchanged
                                                </label>
                                                <label>
                                                    <input
                                                        type="radio"
                                                        name={`batch-sequence-${packageIndex}-${sequence.nodeId}`}
                                                        checked={selected === 'SKIP'}
                                                        disabled={busy}
                                                        onchange={() =>
                                                            onopaquesequenceaction(item.id, sequence.nodeId, 'SKIP')}
                                                    />
                                                    Skip Sequence
                                                </label>
                                            </fieldset>{/if}
                                    {/each}
                                </section>
                            {/if}

                            {#if displayPlan}
                                <PackageBatchConflictControls
                                    items={selectedItems}
                                    plan={displayPlan}
                                    {renames}
                                    {programSlots}
                                    disabled={busy}
                                    {onrename}
                                    {onprogramslot}
                                    {onprogramstart}
                                />
                            {/if}

                            {#if visibleConflicts.length > 0}
                                <section class="batch-conflicts" role="alert">
                                    <strong
                                        >{visibleConflicts.length} issue{visibleConflicts.length === 1 ? '' : 's'} prevent
                                        import</strong
                                    >
                                    {#each visibleConflicts as conflict (`${conflict.packageIndex}:${conflict.code}:${conflict.nodeId}`)}
                                        <p>{conflict.message}</p>
                                    {/each}
                                </section>
                            {/if}
                            {#if error}<p class="dialog-error" role="alert">{error}</p>{/if}
                        </section>
                    {/if}
                </div>
            {/if}
        </div>

        <footer class="dialog-footer">
            <p
                class:error-status={Boolean(error)}
                class="dialog-footer-status"
                role="status"
                title={footerStatus}
                aria-live="polite"
            >
                {completion.message || footerStatus}
            </p>
            <div class="dialog-footer-actions">
                <button class="secondary-button" type="button" disabled={locked} onclick={oncancel}
                    >{completion.phase === 'refresh-failed' ? 'Close' : 'Cancel'}</button
                >
                {#if ['unconfirmed', 'checking', 'refresh-failed', 'refreshing'].includes(completion.phase)}
                    <button
                        class="primary-button"
                        type="button"
                        disabled={completion.busy || (completion.phase === 'unconfirmed' && !completion.canCheck)}
                        onclick={onrecover}
                        >{['unconfirmed', 'checking'].includes(completion.phase) ? 'Check status' : 'Refresh'}</button
                    >
                {:else if items.length > 0}
                    {#if needsReview}
                        <button
                            class="primary-button"
                            type="button"
                            data-dialog-initial-focus={stagedConvertWithMossOrigin ? '' : undefined}
                            disabled={busy || selectedCount === 0}
                            onclick={() => void replanAndRevealSummary()}>Review to proceed</button
                        >
                    {:else}
                        <button
                            class="primary-button"
                            type="button"
                            data-dialog-initial-focus={stagedConvertWithMossOrigin ? '' : undefined}
                            disabled={!canImport}
                            onclick={onconfirm}
                        >
                            Import
                        </button>
                    {/if}
                {/if}
            </div>
        </footer>
    </div>
</div>

<style>
    .batch-package-dialog {
        width: min(1080px, calc(100vw - 32px));
        max-height: min(860px, calc(100vh - 32px));
    }

    .batch-package-content {
        display: flex;
        flex: 1;
        flex-direction: column;
        min-height: 0;
        gap: 8px;
        overflow: hidden;
        padding: 10px 12px;
    }

    .batch-progress,
    .batch-summary {
        display: flex;
        align-items: center;
        gap: 12px;
    }

    .batch-progress {
        min-height: 180px;
        flex-direction: column;
        justify-content: center;
    }

    .batch-progress progress {
        width: min(420px, 100%);
    }

    .batch-summary {
        justify-content: space-between;
    }

    .batch-summary div {
        display: grid;
        gap: 4px;
    }

    .batch-summary small,
    .batch-cwm-origin small,
    .batch-sequence-decisions small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    .batch-cwm-origin {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 6px 12px;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }

    .batch-cwm-origin-main {
        display: flex;
        align-items: center;
        gap: 8px;
        min-width: 0;
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
    }

    .batch-cwm-origin-main strong {
        min-width: 0;
        overflow-wrap: anywhere;
    }

    .batch-cwm-origin-main :global(svg) {
        flex: none;
        color: var(--color-success);
    }

    .batch-cwm-warnings {
        flex: 1 0 100%;
        margin: 0;
        padding-left: 22px;
        list-style: none;
        max-height: 72px;
        overflow-y: auto;
        color: var(--color-warning);
        font-size: var(--dialog-metadata-font-size);
        display: grid;
        gap: 4px;
    }

    .batch-cwm-warnings li {
        display: flex;
        align-items: flex-start;
        gap: 6px;
        min-width: 0;
        overflow-wrap: anywhere;
    }

    .batch-cwm-warnings :global(svg) {
        flex: none;
        margin-top: 1px;
        color: var(--color-warning);
    }

    @media (forced-colors: active) {
        .batch-cwm-origin-main :global(svg),
        .batch-cwm-warnings :global(svg) {
            color: CanvasText;
        }
    }

    .batch-workspace,
    .batch-table-region {
        display: grid;
        min-height: 0;
    }

    .batch-workspace {
        flex: 1;
        grid-template-rows: minmax(140px, 1fr) auto;
        gap: 8px;
    }

    .batch-table-region {
        overflow: hidden;
    }

    .batch-results {
        max-height: min(220px, 30vh);
        overflow-y: auto;
        border-top: 1px solid var(--color-border);
        padding-top: 8px;
    }

    .batch-sequence-decisions,
    .batch-conflicts {
        display: grid;
        gap: 10px;
        padding: 10px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 50%, transparent);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-warning) 10%, transparent);
    }

    .batch-sequence-decisions fieldset {
        display: grid;
        gap: 8px;
        border: 0;
        padding: 0;
    }

    .batch-sequence-decisions label {
        display: flex;
        align-items: center;
        gap: 8px;
    }

    .batch-conflicts p {
        margin: 0;
    }

    .error-status {
        color: var(--color-danger);
    }
</style>
