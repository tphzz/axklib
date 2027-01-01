<script lang="ts">
    import type { DeviceWriteImageWorkflow } from './writeImageWorkflow.svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import { modal } from '../../lib/modal';
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';

    let { workflow }: { workflow: DeviceWriteImageWorkflow } = $props();
</script>

{#if workflow.phase === 'confirming' && workflow.plan}
    {@const insp = workflow.plan.inspection}
    <div class="dialog-backdrop dialog-backdrop-top" role="presentation">
        <div
            class="dialog-shell write-confirmation"
            role="dialog"
            aria-modal="true"
            aria-labelledby="write-confirmation-title"
            use:modal={{ onescape: () => workflow.cancelConfirmation() }}
        >
            <header class="dialog-header danger-header">
                <div class="header-title">
                    <Icon name="triangle-alert" size={16} />
                    <h2 id="write-confirmation-title">Confirm write to physical media</h2>
                </div>
                <button
                    type="button"
                    class="icon-button"
                    aria-label="Cancel write confirmation"
                    onclick={() => workflow.cancelConfirmation()}
                >
                    <Icon name="close" size={15} />
                </button>
            </header>

            <div class="confirmation-content">
                <div class="no-journal-alert" role="alert">
                    <strong>No rollback journal — cancelling mid-write leaves partial data</strong>
                    <p>
                        This operation writes raw sectors directly to the target without creating a rollback journal. If
                        you cancel, close axkdeck, or disconnect the drive mid-write, previous data CANNOT be restored
                        automatically.
                    </p>
                </div>

                <dl class="scope-summary">
                    <dt>Source image</dt>
                    <dd class="strong">
                        {insp.sourceImage.displayName} · {formatDeviceCapacity(insp.sourceImage.sizeBytes)} ({insp
                            .sourceImage.summary})
                    </dd>
                    <dt>Target device</dt>
                    <dd class="strong">
                        {insp.candidate.model || 'USB storage'} ({insp.candidate.serial || 'No serial'})
                    </dd>
                    <dt>Native device</dt>
                    <dd class="mono">
                        {insp.candidate.identity.devicePath || 'Not reported'} · {insp.target.sectorSize} B sectors
                    </dd>
                    <dt>Write range</dt>
                    <dd class="mono">
                        {insp.target.offsetBytes.toLocaleString()} .. {(
                            insp.target.offsetBytes + insp.writeBytes
                        ).toLocaleString()}
                        bytes ({Math.floor(insp.writeBytes / insp.target.sectorSize).toLocaleString()} sectors)
                        {#if insp.unusedTailBytes > 0}
                            · {formatDeviceCapacity(insp.unusedTailBytes)} trailing bytes untouched
                        {/if}
                    </dd>
                    <dt>Verification</dt>
                    <dd>
                        {workflow.plan.verifyReadback
                            ? 'Streaming SHA-256 readback enabled'
                            : 'Readback verification disabled'}
                    </dd>
                </dl>

                <label class="ack">
                    <input class="dialog-checkbox" type="checkbox" bind:checked={workflow.exclusiveUseAcknowledged} />
                    No sampler or other SCSI host is accessing this carrier.
                </label>

                <label class="ack">
                    <input class="dialog-checkbox" type="checkbox" bind:checked={workflow.dataLossAcknowledged} />
                    I understand all existing data on this target will be permanently overwritten.
                </label>

                <label class="ack">
                    <input class="dialog-checkbox" type="checkbox" bind:checked={workflow.nonJournaledAcknowledged} />
                    I understand this raw write is not journaled and cancelling or disconnecting mid-write cannot restore
                    previous data.
                </label>

                <label class="typed">
                    <span class="typed-prompt" id="write-phrase-prompt">
                        Type <code class="phrase-chip">{insp.confirmationText}</code>
                        <span class="typed-hint">(non-selectable · Enter does not submit)</span>
                    </span>
                    <input
                        class="dialog-field-control"
                        aria-label="Physical device write confirmation"
                        aria-describedby="write-phrase-prompt"
                        bind:value={workflow.confirmationText}
                        autocomplete="off"
                        spellcheck="false"
                        onkeydown={(event) => {
                            if (event.key === 'Enter') event.preventDefault();
                        }}
                    />
                </label>
            </div>

            <footer class="dialog-footer">
                <span class="dialog-footer-status" role="status">Cancel leaves the target untouched</span>
                <div class="dialog-footer-actions">
                    <button
                        type="button"
                        class="secondary-button"
                        data-dialog-initial-focus
                        onclick={() => workflow.cancelConfirmation()}
                    >
                        Cancel
                    </button>
                    <button
                        type="button"
                        class="danger-button"
                        disabled={!workflow.canConfirmWrite}
                        onclick={() => void workflow.startWrite()}
                    >
                        Write image to device
                    </button>
                </div>
            </footer>
        </div>
    </div>
{/if}

<style>
    .write-confirmation {
        width: min(600px, calc(100vw - 24px));
        max-height: calc(100dvh - 24px);
        border-color: var(--color-danger-border);
    }
    .danger-header .header-title {
        display: flex;
        align-items: center;
        gap: 8px;
        color: var(--color-danger);
    }
    .danger-header h2 {
        color: var(--color-danger);
    }
    .confirmation-content {
        padding: 14px 16px;
        display: flex;
        flex-direction: column;
        gap: 12px;
        overflow-y: auto;
        min-height: 0;
    }
    .no-journal-alert {
        padding: 10px 12px;
        border: 1px solid var(--color-danger-border);
        border-radius: 5px;
        background: color-mix(in srgb, var(--color-danger-surface) 45%, var(--color-bg-deep));
        color: var(--color-danger-ink);
        display: grid;
        gap: 4px;
    }
    .no-journal-alert strong {
        font-size: var(--dialog-body-font-size);
    }
    .no-journal-alert p {
        margin: 0;
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
    }
    .scope-summary {
        margin: 0;
        padding: 10px 12px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        grid-template-columns: 104px minmax(0, 1fr);
        gap: 5px 10px;
    }
    dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    dd {
        margin: 0;
        min-width: 0;
        overflow-wrap: anywhere;
        font-size: var(--dialog-body-font-size);
    }
    dd.strong {
        color: var(--color-text-strong);
        font-weight: 600;
    }
    dd.mono {
        font-family: var(--font-mono);
    }
    .ack {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        font-size: var(--dialog-body-font-size);
        line-height: 1.4;
    }
    .typed {
        display: grid;
        gap: 6px;
        font-size: var(--dialog-label-font-size);
    }
    .typed-prompt {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 6px;
    }
    .phrase-chip {
        padding: 2px 7px;
        border-radius: 4px;
        border: 1px solid var(--color-danger-border);
        background: color-mix(in srgb, var(--color-danger-surface) 45%, var(--color-bg-deep));
        color: var(--color-danger-ink);
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
        font-weight: 600;
        user-select: none;
        overflow-wrap: anywhere;
    }
    .typed-hint {
        color: var(--color-text-muted);
    }
</style>
