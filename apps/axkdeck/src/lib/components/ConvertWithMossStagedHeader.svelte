<script lang="ts">
    import type {
        ConvertWithMossReviewGranularity,
        StagedConvertWithMossOrigin,
    } from '../../features/import/packageBatchTypes';
    import { largeStagedLibraryAutoSelectLimit } from '../../features/import/packageBatchSources';
    import Icon from './Icon.svelte';

    interface Props {
        origin: StagedConvertWithMossOrigin;
        itemCount: number;
        selectedCount: number;
        hasPlan: boolean;
        busy: boolean;
        ongranularity?: (granularity: ConvertWithMossReviewGranularity) => void;
    }

    let { origin, itemCount, selectedCount, hasPlan, busy, ongranularity }: Props = $props();

    const imageCount = $derived.by(() => {
        const indices = new Set<number>();
        for (const vol of origin.volumes) indices.add(vol.sourceImageIndex);
        for (const entry of origin.items) indices.add(entry.sourceImageIndex);
        return Math.max(1, indices.size);
    });
    const programsCount = $derived(origin.items.length);
    const volumesCount = $derived(origin.volumes.length);
    const itemsArePrograms = $derived(origin.items.some((entry) => entry.rootKind === 'PROG'));
    const showGranularityToggle = $derived(
        Boolean(ongranularity) && volumesCount > 0 && programsCount > 0 && (programsCount > 1 || volumesCount > 1),
    );
    const showLargeUnselectedNotice = $derived(
        origin.granularity === 'programs' &&
            itemCount > largeStagedLibraryAutoSelectLimit &&
            selectedCount === 0 &&
            !hasPlan,
    );
    const subtitle = $derived.by(() => {
        const itemUnit = itemsArePrograms
            ? programsCount === 1
                ? 'program'
                : 'programs'
            : programsCount === 1
              ? 'item'
              : 'items';
        const volumeUnit = volumesCount === 1 ? 'volume' : 'volumes';
        const imageUnit = imageCount === 1 ? '.hds' : '.hds files';
        if (programsCount > 0 && volumesCount > 0) {
            return `${programsCount} ${itemUnit} across ${volumesCount} ${volumeUnit} in ${imageCount} deduplicated ${imageUnit} · Staging released automatically on close`;
        }
        return `${itemCount} A-Series ${origin.granularity === 'volumes' ? (itemCount === 1 ? 'volume' : 'volumes') : itemUnit} staged for import · Staging released automatically on close`;
    });
</script>

<section class="batch-cwm-origin" aria-label="ConvertWithMoss source">
    <div class="batch-cwm-origin-copy">
        <div class="batch-cwm-origin-main">
            <Icon name="check" size={14} />
            <strong>
                Converted from {origin.sourceFormatLabel} via ConvertWithMoss{#if origin.libraryName}{' · '}Library “{origin.libraryName}”{/if}
            </strong>
        </div>
        <small>{subtitle}</small>
    </div>
    {#if showGranularityToggle}
        <div class="batch-cwm-granularity">
            <span class="batch-cwm-granularity-label">Import by</span>
            <div class="dialog-segmented-control" role="group" aria-label="Import granularity">
                <button
                    type="button"
                    aria-pressed={origin.granularity === 'programs'}
                    disabled={busy}
                    onclick={() => ongranularity?.('programs')}
                >
                    {itemsArePrograms ? 'Programs' : 'Items'} ({programsCount})
                </button>
                <button
                    type="button"
                    aria-pressed={origin.granularity === 'volumes'}
                    disabled={busy}
                    onclick={() => ongranularity?.('volumes')}
                >
                    Volumes ({volumesCount})
                </button>
            </div>
        </div>
    {/if}
    {#if origin.warnings.length > 0}
        <ul class="batch-cwm-warnings" aria-label="ConvertWithMoss warnings">
            {#each origin.warnings as warning, index (index)}
                <li>
                    <Icon name="triangle-alert" size={12} />
                    <span>Warning: {warning}</span>
                </li>
            {/each}
        </ul>
    {/if}
</section>

{#if showLargeUnselectedNotice}
    <section class="batch-cwm-guidance" aria-label="Large library selection guidance">
        <div class="batch-cwm-guidance-copy">
            <strong
                >{itemCount}
                {itemsArePrograms ? 'programs' : 'items'} staged from {origin.sourceFormatLabel} — choose what to import</strong
            >
            <small>
                Large libraries start unselected so you can search and pick specific {itemsArePrograms
                    ? 'programs (up to 128 per A-Series volume)'
                    : 'items'}, or switch to Volumes to import entire converted volumes.
            </small>
        </div>
        {#if volumesCount > 0 && ongranularity}
            <button class="secondary-button" type="button" disabled={busy} onclick={() => ongranularity('volumes')}>
                Switch to Volumes ({volumesCount})
            </button>
        {/if}
    </section>
{/if}

<style>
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

    .batch-cwm-origin-copy {
        display: grid;
        gap: 2px;
        min-width: 0;
        flex: 1 1 280px;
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

    .batch-cwm-origin small,
    .batch-cwm-guidance small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    .batch-cwm-granularity {
        display: flex;
        align-items: center;
        gap: 8px;
        flex: none;
    }

    .batch-cwm-granularity-label {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        white-space: nowrap;
    }

    .batch-cwm-warnings {
        flex: 1 0 100%;
        margin: 0;
        padding-left: 0;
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

    .batch-cwm-guidance {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px 12px;
        padding: 8px 10px;
        border: 1px solid color-mix(in srgb, var(--color-accent) 48%, transparent);
        border-radius: 5px;
        background: color-mix(in srgb, var(--color-accent) 10%, var(--color-bg-deep));
    }

    .batch-cwm-guidance-copy {
        display: grid;
        gap: 2px;
        min-width: 0;
        flex: 1 1 320px;
    }

    .batch-cwm-guidance-copy strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
    }

    @media (forced-colors: active) {
        .batch-cwm-origin-main :global(svg),
        .batch-cwm-warnings :global(svg) {
            color: CanvasText;
        }
        .batch-cwm-guidance {
            border: 2px solid Highlight;
            background: Canvas;
        }
    }
</style>
