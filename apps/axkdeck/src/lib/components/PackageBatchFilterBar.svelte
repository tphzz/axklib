<script lang="ts">
    import Icon from './Icon.svelte';

    interface Props {
        query: string;
        visibleCount: number;
        totalCount: number;
        selectedCount: number;
        allVisibleSelected: boolean;
        itemNounPlural: string;
        busy: boolean;
        onquery: (query: string) => void;
        onselectvisible: () => void;
        onclearselection: () => void;
    }

    let {
        query,
        visibleCount,
        totalCount,
        selectedCount,
        allVisibleSelected,
        itemNounPlural,
        busy,
        onquery,
        onselectvisible,
        onclearselection,
    }: Props = $props();

    let inputEl = $state<HTMLInputElement>();

    function clearFilter(): void {
        onquery('');
        inputEl?.focus();
    }

    function handleKeydown(event: KeyboardEvent): void {
        if (event.key === 'Escape' && query.length > 0) {
            event.preventDefault();
            event.stopPropagation();
            onquery('');
        }
    }
</script>

<div class="batch-filter-bar" role="search" aria-label={`Filter ${itemNounPlural}`}>
    <div class="batch-filter-input-wrap">
        <input
            bind:this={inputEl}
            class="dialog-field-control batch-filter-input"
            type="text"
            value={query}
            placeholder={`Filter ${itemNounPlural}…`}
            aria-label={`Filter ${itemNounPlural}`}
            disabled={busy}
            oninput={(event) => onquery(event.currentTarget.value)}
            onkeydown={handleKeydown}
        />
        {#if query}
            <button
                class="batch-filter-clear"
                type="button"
                aria-label="Clear filter"
                title="Clear filter"
                disabled={busy}
                onclick={clearFilter}
            >
                <Icon name="close" size={12} />
            </button>
        {/if}
    </div>
    <span class="batch-filter-count" aria-live="polite" aria-atomic="true"
        >Showing {visibleCount} of {totalCount} {itemNounPlural}</span
    >
    <div class="batch-filter-actions">
        <button
            class="secondary-button batch-filter-button"
            type="button"
            disabled={busy || visibleCount === 0 || allVisibleSelected}
            onclick={onselectvisible}
        >
            Select visible ({visibleCount})
        </button>
        <button
            class="secondary-button batch-filter-button"
            type="button"
            disabled={busy || selectedCount === 0}
            onclick={onclearselection}
        >
            Clear selection
        </button>
    </div>
</div>

<style>
    .batch-filter-bar {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 6px 10px;
    }

    .batch-filter-input-wrap {
        position: relative;
        flex: 0 1 240px;
        min-width: 160px;
    }

    .batch-filter-input {
        width: 100%;
        padding-right: 26px;
    }

    .batch-filter-clear {
        position: absolute;
        top: 50%;
        right: 3px;
        transform: translateY(-50%);
        display: inline-flex;
        align-items: center;
        justify-content: center;
        width: 22px;
        height: 22px;
        border: 0;
        border-radius: 4px;
        background: transparent;
        color: var(--color-text-muted);
        cursor: pointer;
    }

    .batch-filter-clear:hover:not(:disabled) {
        color: var(--color-text-strong);
    }

    .batch-filter-clear:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: -2px;
    }

    .batch-filter-count {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        font-variant-numeric: tabular-nums;
        margin-right: auto;
        white-space: nowrap;
    }

    .batch-filter-actions {
        display: flex;
        align-items: center;
        gap: 6px;
        flex: none;
    }

    .batch-filter-button {
        min-height: 26px;
        padding: 3px 10px;
        font-size: var(--dialog-metadata-font-size);
    }
</style>
