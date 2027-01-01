<script lang="ts">
    import type { StagedConvertWithMossObjectCounts } from '../convertWithMoss';
    import type {
        BatchPackageItem,
        ConvertWithMossReviewGranularity,
        PackageBatchDestinationStrategy,
    } from '../../features/import/packageBatchTypes';
    import { formatStoredSize } from '../formatBytes';
    import type { ImageSessionPackageImportPlan } from '../transport';
    import { computePackageBatchTableWindow } from './packageBatchTableWindow';

    interface Props {
        items: readonly BatchPackageItem[];
        visibleItems?: readonly BatchPackageItem[];
        plan: ImageSessionPackageImportPlan | null;
        cwmGranularity?: ConvertWithMossReviewGranularity | null;
        destinationStrategy: PackageBatchDestinationStrategy;
        destinationVolumeName: string;
        volumeNames: Record<string, string>;
        hasUnvalidatedChanges: boolean;
        busy: boolean;
        onrenamevolume: (itemId: string, name: string) => void;
        ontoggleselected: (itemId: string, selected: boolean) => void;
        ontoggleall: (selected: boolean) => void;
        ontogglevisible?: (selected: boolean) => void;
    }

    let {
        items,
        visibleItems,
        plan,
        cwmGranularity = null,
        destinationStrategy,
        destinationVolumeName,
        volumeNames,
        hasUnvalidatedChanges,
        busy,
        onrenamevolume,
        ontoggleselected,
        ontoggleall,
        ontogglevisible,
    }: Props = $props();
    let selectAllCheckbox = $state<HTMLInputElement>();
    let rowsViewport = $state<HTMLDivElement>();
    let scrollTop = $state(0);
    let viewportHeight = $state(360);
    let measuredRowHeight = $state<number | null>(null);

    const renderedItems = $derived(visibleItems ?? items);
    const isFiltered = $derived(renderedItems.length !== items.length);
    const isCwmPrograms = $derived(cwmGranularity === 'programs');
    const isCwmVolumes = $derived(cwmGranularity === 'volumes');
    const isCompiledBundle = $derived(cwmGranularity !== null && destinationStrategy === 'shared');
    const renderedSelectedCount = $derived.by(() => {
        let count = 0;
        for (const item of renderedItems) {
            if (item.selected) ++count;
        }
        return count;
    });
    const allSelected = $derived(renderedItems.length > 0 && renderedSelectedCount === renderedItems.length);
    const someSelected = $derived(renderedSelectedCount > 0 && !allSelected);
    const packageIndexById = $derived.by(() => {
        const map = new Map<string, number>();
        if (isCompiledBundle) return map;
        let packageIndex = 0;
        for (const item of items) {
            if (item.selected) map.set(item.id, packageIndex++);
        }
        return map;
    });
    const summaries = $derived(plan?.packages ?? []);
    const summaryByPackageIndex = $derived.by(() => {
        const map = new Map<number, (typeof summaries)[number]>();
        for (const entry of summaries) map.set(entry.packageIndex, entry);
        return map;
    });
    const capacityReports = $derived(plan?.sfsIndexCapacity.filter((capacity) => capacity.packages.length > 0) ?? []);
    const capacityByPackage = $derived.by(() => {
        const result = new Map<number, (typeof capacityReports)[number]['packages'][number]>();
        for (const capacity of capacityReports) {
            for (const usage of capacity.packages) result.set(usage.packageIndex, usage);
        }
        return result;
    });
    const allocatableRecordsByPackage = $derived.by(() => {
        const result = new Map<number, number>();
        for (const capacity of capacityReports) {
            for (const usage of capacity.packages) result.set(usage.packageIndex, capacity.allocatableRecordSlots);
        }
        return result;
    });
    const showRecordColumn = $derived(!isCompiledBundle && (!isCwmVolumes || capacityByPackage.size > 0));
    const estimatedRowHeight = $derived(
        measuredRowHeight ?? (isCwmPrograms ? 30 : destinationStrategy === 'separate' ? 42 : 34),
    );
    const tableWindow = $derived(
        computePackageBatchTableWindow({
            itemCount: renderedItems.length,
            scrollTop,
            viewportHeight,
            rowHeight: estimatedRowHeight,
        }),
    );
    const windowedItems = $derived(
        tableWindow.virtualized ? renderedItems.slice(tableWindow.startIndex, tableWindow.endIndex) : renderedItems,
    );
    const selectAllAriaLabel = $derived(
        isFiltered
            ? 'Select all visible items'
            : isCwmPrograms
              ? 'Select all programs'
              : isCwmVolumes
                ? 'Select all volumes'
                : 'Select all packages',
    );

    function formatCompactObjectCounts(counts: StagedConvertWithMossObjectCounts): string {
        const parts: string[] = [];
        if (counts.programs > 0) parts.push(`${counts.programs} ${counts.programs === 1 ? 'Program' : 'Programs'}`);
        if (counts.sampleBanks > 0) {
            parts.push(`${counts.sampleBanks} ${counts.sampleBanks === 1 ? 'Bank' : 'Banks'}`);
        }
        if (counts.samples > 0) parts.push(`${counts.samples} ${counts.samples === 1 ? 'Sample' : 'Samples'}`);
        if (counts.waveData > 0) parts.push(`${counts.waveData} ${counts.waveData === 1 ? 'Wave' : 'Waves'}`);
        if (counts.sequences > 0) {
            parts.push(`${counts.sequences} ${counts.sequences === 1 ? 'Sequence' : 'Sequences'}`);
        }
        return parts.length > 0 ? parts.join(' · ') : '0 objects';
    }

    function handleHeaderToggle(checked: boolean): void {
        if (isFiltered && ontogglevisible) {
            ontogglevisible(checked);
            return;
        }
        ontoggleall(checked);
    }

    function handleRowsScroll(event: Event): void {
        const target = event.currentTarget as HTMLDivElement;
        scrollTop = target.scrollTop;
    }

    let previousModeKey: string | null = null;
    let previousListResetKey: string | null = null;
    const listResetKey = $derived(
        `${cwmGranularity ?? ''}:${destinationStrategy}:${renderedItems.length}:${renderedItems[0]?.id ?? ''}:${renderedItems.at(-1)?.id ?? ''}`,
    );

    $effect(() => {
        if (selectAllCheckbox) selectAllCheckbox.indeterminate = someSelected;
    });

    $effect(() => {
        const modeKey = `${cwmGranularity ?? ''}:${destinationStrategy}`;
        if (previousModeKey !== null && previousModeKey !== modeKey) {
            measuredRowHeight = null;
        }
        previousModeKey = modeKey;
    });

    $effect(() => {
        const key = listResetKey;
        if (previousListResetKey !== null && previousListResetKey !== key) {
            scrollTop = 0;
            if (rowsViewport) rowsViewport.scrollTop = 0;
        }
        previousListResetKey = key;
    });

    $effect(() => {
        const viewport = rowsViewport;
        if (!viewport) return;
        const measureViewport = () => {
            if (viewport.clientHeight > 0) viewportHeight = viewport.clientHeight;
        };
        measureViewport();
        if (typeof ResizeObserver === 'undefined') return;
        const observer = new ResizeObserver(measureViewport);
        observer.observe(viewport);
        return () => observer.disconnect();
    });

    $effect(() => {
        const viewport = rowsViewport;
        if (!viewport || measuredRowHeight !== null || windowedItems.length === 0) return;
        const rows = viewport.querySelectorAll<HTMLElement>('.batch-table-row');
        // Prefer the second row when present so the 1px top border between rows is included in the measured pitch.
        const sampleRow = rows.length > 1 ? rows[1] : rows[0];
        if (sampleRow && sampleRow.offsetHeight >= 24) {
            measuredRowHeight = rows.length > 1 ? sampleRow.offsetHeight : sampleRow.offsetHeight + 1;
        }
    });
</script>

<div class="batch-items">
    <div class="capacity-summaries">
        {#each capacityReports as capacity (capacity.partitionIndex)}
            <section
                class:capacity-unavailable={capacity.shortfallRecordSlots > 0}
                class="capacity-summary"
                aria-label={`SFS record capacity for partition ${capacity.partitionIndex + 1}`}
            >
                <div class="capacity-heading">
                    <strong>SFS record capacity</strong>
                    <small>
                        Partition {capacity.partitionIndex + 1} · {capacity.indexBlockCount} blocks ×
                        {capacity.recordsPerIndexBlock} records · {capacity.reservedRecordSlots} reserved
                    </small>
                </div>
                <div class="capacity-metrics">
                    <span>{capacity.freeRecordSlots} free</span>
                    <span>{capacity.requiredRecordSlots} required</span>
                    {#if capacity.shortfallRecordSlots > 0}
                        <strong>{capacity.shortfallRecordSlots} short</strong>
                    {:else}
                        <span>{capacity.remainingRecordSlots} remaining</span>
                    {/if}
                </div>
            </section>
        {/each}
    </div>

    <div
        class="batch-table"
        role="table"
        aria-rowcount={renderedItems.length === 0 ? 2 : renderedItems.length + 1}
        aria-label={isCwmPrograms ? 'Programs to import' : isCwmVolumes ? 'Volumes to import' : 'Packages to import'}
    >
        <div class="batch-table-header" role="row" aria-rowindex={1}>
            <span class="selection-cell" role="columnheader">
                <input
                    bind:this={selectAllCheckbox}
                    class="dialog-checkbox"
                    type="checkbox"
                    checked={allSelected}
                    disabled={busy || renderedItems.length === 0}
                    aria-label={selectAllAriaLabel}
                    onchange={(event) => handleHeaderToggle(event.currentTarget.checked)}
                />
            </span>
            <span role="columnheader">{isCwmPrograms ? 'Program' : isCwmVolumes ? 'Staged volume' : 'Package'}</span>
            <span role="columnheader">
                {isCwmPrograms
                    ? 'Source volume'
                    : isCwmVolumes && destinationStrategy === 'separate'
                      ? 'Destination volume name'
                      : 'Destination'}
            </span>
            <span role="columnheader">Contents</span>
            <span role="columnheader">{showRecordColumn ? 'SFS records' : 'Size'}</span>
        </div>
        <div class="batch-table-rows" role="rowgroup" bind:this={rowsViewport} onscroll={handleRowsScroll}>
            {#if renderedItems.length === 0}
                <div class="batch-table-empty-row" role="row">
                    <div class="batch-table-empty" role="cell">
                        No matching items. Clear or adjust the filter to see staged items.
                    </div>
                </div>
            {:else}
                {#if tableWindow.topSpacerPx > 0}
                    <div
                        class="batch-table-spacer"
                        style:height={`${tableWindow.topSpacerPx}px`}
                        aria-hidden="true"
                    ></div>
                {/if}
                {#each windowedItems as item, localIndex (item.id)}
                    {@const packageIndex = isCompiledBundle ? undefined : packageIndexById.get(item.id)}
                    {@const summary = packageIndex === undefined ? undefined : summaryByPackageIndex.get(packageIndex)}
                    {@const recordUsage = packageIndex === undefined ? undefined : capacityByPackage.get(packageIndex)}
                    {@const allocatableRecords =
                        packageIndex === undefined ? 0 : (allocatableRecordsByPackage.get(packageIndex) ?? 0)}
                    {@const cannotFitEmptyPartition =
                        recordUsage !== undefined && recordUsage.standaloneRequiredRecordSlots > allocatableRecords}
                    <div
                        class:row-excluded={!item.selected && !isCwmPrograms}
                        class:row-selected={item.selected && isCwmPrograms}
                        class="batch-table-row"
                        role="row"
                        aria-rowindex={tableWindow.startIndex + localIndex + 2}
                    >
                        <div class="selection-cell" role="cell">
                            <input
                                class="dialog-checkbox"
                                type="checkbox"
                                checked={item.selected}
                                disabled={busy}
                                aria-label={`Include ${item.sourceName}`}
                                onchange={(event) => ontoggleselected(item.id, event.currentTarget.checked)}
                            />
                        </div>
                        <div class="package-cell" role="cell">
                            <strong>{item.sourceName}</strong>
                            {#if showRecordColumn}
                                <small>{formatStoredSize(item.summary.totalPayloadBytes)}</small>
                            {/if}
                        </div>
                        <div role="cell">
                            {#if isCwmPrograms}
                                <span class="source-volume-name">{item.summary.sourceVolumeName || '—'}</span>
                            {:else if destinationStrategy === 'separate'}
                                <label>
                                    <span class="sr-only">New volume name for {item.sourceName}</span>
                                    <input
                                        class="dialog-field-control"
                                        type="text"
                                        value={volumeNames[item.id] ??
                                            summary?.destinationVolumeName ??
                                            item.summary.rootDisplayName ??
                                            ''}
                                        maxlength="16"
                                        disabled={busy || !item.selected}
                                        oninput={(event) => onrenamevolume(item.id, event.currentTarget.value)}
                                    />
                                </label>
                            {:else if item.selected}
                                <span>{destinationVolumeName || 'Choose a volume'}</span>
                            {:else}
                                <span>Not included</span>
                            {/if}
                        </div>
                        <div class="object-counts" role="cell">
                            {#if cwmGranularity !== null}
                                {#if summary}
                                    <span>{formatCompactObjectCounts(summary.objectCounts)}</span>
                                {:else if item.summary.objectCounts}
                                    <span>{formatCompactObjectCounts(item.summary.objectCounts)}</span>
                                {:else}
                                    <span>{item.summary.objectCount} objects</span>
                                {/if}
                            {:else if summary}
                                <span>{summary.objectCounts.programs} Programs</span>
                                <span>{summary.objectCounts.sampleBanks} Sample Banks</span>
                                <span>{summary.objectCounts.samples} Samples</span>
                                <span>{summary.objectCounts.waveData} Wave Data</span>
                                <span>{summary.objectCounts.sequences} Sequences</span>
                            {:else if item.summary.objectCounts}
                                <span>{item.summary.objectCounts.programs} Programs</span>
                                <span>{item.summary.objectCounts.sampleBanks} Sample Banks</span>
                                <span>{item.summary.objectCounts.samples} Samples</span>
                                <span>{item.summary.objectCounts.waveData} Wave Data</span>
                                <span>{item.summary.objectCounts.sequences} Sequences</span>
                            {:else}
                                <span>{item.summary.objectCount} objects</span>
                            {/if}
                        </div>
                        {#if !showRecordColumn}
                            <div class="size-cell" role="cell">
                                <span>{formatStoredSize(item.summary.totalPayloadBytes)}</span>
                            </div>
                        {:else}
                            <div
                                class:record-unavailable={Boolean(recordUsage?.shortfallRecordSlots)}
                                class:record-impossible={cannotFitEmptyPartition}
                                class="record-usage"
                                role="cell"
                                title={cannotFitEmptyPartition
                                    ? `Requires ${recordUsage?.standaloneRequiredRecordSlots} records on an empty partition; maximum ${allocatableRecords}`
                                    : undefined}
                            >
                                {#if !item.selected}
                                    <span>Not included</span>
                                {:else if recordUsage}
                                    <span>{recordUsage.plannedRecordSlots}</span>
                                    <small>
                                        {recordUsage.plannedObjectRecordSlots} objects
                                        {#if recordUsage.volumeScaffoldingRecordSlots > 0}
                                            + {recordUsage.volumeScaffoldingRecordSlots} volume
                                        {/if}
                                        {#if recordUsage.reusedObjectCount > 0}· {recordUsage.reusedObjectCount} reused{/if}
                                        {#if recordUsage.shortfallRecordSlots > 0}· {recordUsage.shortfallRecordSlots} short{/if}
                                    </small>
                                {:else if hasUnvalidatedChanges}
                                    <span>Pending check</span>
                                {:else}
                                    <span>—</span>
                                {/if}
                            </div>
                        {/if}
                    </div>
                {/each}
                {#if tableWindow.bottomSpacerPx > 0}
                    <div
                        class="batch-table-spacer"
                        style:height={`${tableWindow.bottomSpacerPx}px`}
                        aria-hidden="true"
                    ></div>
                {/if}
            {/if}
        </div>
    </div>
</div>

<style>
    .batch-items {
        display: grid;
        grid-template-rows: auto minmax(0, 1fr);
        min-height: 0;
        gap: 8px;
    }

    .capacity-summaries {
        display: grid;
        gap: 6px;
    }

    .capacity-summary {
        --color-text-muted: var(--color-text);
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 16px;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 6px;
        background: var(--color-panel-raised);
    }

    .capacity-heading,
    .record-usage,
    .package-cell {
        display: grid;
        gap: 3px;
    }

    small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    .capacity-metrics {
        display: flex;
        flex-wrap: wrap;
        justify-content: flex-end;
        gap: 6px 16px;
        white-space: nowrap;
    }

    .capacity-unavailable {
        border-color: var(--color-danger-border);
        border-left: 3px solid var(--color-danger-border);
        background: color-mix(in srgb, var(--color-danger-surface) 34%, var(--color-bg-deep));
    }

    .capacity-unavailable .capacity-heading strong,
    .capacity-unavailable .capacity-metrics strong {
        color: var(--color-danger);
    }

    @media (forced-colors: active) {
        .capacity-unavailable {
            border: 2px solid Highlight;
            background: Canvas;
            color: CanvasText;
        }
        .capacity-unavailable .capacity-heading strong,
        .capacity-unavailable .capacity-metrics strong {
            color: CanvasText;
        }
    }

    .capacity-unavailable strong,
    .record-unavailable,
    .record-impossible {
        color: var(--color-danger);
    }

    .batch-table {
        display: grid;
        grid-template-rows: auto minmax(0, 1fr);
        min-height: 0;
        overflow: hidden;
        border: 1px solid var(--color-border);
        border-radius: 6px;
    }

    .batch-table-header,
    .batch-table-row {
        display: grid;
        grid-template-columns: 30px minmax(140px, 1.1fr) minmax(120px, 0.8fr) minmax(190px, 1.4fr) minmax(84px, 0.55fr);
        gap: 12px;
        padding-left: 10px;
        padding-right: calc(10px + var(--overlay-scrollbar-clearance));
    }

    .batch-table-header {
        align-items: center;
        padding-block: 6px;
        color: var(--color-text);
        background: var(--color-panel-raised);
        font-size: var(--dialog-table-header-font-size);
    }

    .batch-table-row {
        align-items: start;
        padding-block: 5px;
        font-size: var(--dialog-body-font-size);
        line-height: 1.25;
    }

    .batch-table-header,
    .batch-table-rows {
        min-height: 0;
        overflow-y: auto;
        scrollbar-gutter: stable;
    }

    .batch-table-row + .batch-table-row,
    .batch-table-spacer + .batch-table-row {
        border-top: 1px solid var(--color-border);
    }

    .batch-table-spacer {
        flex: none;
        pointer-events: none;
    }

    .batch-table-empty {
        padding: 18px 12px;
        color: var(--color-text-muted);
        text-align: center;
        font-size: var(--dialog-label-font-size);
    }

    .selection-cell {
        display: flex;
        align-items: flex-start;
        justify-content: center;
        padding-top: 1px;
    }

    .row-selected {
        --color-text-muted: var(--color-text);
        background: color-mix(in srgb, var(--color-accent) 16%, transparent);
    }

    .row-excluded > :not(.selection-cell) {
        opacity: 0.55;
    }

    .source-volume-name {
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
    }

    .size-cell {
        color: var(--color-text);
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
        font-variant-numeric: tabular-nums;
    }

    .object-counts {
        display: flex;
        flex-wrap: wrap;
        gap: 2px 10px;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    @media (max-width: 820px) {
        .batch-table-header {
            display: none;
        }

        .batch-table-row {
            grid-template-columns: 30px 1fr;
        }

        .batch-table-row > :not(.selection-cell) {
            grid-column: 2;
        }

        .capacity-summary {
            align-items: flex-start;
            flex-direction: column;
        }
    }

    @media (forced-colors: active) {
        .row-excluded > :not(.selection-cell) {
            opacity: 1;
        }
        .row-selected {
            forced-color-adjust: none;
            background: Highlight;
            color: HighlightText;
        }
        .row-selected strong,
        .row-selected span,
        .row-selected .source-volume-name,
        .row-selected .object-counts,
        .row-selected .size-cell,
        .row-selected small {
            color: HighlightText;
        }
        .row-selected .dialog-checkbox {
            border-color: HighlightText;
            background: Highlight;
        }
        .row-selected .dialog-checkbox:checked::before {
            border-color: HighlightText;
        }
    }
</style>
