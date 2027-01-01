<script lang="ts">
    import type { importCapacityGroups } from '../importCapacity';
    import Icon from './Icon.svelte';
    let { groups }: { groups: ReturnType<typeof importCapacityGroups> } = $props();
</script>

{#if groups.length}
    <section class="capacity-issues-card" role="alert" aria-label="Partition space issues">
        <div class="capacity-issues-header">
            <Icon name="triangle-alert" size={14} class="capacity-issues-icon" />
            <strong>{groups.length} {groups.length === 1 ? 'issue prevents' : 'issues prevent'} import</strong>
        </div>
        {#each groups as group (group.partitionIndex)}
            <section class="capacity-issue">
                <strong>Not enough space on {group.name}</strong>
                <p>Choose another partition or free space, then review again.</p>
                <details>
                    <summary>Technical details</summary>
                    <div class="capacity-details">
                        {#each group.conflicts as conflict}<p>{conflict.message}</p>{/each}
                    </div>
                </details>
            </section>
        {/each}
    </section>
{/if}

<style>
    .capacity-issues-card {
        display: grid;
        gap: 8px;
        padding: 9px 11px 9px 13px;
        border: 1px solid var(--color-danger-border);
        border-left: 3px solid var(--color-danger-border);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-danger-surface) 34%, var(--color-bg-deep));
    }
    .capacity-issues-header {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
        color: var(--color-danger);
    }
    .capacity-issues-header :global(.capacity-issues-icon) {
        flex-shrink: 0;
    }
    .capacity-issues-header strong {
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        line-height: 1.3;
    }
    .capacity-issue {
        display: grid;
        gap: 4px;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
    }
    .capacity-issue strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-body-font-size);
    }
    .capacity-issue p {
        margin: 0;
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
    }
    summary {
        cursor: pointer;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }
    .capacity-details {
        margin-top: 4px;
        overflow-wrap: anywhere;
    }
    @media (forced-colors: active) {
        .capacity-issues-card {
            border: 2px solid Highlight;
            background: Canvas;
            color: CanvasText;
        }
        .capacity-issues-header,
        .capacity-issues-header :global(svg),
        .capacity-issue strong,
        .capacity-issue p,
        summary {
            color: CanvasText;
        }
        .capacity-issue {
            border: 1px solid ButtonBorder;
            background: Canvas;
        }
    }
</style>
