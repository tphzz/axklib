<script lang="ts">
    import type { Snippet } from 'svelte';
    import type { HTMLButtonAttributes } from 'svelte/elements';

    let {
        active = false,
        selected = false,
        slotLabel,
        children,
        trailing,
        ...attributes
    }: Omit<HTMLButtonAttributes, 'class' | 'type' | 'aria-pressed'> & {
        active?: boolean;
        selected?: boolean;
        slotLabel?: string;
        children: Snippet;
        trailing?: Snippet;
    } = $props();
</script>

{#if trailing}
    <div class="collection-row-frame" class:active class:selected>
        <button
            {...attributes}
            type="button"
            class="collection-row collection-row-trigger"
            class:has-slot={slotLabel !== undefined}
            class:active
            class:selected
            aria-pressed={selected}
        >
            {#if slotLabel !== undefined}<span class="collection-row-slot">{slotLabel}</span>{/if}
            <span class="collection-row-identity">{@render children()}</span>
        </button>
        {@render trailing()}
    </div>
{:else}
    <button
        {...attributes}
        type="button"
        class="collection-row"
        class:has-slot={slotLabel !== undefined}
        class:active
        class:selected
        aria-pressed={selected}
    >
        {#if slotLabel !== undefined}<span class="collection-row-slot">{slotLabel}</span>{/if}
        <span class="collection-row-identity">{@render children()}</span>
    </button>
{/if}

<style>
    .collection-row,
    .collection-row-frame {
        display: grid;
        box-sizing: border-box;
        width: 100%;
        height: var(--density-row);
        min-width: 0;
        min-height: var(--density-row);
        grid-template-columns: minmax(0, 1fr);
        align-items: center;
        gap: 4px;
        padding: 0;
        overflow: hidden;
        color: var(--color-text);
        border: 1px solid transparent;
        border-bottom-color: var(--color-border);
        background: transparent;
        cursor: pointer;
        text-align: left;
        transition: 130ms ease;
        font: inherit;
    }

    .collection-row.has-slot {
        grid-template-columns: 30px minmax(0, 1fr);
    }

    .collection-row-frame {
        grid-template-columns: minmax(0, 1fr) 26px var(--contained-playback-clearance);
        gap: 0;
        cursor: default;
    }

    .collection-row-trigger {
        height: 100%;
        min-height: 0;
        border: 0;
        border-radius: 0;
        background: transparent;
        color: inherit;
    }

    .collection-row-trigger:hover,
    .collection-row-trigger.active,
    .collection-row-trigger.selected {
        border: 0;
        border-radius: 0;
        background: transparent;
    }

    .collection-row-slot {
        align-self: stretch;
        padding: 3px 6px 1px;
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: 8.5px;
        line-height: 10px;
    }

    .collection-row:not(.collection-row-trigger):hover,
    .collection-row-frame:hover {
        border-color: var(--state-active-border);
        border-radius: 5px;
        background: var(--state-hover-surface);
    }

    .collection-row:not(.collection-row-trigger).active,
    .collection-row-frame.active {
        border-color: var(--state-active-border);
        border-radius: 5px;
    }

    .collection-row:not(.collection-row-trigger).selected,
    .collection-row-frame.selected {
        color: #e8edf1;
        border-color: var(--state-active-border);
        border-radius: 5px;
        background: var(--state-selected-row-surface);
    }

    .collection-row-identity {
        display: flex;
        box-sizing: border-box;
        min-width: 0;
        min-height: calc(var(--density-row) - 2px);
        flex-direction: column;
        justify-content: center;
        padding: 2px 6px;
        overflow: hidden;
        font-size: 10px;
        line-height: 10px;
    }

    .has-slot .collection-row-identity {
        padding-left: 0;
    }
</style>
