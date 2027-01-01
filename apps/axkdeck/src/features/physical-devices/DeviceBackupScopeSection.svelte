<script lang="ts">
    import type { DeviceBackupWorkflow } from './backupWorkflow.svelte';
    import type { DeviceBackupInspection } from '../../lib/httpDeviceImaging';
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';
    import Icon from '../../lib/components/Icon.svelte';

    let {
        workflow,
        inspection,
        isDesktop,
    }: {
        workflow: DeviceBackupWorkflow;
        inspection: DeviceBackupInspection;
        isDesktop: boolean;
    } = $props();

    let sfsButton = $state<HTMLButtonElement>();
    let rawButton = $state<HTMLButtonElement>();
    const sfsRecommended = $derived(inspection.recommendedScope === 'LOGICAL_SFS');
    const rawRecommended = $derived(inspection.recommendedScope === 'FULL_RAW');

    function handleScopeKeydown(event: KeyboardEvent): void {
        if (!['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].includes(event.key)) return;
        event.preventDefault();
        if (!inspection.sfsExtent.available) return;
        if (workflow.scope === 'LOGICAL_SFS') {
            workflow.setScope('FULL_RAW');
            rawButton?.focus();
        } else {
            workflow.setScope('LOGICAL_SFS');
            sfsButton?.focus();
        }
    }
</script>

<section class="scope-section" aria-label="Backup scope">
    <h3>Copy scope</h3>
    <div class="scope-cards" role="radiogroup" aria-label="Copy scope">
        <button
            bind:this={sfsButton}
            type="button"
            role="radio"
            class="scope-card"
            class:selected={workflow.scope === 'LOGICAL_SFS'}
            class:unavailable={!inspection.sfsExtent.available}
            aria-checked={workflow.scope === 'LOGICAL_SFS'}
            tabindex={workflow.scope === 'LOGICAL_SFS' ? 0 : -1}
            disabled={workflow.busy || !inspection.sfsExtent.available}
            onclick={() => workflow.setScope('LOGICAL_SFS')}
            onkeydown={handleScopeKeydown}
        >
            <div class="scope-card-head">
                <strong>Logical Yamaha SFS extent</strong>
                {#if sfsRecommended}
                    <span class="scope-badge badge-recommended">Recommended</span>
                {:else if inspection.sfsExtent.available}
                    <span class="scope-badge badge-warning">Unvalidated</span>
                {:else}
                    <span class="scope-badge badge-muted">Unavailable</span>
                {/if}
            </div>
            {#if inspection.sfsExtent.available && inspection.sfsExtent.sizeBytes}
                <p class="scope-size mono">
                    {formatDeviceCapacity(
                        inspection.sfsExtent.sizeBytes,
                    )}{#if inspection.sfsExtent.partitionCount !== undefined}{' '}· {inspection.sfsExtent
                            .partitionCount}
                        {inspection.sfsExtent.partitionCount === 1 ? 'partition' : 'partitions'}{/if} · .hds
                </p>
                <p class="scope-desc">
                    {#if inspection.sfsExtent.validated}
                        Copies the validated Yamaha SFS filesystem without trailing unused card space.
                    {:else}
                        {inspection.sfsExtent.warning ||
                            'Yamaha SFS header found with consistency issues; full raw copy is recommended.'}
                    {/if}
                </p>
            {:else}
                <p class="scope-desc">
                    {inspection.sfsExtent.reason || 'No validated Yamaha SFS extent detected on this target.'}
                </p>
            {/if}
        </button>

        <button
            bind:this={rawButton}
            type="button"
            role="radio"
            class="scope-card"
            class:selected={workflow.scope === 'FULL_RAW'}
            aria-checked={workflow.scope === 'FULL_RAW'}
            tabindex={workflow.scope === 'FULL_RAW' || !inspection.sfsExtent.available ? 0 : -1}
            disabled={workflow.busy}
            onclick={() => workflow.setScope('FULL_RAW')}
            onkeydown={handleScopeKeydown}
        >
            <div class="scope-card-head">
                <strong>Full raw target copy</strong>
                {#if !inspection.sfsExtent.available}
                    <span class="scope-badge badge-recommended">Auto-selected</span>
                {:else if rawRecommended}
                    <span class="scope-badge badge-recommended">Recommended</span>
                {:else}
                    <span class="scope-badge badge-muted">Raw image</span>
                {/if}
            </div>
            <p class="scope-size mono">
                {formatDeviceCapacity(inspection.rawExtent.sizeBytes)} ·
                {inspection.rawExtent.sectorCount.toLocaleString()} sectors · .img
            </p>
            <p class="scope-desc">
                Copies every raw sector of this target or slice, including unrecognized or damaged layouts.
            </p>
        </button>
    </div>
</section>

{#if inspection.warnings.length}
    <div class="callout-warning">
        {#each inspection.warnings as warning}<p>{warning}</p>{/each}
    </div>
{/if}

<section class="destination-section" aria-label="Backup destination">
    <div class="destination-header">
        <h3>Destination image</h3>
        {#if isDesktop}
            <div class="dialog-segmented-control" role="group" aria-label="Destination location">
                <button
                    type="button"
                    aria-pressed={workflow.destinationKind === 'computer'}
                    disabled={workflow.busy}
                    onclick={() => workflow.setDestinationKind('computer')}
                >
                    This computer
                </button>
                <button
                    type="button"
                    aria-pressed={workflow.destinationKind === 'workspace'}
                    disabled={workflow.busy}
                    onclick={() => workflow.setDestinationKind('workspace')}
                >
                    Storage location
                </button>
            </div>
        {/if}
    </div>
    <div class="path-well">
        <span class="path-value mono" title={workflow.destinationDisplay}>
            {workflow.destinationDisplay || `Suggested: ${workflow.suggestedFileName}`}
        </span>
        <button
            type="button"
            class="secondary-button"
            disabled={workflow.busy}
            onclick={() => void workflow.browseDestination()}
        >
            <Icon name="folder-open" size={14} /> Browse…
        </button>
    </div>
    <label class="checkbox-row">
        <input class="dialog-checkbox" type="checkbox" disabled={workflow.busy} bind:checked={workflow.computeSha256} />
        Compute SHA-256 checksum while reading (single pass, no extra read)
    </label>
</section>

<style>
    h3 {
        margin: 0;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .scope-section,
    .destination-section {
        display: grid;
        gap: 8px;
    }
    .scope-cards {
        display: grid;
        grid-template-columns: repeat(2, minmax(0, 1fr));
        gap: 8px;
    }
    .scope-card {
        display: grid;
        align-content: start;
        gap: 4px;
        padding: 10px;
        border-radius: 6px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        text-align: left;
        cursor: pointer;
    }
    .scope-card.selected {
        border-color: var(--state-active-border);
        background: color-mix(in srgb, var(--color-accent) 10%, var(--color-bg-deep));
    }
    .scope-card.unavailable {
        opacity: 0.58;
        cursor: not-allowed;
    }
    .scope-card-head {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 6px;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .scope-badge {
        padding: 1px 6px;
        border-radius: 999px;
        font-size: var(--dialog-metadata-font-size);
        font-weight: 600;
        white-space: nowrap;
    }
    .badge-recommended {
        background: color-mix(in srgb, var(--color-accent) 18%, transparent);
        color: var(--color-accent);
    }
    .badge-warning {
        background: color-mix(in srgb, var(--color-warning) 18%, transparent);
        color: var(--color-warning);
    }
    .badge-muted {
        background: var(--color-panel-raised);
        color: var(--color-text-muted);
    }
    .scope-size {
        margin: 0;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text-strong);
    }
    .scope-desc {
        margin: 0;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text-muted);
        line-height: 1.4;
    }
    .callout-warning {
        display: grid;
        gap: 5px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, var(--color-bg-deep));
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
    }
    .destination-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
    }
    @media (forced-colors: active) {
        .scope-card.selected {
            border: 2px solid Highlight;
        }
    }
    .path-well {
        display: flex;
        align-items: center;
        gap: 8px;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }
    .path-value {
        flex: 1;
        min-width: 0;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text);
        overflow-wrap: anywhere;
    }
    .checkbox-row {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        font-size: var(--dialog-body-font-size);
    }
    .mono {
        font-family: var(--font-mono);
    }
    p {
        margin: 0;
    }
    @media (max-width: 540px) {
        .scope-cards {
            grid-template-columns: minmax(0, 1fr);
        }
    }
</style>
