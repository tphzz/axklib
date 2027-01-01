<script lang="ts">
    import type { DeviceWorkflow } from './workflow.svelte';
    import { modal } from '../../lib/modal';
    import Icon from '../../lib/components/Icon.svelte';

    let { workflow }: { workflow: DeviceWorkflow } = $props();
    const operation = $derived(workflow.selectedPendingOperation);
    const isNonJournaledWrite = $derived(operation?.kind === 'WRITE_IMAGE');
</script>

{#if workflow.abandonModalOpen && operation}
    <div
        class="dialog-backdrop dialog-backdrop-top"
        role="presentation"
        onclick={(event) => {
            if (event.target === event.currentTarget) workflow.cancelAbandon();
        }}
    >
        <div
            class="dialog-shell abandon-confirmation"
            role="dialog"
            aria-modal="true"
            aria-labelledby="abandon-operation-title"
            use:modal={{ onescape: workflow.busy ? undefined : () => workflow.cancelAbandon() }}
        >
            <header class="dialog-header">
                <div class="abandon-header-title">
                    <Icon name="triangle-alert" size={15} />
                    <h2 id="abandon-operation-title">Abandon interrupted operation</h2>
                </div>
                <button
                    class="icon-button"
                    type="button"
                    aria-label="Close"
                    disabled={workflow.busy}
                    onclick={() => workflow.cancelAbandon()}
                >
                    <Icon name="close" size={15} />
                </button>
            </header>
            <div class="abandon-content">
                <div class="abandon-danger-callout" role="note">
                    <Icon name="triangle-alert" size={14} />
                    <span>
                        {#if isNonJournaledWrite}
                            Abandoning marks this interrupted non-journaled raw image write ABANDONED and clears the
                            carrier lock. Previous data cannot be restored automatically; rewrite a complete image or
                            format the target afterward.
                        {:else}
                            Abandoning marks this interrupted operation ABANDONED and permanently discards its recovery
                            journal without restoring original bytes. Use only if the card was lost, failed, or cannot
                            be recovered.
                        {/if}
                    </span>
                </div>
                <dl class="abandon-details">
                    <div>
                        <dt>Operation ID</dt>
                        <dd class="mono">{operation.operationId}</dd>
                    </div>
                    <div>
                        <dt>Target</dt>
                        <dd>
                            {operation.serial
                                ? `${operation.targetLabel} (${operation.serial})`
                                : operation.targetLabel}
                        </dd>
                    </div>
                    <div>
                        <dt>Current state</dt>
                        <dd>{operation.state} ({operation.kind})</dd>
                    </div>
                </dl>
                <label class="abandon-ack">
                    <input
                        class="dialog-checkbox"
                        type="checkbox"
                        disabled={workflow.busy}
                        bind:checked={workflow.abandonAcknowledged}
                    />
                    <span>
                        {#if isNonJournaledWrite}
                            I understand this raw image write had no recovery journal and the target remains partially
                            overwritten until rewritten or reformatted.
                        {:else}
                            I understand this permanently deletes the recovery journal and may leave the card unreadable
                            until reformatted.
                        {/if}
                    </span>
                </label>
                <label class="abandon-typed">
                    <span id="abandon-phrase-hint">Type <code class="abandon-phrase">ABANDON</code></span>
                    <input
                        class="dialog-field-control"
                        aria-label="Abandon confirmation"
                        aria-describedby="abandon-phrase-hint"
                        disabled={workflow.busy}
                        bind:value={workflow.abandonConfirmationText}
                        autocomplete="off"
                        spellcheck="false"
                        onkeydown={(event) => {
                            if (event.key === 'Enter') event.preventDefault();
                        }}
                    />
                </label>
                {#if workflow.abandonError}
                    <p class="dialog-error" role="alert">{workflow.abandonError}</p>
                {/if}
            </div>
            <footer class="dialog-footer">
                <span class="dialog-footer-status" role="status">
                    {workflow.busy
                        ? 'Abandoning interrupted operation...'
                        : isNonJournaledWrite
                          ? 'Cancel keeps the carrier lock in place'
                          : 'Cancel keeps the recovery journal'}
                </span>
                <div class="dialog-footer-actions">
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={workflow.busy}
                        data-dialog-initial-focus
                        onclick={() => workflow.cancelAbandon()}
                    >
                        Cancel
                    </button>
                    <button
                        type="button"
                        class="danger-button"
                        disabled={!workflow.canAbandon}
                        onclick={() => void workflow.confirmAbandon()}
                    >
                        Abandon operation
                    </button>
                </div>
            </footer>
        </div>
    </div>
{/if}

<style>
    .abandon-confirmation {
        width: min(580px, calc(100vw - 24px));
        max-height: calc(100dvh - 24px);
    }
    .abandon-header-title {
        display: flex;
        align-items: center;
        gap: 8px;
        color: var(--color-danger);
    }
    .abandon-header-title :global(svg),
    .abandon-danger-callout :global(svg) {
        flex: none;
    }
    .abandon-danger-callout :global(svg) {
        margin-top: 1px;
    }
    .abandon-header-title h2 {
        color: var(--color-danger);
    }
    .abandon-content {
        padding: 12px 14px;
        display: flex;
        flex-direction: column;
        gap: 10px;
        overflow: auto;
        min-height: 0;
        font-size: var(--dialog-body-font-size);
    }
    .abandon-danger-callout {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-danger) 48%, transparent);
        background: color-mix(in srgb, var(--color-danger) 11%, var(--color-panel));
        color: var(--color-danger);
        line-height: 1.45;
    }
    .abandon-details {
        margin: 0;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        gap: 5px;
    }
    .abandon-details div {
        display: grid;
        grid-template-columns: 104px minmax(0, 1fr);
        gap: 8px;
        align-items: baseline;
    }
    .abandon-details dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .abandon-details dd {
        margin: 0;
        color: var(--color-text-strong);
        overflow-wrap: anywhere;
    }
    .mono {
        font-family: var(--font-mono);
    }
    .abandon-ack {
        display: flex;
        align-items: flex-start;
        gap: 8px;
    }
    .abandon-typed {
        display: grid;
        gap: 6px;
        font-size: var(--dialog-label-font-size);
    }
    .abandon-phrase {
        padding: 1px 5px;
        border: 1px solid var(--color-border);
        border-radius: 3px;
        background: var(--color-bg-deep);
        color: var(--color-danger);
        font-size: var(--dialog-body-font-size);
        user-select: none;
    }
    p {
        margin: 0;
    }
</style>
