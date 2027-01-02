<script lang="ts">
    import type { BatchPackageItem } from '../../features/import/packageBatchTypes';
    import type { importCapacityGroups } from '../importCapacity';
    import type { ImageSessionPackageImportPlan, PackageOpaqueSequenceDecision } from '../transport';
    import ImportCapacityIssues from './ImportCapacityIssues.svelte';
    import PackageBatchConflictControls from './PackageBatchConflictControls.svelte';
    import PackageBatchConflictsCard from './PackageBatchConflictsCard.svelte';
    import PackageBatchErrorCallout from './PackageBatchErrorCallout.svelte';
    import PackageBatchSequenceDecisions from './PackageBatchSequenceDecisions.svelte';
    import type { PackageBatchCalloutState } from './packageBatchDialogState';

    interface Props {
        calloutState: PackageBatchCalloutState | null;
        canCheck: boolean;
        hasScrollableResults: boolean;
        capacityGroups: ReturnType<typeof importCapacityGroups>;
        displayPlan: ImageSessionPackageImportPlan | null;
        conflictItems: BatchPackageItem[];
        visibleConflicts: ImageSessionPackageImportPlan['conflicts'];
        renames: Record<string, string>;
        programSlots: Record<string, number>;
        opaqueSequenceActions: Record<string, PackageOpaqueSequenceDecision['action']>;
        busy: boolean;
        scrollContainer?: HTMLDivElement;
        onrename: (itemId: string, nodeId: string, name: string) => void;
        onprogramslot: (itemId: string, nodeId: string, slot: number) => void;
        onprogramstart: (placementId: string, start: number) => void;
        onopaquesequenceaction: (
            itemId: string,
            nodeId: string,
            action: PackageOpaqueSequenceDecision['action'],
        ) => void;
    }

    let {
        calloutState,
        canCheck,
        hasScrollableResults,
        capacityGroups,
        displayPlan,
        conflictItems,
        visibleConflicts,
        renames,
        programSlots,
        opaqueSequenceActions,
        busy,
        scrollContainer = $bindable(),
        onrename,
        onprogramslot,
        onprogramstart,
        onopaquesequenceaction,
    }: Props = $props();
</script>

<section class="batch-results" class:has-callout={Boolean(calloutState)} aria-label="Import results">
    {#if calloutState}
        <PackageBatchErrorCallout variant={calloutState.variant} message={calloutState.message} {canCheck} />
    {/if}
    {#if hasScrollableResults}
        <!-- svelte-ignore a11y_no_noninteractive_tabindex (Bounded scrollable results area must be keyboard scrollable.) -->
        <div class="batch-results-scroll" tabindex="0" aria-label="Import details" bind:this={scrollContainer}>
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

<style>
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

    @media (forced-colors: active) {
        .batch-results-scroll:focus-visible {
            outline: 2px solid Highlight;
        }
    }

    @media (max-height: 680px) {
        .batch-results-scroll {
            max-height: min(168px, 28vh);
        }
        .batch-results.has-callout .batch-results-scroll {
            max-height: min(104px, 17vh);
        }
    }
</style>
