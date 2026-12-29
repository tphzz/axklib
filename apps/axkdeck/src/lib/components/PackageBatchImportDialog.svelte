<script lang="ts">
    import { tick } from 'svelte';
    import { importCapacityGroups } from '../importCapacity';
    import ImportCapacityIssues from './ImportCapacityIssues.svelte';
    import type { ImportCompletion } from '../../features/import/importCompletion.svelte';
    import {
        batchSelectionPlanKey,
        compiledSelectionExceedsLimit,
        filterBatchItems,
        isCompiledConvertWithMossSelection,
    } from '../../features/import/packageBatchPlanning';
    import type {
        BatchPackageItem,
        ConvertWithMossReviewGranularity,
        PackageBatchDestinationStrategy,
        PackageBatchErrorStage,
        StagedConvertWithMossOrigin,
    } from '../../features/import/packageBatchTypes';
    import type {
        ImportDestinationMode,
        ImportPartitionOption,
        ImportVolumeOption,
    } from '../../features/import/packageDestinations';
    import { modal } from '../modal';
    import type { ImageSessionPackageImportPlan, PackageOpaqueSequenceDecision } from '../transport';
    import ConvertWithMossStagedHeader from './ConvertWithMossStagedHeader.svelte';
    import Icon from './Icon.svelte';
    import ImportSourceChoice from './ImportSourceChoice.svelte';
    import PackageBatchConflictControls from './PackageBatchConflictControls.svelte';
    import PackageBatchConflictsCard from './PackageBatchConflictsCard.svelte';
    import PackageBatchDestinationChooser from './PackageBatchDestinationChooser.svelte';
    import PackageBatchErrorCallout from './PackageBatchErrorCallout.svelte';
    import ImportCapacityControl from './ImportCapacityControl.svelte';
    import PackageBatchFilterBar from './PackageBatchFilterBar.svelte';
    import PackageBatchItemsTable from './PackageBatchItemsTable.svelte';
    import PackageBatchSequenceDecisions from './PackageBatchSequenceDecisions.svelte';
    import {
        formatBatchSummaryDetail,
        isBatchRecoveryPhase,
        resolveBatchCalloutState,
        resolveBatchFooterState,
        resolveBatchPlanConflicts,
        resolveDisplayPlan,
    } from './packageBatchDialogState';

    const filterThreshold = 8;

    interface Props {
        completion: ImportCompletion;
        onrecover: () => void;
        desktop: boolean;
        canChangeSources: boolean;
        stagedConvertWithMossOrigin?: StagedConvertWithMossOrigin | null;
        items: BatchPackageItem[];
        filterQuery?: string;
        plannedPackages?: BatchPackageItem[];
        plannedSelectionKey?: string | null;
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
        errorStage?: PackageBatchErrorStage | null;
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
        onsetitemsselected?: (itemIds: readonly string[], selected: boolean) => void;
        onfilterquery?: (query: string) => void;
        ongranularity?: (granularity: ConvertWithMossReviewGranularity) => void;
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
        filterQuery = '',
        plannedPackages = [],
        plannedSelectionKey = null,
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
        errorStage = null,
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
        onsetitemsselected,
        onfilterquery,
        ongranularity,
        onopaquesequenceaction,
        onreplan,
        oncancel,
        onconfirm,
    }: Props = $props();
    let batchPackageContent = $state<HTMLDivElement>();
    let batchResultsScroll = $state<HTMLDivElement>();

    const busy = $derived(status === 'loading' || status === 'planning' || status === 'applying');
    const locked = $derived(completion.phase !== 'refresh-failed' && (completion.locked || status === 'applying'));
    const changeSources = $derived(items.some((item) => item.localPath !== null) ? onchooselocal : onchooseworkspace);
    const selectedItems = $derived(items.filter((item) => item.selected));
    const selectedCount = $derived(selectedItems.length);
    const visibleItems = $derived(filterBatchItems(items, filterQuery));
    const showFilterBar = $derived(Boolean(onfilterquery) && items.length > filterThreshold);
    const allVisibleSelected = $derived(visibleItems.length > 0 && visibleItems.every((item) => item.selected));
    const cwmGranularity = $derived(stagedConvertWithMossOrigin?.granularity ?? null);
    const compiledCwmShared = $derived(
        isCompiledConvertWithMossSelection(stagedConvertWithMossOrigin, destinationStrategy),
    );
    const compiledBundleCount = $derived.by(() => {
        if (!compiledCwmShared || selectedItems.length === 0) return 0;
        return new Set(selectedItems.map((item) => item.summary.sourceImageIndex ?? 0)).size;
    });
    const compiledSelectionTooLarge = $derived(
        compiledSelectionExceedsLimit(stagedConvertWithMossOrigin, destinationStrategy, selectedItems),
    );
    const currentSelectionKey = $derived(
        batchSelectionPlanKey(stagedConvertWithMossOrigin, destinationStrategy, selectedItems),
    );
    const displayPlan = $derived(
        resolveDisplayPlan({ plan, plannedSelectionKey, currentSelectionKey, plannedPackages, selectedItems }),
    );
    const conflictItems = $derived(
        displayPlan && plannedPackages.length === displayPlan.packages.length ? plannedPackages : selectedItems,
    );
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
            : selectedItems.reduce((total, item) => total + item.summary.objectCount, 0),
    );
    const totalPayload = $derived(
        displayPlan
            ? summaries.reduce((total, item) => total + item.payloadBytes, 0)
            : selectedItems.reduce((total, item) => total + item.summary.totalPayloadBytes, 0),
    );
    const itemNounSingular = $derived(
        cwmGranularity === 'programs' ? 'program' : cwmGranularity === 'volumes' ? 'volume' : 'package',
    );
    const itemNounPlural = $derived(
        cwmGranularity === 'programs' ? 'programs' : cwmGranularity === 'volumes' ? 'volumes' : 'packages',
    );
    const summaryDetail = $derived(
        formatBatchSummaryDetail({
            compiledCwmShared,
            compiledBundleCount,
            destinationStrategy,
            destinationVolumeName,
            selectedCount,
            itemNounPlural,
            hasDisplayPlan: Boolean(displayPlan),
            totalObjects,
            totalPayload,
        }),
    );
    const planConflicts = $derived(resolveBatchPlanConflicts(displayPlan));
    const visibleConflicts = $derived(planConflicts.visibleConflicts);
    const capacityGroups = $derived(importCapacityGroups(displayPlan?.conflicts ?? [], partitionOptions));
    const calloutState = $derived(
        resolveBatchCalloutState({
            completionPhase: completion.phase,
            completionMessage: completion.message,
            error,
            errorStage,
            status,
            itemCount: items.length,
        }),
    );
    const hasScrollableResults = $derived(
        Boolean(displayPlan) &&
            (capacityGroups.length > 0 ||
                visibleConflicts.length > 0 ||
                planConflicts.actionableRenameCount > 0 ||
                (displayPlan?.opaqueSequences.length ?? 0) > 0 ||
                (displayPlan?.programSlotPlacements.length ?? 0) > 0),
    );
    const showResults = $derived(Boolean(calloutState) || hasScrollableResults);
    const showPinnedResults = $derived(
        !(items.length === 0 && status === 'choosing') && status !== 'loading' && showResults,
    );
    const footerState = $derived(
        resolveBatchFooterState({
            completionPhase: completion.phase,
            completionMessage: completion.message,
            completionCapacityTarget: completion.capacity.target,
            status,
            busy,
            calloutState,
            hasUnvalidatedChanges,
            selectedCount,
            compiledSelectionTooLarge,
            itemNounSingular,
            itemNounPlural,
            displayPlan,
            plan,
            visibleConflictCount: visibleConflicts.length,
            canImport,
        }),
    );

    function toggleVisibleItems(selected: boolean): void {
        const ids = visibleItems.map((item) => item.id);
        if (onsetitemsselected) {
            onsetitemsselected(ids, selected);
        } else {
            for (const id of ids) ontoggleselected(id, selected);
        }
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
        if (batchResultsScroll) batchResultsScroll.scrollTop = 0;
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

        <div class="batch-package-content" class:has-results={showPinnedResults} bind:this={batchPackageContent}>
            {#if items.length === 0 && status === 'choosing'}
                <div class="batch-choosing-body">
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
                    {#if calloutState}
                        <PackageBatchErrorCallout
                            variant={calloutState.variant}
                            message={calloutState.message}
                            canCheck={completion.canCheck}
                        />
                    {/if}
                </div>
            {:else if status === 'loading'}
                <section class="batch-progress" aria-live="polite">
                    <strong>Preparing packages</strong>
                    <progress value={Math.max(completedFiles, progress)} max={Math.max(1, totalFiles)}></progress>
                    <small>{completedFiles} of {totalFiles} files inspected</small>
                </section>
            {:else}
                {#if stagedConvertWithMossOrigin}
                    <ConvertWithMossStagedHeader
                        origin={stagedConvertWithMossOrigin}
                        itemCount={items.length}
                        {selectedCount}
                        hasPlan={Boolean(plan)}
                        {busy}
                        {ongranularity}
                    />
                {/if}
                <section class="batch-summary" aria-label="Batch summary">
                    <div>
                        <strong
                            >{selectedCount} of {items.length}
                            {items.length === 1 ? itemNounSingular : itemNounPlural} selected</strong
                        >
                        <small>{summaryDetail}</small>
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

                {#if showFilterBar}
                    <PackageBatchFilterBar
                        query={filterQuery}
                        visibleCount={visibleItems.length}
                        totalCount={items.length}
                        {selectedCount}
                        {allVisibleSelected}
                        {itemNounPlural}
                        {busy}
                        onquery={(query) => onfilterquery?.(query)}
                        onselectvisible={() => toggleVisibleItems(true)}
                        onclearselection={() => ontoggleall(false)}
                    />
                {/if}

                <div class="batch-table-region">
                    <PackageBatchItemsTable
                        {items}
                        {visibleItems}
                        plan={displayPlan}
                        {cwmGranularity}
                        {destinationStrategy}
                        {destinationVolumeName}
                        {volumeNames}
                        {hasUnvalidatedChanges}
                        {busy}
                        {onrenamevolume}
                        {ontoggleselected}
                        {ontoggleall}
                        ontogglevisible={toggleVisibleItems}
                    />
                </div>
            {/if}
        </div>

        {#if showPinnedResults}
            <section class="batch-results" class:has-callout={Boolean(calloutState)} aria-label="Import results">
                {#if calloutState}
                    <PackageBatchErrorCallout
                        variant={calloutState.variant}
                        message={calloutState.message}
                        canCheck={completion.canCheck}
                    />
                {/if}
                {#if hasScrollableResults}
                    <!-- svelte-ignore a11y_no_noninteractive_tabindex (Bounded scrollable results area must be keyboard scrollable.) -->
                    <div
                        class="batch-results-scroll"
                        tabindex="0"
                        aria-label="Import details"
                        bind:this={batchResultsScroll}
                    >
                        <ImportCapacityIssues groups={capacityGroups} />
                        {#if displayPlan?.opaqueSequences.length}
                            <PackageBatchSequenceDecisions
                                sequences={displayPlan.opaqueSequences}
                                {conflictItems}
                                {opaqueSequenceActions}
                                {busy}
                                {onopaquesequenceaction}
                            />
                        {/if}

                        {#if displayPlan}
                            <PackageBatchConflictControls
                                items={conflictItems}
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
                            <PackageBatchConflictsCard conflicts={visibleConflicts} {conflictItems} />
                        {/if}
                    </div>
                {/if}
            </section>
        {/if}

        <footer class="dialog-footer">
            <p
                class="dialog-footer-status batch-footer-status"
                class:error-status={footerState.tone === 'danger'}
                class:warning-status={footerState.tone === 'warning'}
                role="status"
                title={footerState.text}
                aria-live="polite"
            >
                {#if footerState.tone !== 'default'}
                    <Icon name="triangle-alert" size={12} class="batch-footer-status-icon" />
                {/if}
                <span class="batch-footer-status-text">{footerState.text}</span>
            </p>
            <div class="dialog-footer-actions">
                <button class="secondary-button" type="button" disabled={locked} onclick={oncancel}
                    >{completion.phase === 'refresh-failed' ? 'Close' : 'Cancel'}</button
                >
                {#if isBatchRecoveryPhase(completion.phase)}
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
                            data-dialog-initial-focus={stagedConvertWithMossOrigin && selectedCount > 0
                                ? ''
                                : undefined}
                            disabled={busy || selectedCount === 0 || compiledSelectionTooLarge}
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
        gap: 6px;
        overflow: hidden;
        padding: 8px 12px;
    }

    .batch-package-content.has-results {
        overflow-y: auto;
    }

    .batch-package-content.has-results .batch-table-region {
        min-height: 156px;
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

    .batch-summary small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    .batch-table-region {
        display: grid;
        flex: 1 1 auto;
        min-height: 140px;
        overflow: hidden;
    }

    .batch-choosing-body {
        display: flex;
        flex-direction: column;
        gap: 10px;
        min-height: 0;
        overflow-y: auto;
    }

    .batch-results {
        display: flex;
        flex: none;
        flex-direction: column;
        gap: 8px;
        min-height: 0;
        overflow: hidden;
        border-top: 1px solid var(--color-border);
        padding: 8px 12px;
    }

    .batch-results-scroll {
        display: grid;
        gap: 8px;
        flex: 1 1 auto;
        min-height: 0;
        max-height: min(180px, 26vh);
        overflow-y: auto;
    }

    .batch-results.has-callout .batch-results-scroll {
        max-height: min(120px, 18vh);
    }

    .batch-results-scroll:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: -2px;
        border-radius: 4px;
    }

    .batch-footer-status {
        display: flex;
        align-items: center;
        gap: 6px;
    }

    .batch-footer-status-text {
        min-width: 0;
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
    }

    .batch-footer-status :global(.batch-footer-status-icon) {
        flex-shrink: 0;
    }

    .error-status {
        color: var(--color-danger);
        font-weight: 600;
    }

    .warning-status {
        color: var(--color-warning);
        font-weight: 600;
    }

    @media (forced-colors: active) {
        .batch-results-scroll:focus-visible {
            outline: 2px solid Highlight;
        }
        .batch-footer-status :global(.batch-footer-status-icon),
        .error-status,
        .warning-status {
            color: CanvasText;
        }
    }

    @media (max-height: 680px) {
        .batch-package-content {
            overflow-y: auto;
        }
        .batch-table-region {
            flex: 0 0 auto;
            height: min(220px, 34vh);
            min-height: 140px;
        }
        .batch-results-scroll {
            max-height: min(168px, 28vh);
        }
        .batch-results.has-callout .batch-results-scroll {
            max-height: min(104px, 17vh);
        }
    }
</style>
