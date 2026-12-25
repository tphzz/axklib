<script lang="ts">
    import type { ConversionSourceObject } from '../conversions';
    import ImportReportPagination from './ImportReportPagination.svelte';
    import Icon from './Icon.svelte';
    let {
        objects,
        selected,
        onchange,
        disabled = false,
        bulkLabel = 'All sources in disk set',
        detailColumnLabel = 'Type',
        locationLabel = 'Disk / occurrence',
        detailById,
        blockedReasons,
        onuncheckblocked,
    }: {
        objects: ConversionSourceObject[];
        selected: string[] | undefined;
        onchange: (ids: string[] | undefined) => void;
        disabled?: boolean;
        bulkLabel?: string;
        detailColumnLabel?: string;
        locationLabel?: string;
        detailById?: ReadonlyMap<string, string>;
        blockedReasons?: ReadonlyMap<string, string>;
        onuncheckblocked?: () => void;
    } = $props();
    let page = $state(0);
    let bulkCheckbox = $state<HTMLInputElement>();
    const size = 100;
    const roots = $derived(objects.filter((o) => o.selectable));
    const ids = $derived(new Set(selected ?? roots.map((o) => o.id)));
    const index = $derived(new Map(objects.map((o) => [o.id, o])));
    const current = $derived(Math.min(page, Math.max(0, Math.ceil(roots.length / size) - 1)));
    const visible = $derived(roots.slice(current * size, (current + 1) * size));
    const blockedSelectedCount = $derived(
        blockedReasons?.size ? [...ids].filter((id) => blockedReasons.has(id)).length : 0,
    );
    function dependencies(root: ConversionSourceObject) {
        const seen = new Set<string>();
        const pending = [...root.dependencies];
        const result: ConversionSourceObject[] = [];
        for (let i = 0; i < pending.length; i++) {
            const id = pending[i];
            if (seen.has(id)) continue;
            seen.add(id);
            const item = index.get(id);
            if (item) {
                result.push(item);
                pending.push(...item.dependencies);
            }
        }
        return result;
    }
    function toggle(id: string) {
        const next = new Set(ids);
        if (!next.delete(id)) next.add(id);
        onchange([...next]);
    }
    function uncheckBlocked() {
        onuncheckblocked?.();
        bulkCheckbox?.focus();
    }
</script>

<div class="bulk-bar">
    <label class="bulk"
        ><input
            bind:this={bulkCheckbox}
            type="checkbox"
            class="dialog-checkbox"
            checked={roots.length > 0 && ids.size === roots.length}
            indeterminate={ids.size > 0 && ids.size < roots.length}
            disabled={disabled || !roots.length}
            onchange={() => onchange(ids.size === roots.length ? [] : undefined)}
        />
        {bulkLabel}</label
    >
    <div class="bulk-meta">
        {#if blockedSelectedCount > 0 && onuncheckblocked}<button
                type="button"
                class="secondary-button bulk-uncheck"
                {disabled}
                onclick={uncheckBlocked}>Uncheck blocked ({blockedSelectedCount})</button
            >{/if}
        <small>{ids.size} of {roots.length} selected</small>
    </div>
</div>
<div class="row headings"><span>Source object</span><span>{detailColumnLabel}</span><span>{locationLabel}</span></div>
{#each visible as object (object.id)}
    {@const blockedReason = blockedReasons?.get(object.id)}
    {@const detail = detailById?.get(object.id)}
    <div class="row" class:row-blocked={!!blockedReason}>
        <label title={blockedReason || undefined}
            ><input
                type="checkbox"
                class="dialog-checkbox"
                checked={ids.has(object.id)}
                {disabled}
                aria-label={`${object.name}${blockedReason ? ' · Blocked' : ''} · ${object.location}`}
                onchange={() => toggle(object.id)}
            /><span class="row-name"
                >{object.name}{#if blockedReason}{' '}<span class="row-blocked-tag">· Blocked</span>{/if}</span
            ></label
        >
        <span class:detail-plain={detail !== undefined} class:detail-blocked={!!blockedReason} title={blockedReason}
            >{detail ?? object.kind}</span
        ><small>{object.location}</small>
    </div>
{/each}
{#each visible.filter((o) => ids.has(o.id) && o.dependencies.length) as root (root.id)}
    <details open={ids.size === 1}>
        <summary>Required by {root.name}</summary>
        {#each dependencies(root) as item (item.id)}
            <div class="row">
                <span><Icon name="lock" size={12} /> {item.name}</span><span>{item.kind}</span><small
                    >{item.location}</small
                >
            </div>
        {/each}
    </details>
{/each}
{#if roots.length > size}<ImportReportPagination
        count={roots.length}
        page={current}
        label="sources"
        onchange={(value) => (page = value)}
    />{/if}

<style>
    label,
    .row > span:first-child {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
    }
    .bulk-bar {
        display: flex;
        align-items: center;
        justify-content: space-between;
        flex-wrap: wrap;
        gap: 6px 8px;
        min-height: 28px;
        padding: 3px 6px;
    }
    .bulk {
        min-height: 22px;
    }
    .bulk-meta {
        display: flex;
        align-items: center;
        gap: 8px;
        margin-left: auto;
        flex: none;
    }
    .bulk-uncheck {
        height: 22px;
        min-height: 22px;
        padding: 0 8px;
        font-size: var(--dialog-metadata-font-size);
    }
    .row {
        display: grid;
        grid-template-columns: minmax(0, 1.35fr) minmax(96px, 0.7fr) minmax(0, 1fr);
        align-items: center;
        gap: 8px;
        min-height: 28px;
        padding: 3px 6px;
        overflow-wrap: anywhere;
    }
    .row > span:nth-child(2):not(.detail-plain) {
        text-transform: capitalize;
    }
    .detail-plain {
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text-muted);
    }
    .row-name {
        min-width: 0;
        overflow-wrap: anywhere;
    }
    .row-blocked-tag,
    .detail-blocked {
        color: var(--color-danger);
    }
    .row-blocked-tag {
        font-size: var(--dialog-metadata-font-size);
        white-space: nowrap;
    }
    .headings {
        background: var(--color-panel-raised);
        min-height: 24px;
        font-size: var(--dialog-table-header-font-size);
    }
    @media (forced-colors: active) {
        .headings {
            border-bottom: 1px solid CanvasText;
        }
    }
    small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }
    details {
        border-top: 1px solid var(--color-border);
    }
    summary {
        padding: 5px 6px;
        cursor: pointer;
    }
</style>
