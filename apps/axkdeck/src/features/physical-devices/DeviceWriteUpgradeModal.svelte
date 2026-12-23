<script lang="ts">
    import type { LiveDeviceState } from './liveDeviceState.svelte';
    import { modal } from '../../lib/modal';
    import Icon from '../../lib/components/Icon.svelte';

    let { live }: { live: LiveDeviceState } = $props();
</script>

{#if live.upgradeModalOpen}
    <div
        class="dialog-backdrop dialog-backdrop-top"
        role="presentation"
        onclick={(event) => {
            if (event.target === event.currentTarget) live.closeUpgradeModal();
        }}
    >
        <div
            class="dialog-shell upgrade-modal"
            role="dialog"
            aria-modal="true"
            aria-labelledby="upgrade-device-title"
            use:modal={{ onescape: live.authorizing ? undefined : () => live.closeUpgradeModal() }}
        >
            <header class="dialog-header">
                <div class="upgrade-header-title">
                    <Icon name="hard-drive" size={15} />
                    <h2 id="upgrade-device-title">Enable Read &amp; Write on physical device</h2>
                </div>
                <button
                    class="icon-button"
                    type="button"
                    aria-label="Close"
                    disabled={live.authorizing}
                    onclick={() => live.closeUpgradeModal()}
                >
                    <Icon name="close" size={15} />
                </button>
            </header>
            <div class="upgrade-content">
                <div class="upgrade-warning" role="note">
                    <Icon name="triangle-alert" size={14} />
                    <span>
                        Writes modify this physical card directly. Keep the device connected until operations finish and
                        eject before unplugging.
                    </span>
                </div>
                <dl class="upgrade-details">
                    <div>
                        <dt>Device</dt>
                        <dd>{live.model || 'USB device'}</dd>
                    </div>
                    {#if live.serial}
                        <div>
                            <dt>Serial</dt>
                            <dd class="mono">{live.serial}</dd>
                        </div>
                    {/if}
                    <div>
                        <dt>Target</dt>
                        <dd>
                            {`${live.targetLabel || 'Disk'}${live.targetSizeBytes > 0 ? ` · ${live.targetSizeBytes.toLocaleString()} bytes` : ''}${live.targetSectorSize > 0 ? ` · ${live.targetSectorSize} B` : ''}`}
                        </dd>
                    </div>
                    {#if live.devicePath}
                        <div>
                            <dt>Native device</dt>
                            <dd class="mono">{live.devicePath}</dd>
                        </div>
                    {/if}
                </dl>
                <label class="upgrade-ack">
                    <input
                        class="dialog-checkbox"
                        type="checkbox"
                        disabled={live.authorizing}
                        bind:checked={live.upgradeAcknowledged}
                    />
                    <span>No sampler or other SCSI host is accessing this carrier.</span>
                </label>
                <p class="upgrade-note">
                    An OS permission prompt may appear (UAC / polkit / authopen). If cancelled or denied, the device
                    remains open read-only.
                </p>
                {#if live.upgradeError}
                    <p class="dialog-error" role="alert">{live.upgradeError}</p>
                {/if}
            </div>
            <footer class="dialog-footer">
                <span class="dialog-footer-status" role="status" title={live.upgradeStatus}>{live.upgradeStatus}</span>
                <div class="dialog-footer-actions">
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={live.authorizing}
                        data-dialog-initial-focus
                        onclick={() => live.closeUpgradeModal()}
                    >
                        Cancel
                    </button>
                    <button
                        type="button"
                        class="primary-button"
                        disabled={!live.canSubmitUpgrade}
                        onclick={() => void live.confirmUpgrade()}
                    >
                        Enable Read &amp; Write
                    </button>
                </div>
            </footer>
        </div>
    </div>
{/if}

<style>
    .upgrade-modal {
        width: min(520px, calc(100vw - 24px));
        max-height: calc(100dvh - 24px);
    }
    .upgrade-header-title {
        display: flex;
        align-items: center;
        gap: 8px;
        min-width: 0;
    }
    .upgrade-header-title :global(svg),
    .upgrade-warning :global(svg) {
        flex: none;
    }
    .upgrade-warning :global(svg) {
        margin-top: 1px;
    }
    .upgrade-content {
        padding: 12px 14px;
        display: flex;
        flex-direction: column;
        gap: 10px;
        overflow: auto;
        min-height: 0;
        font-size: var(--dialog-body-font-size);
    }
    .upgrade-warning {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 48%, transparent);
        background: color-mix(in srgb, var(--color-warning) 11%, var(--color-panel));
        color: var(--color-warning);
        line-height: 1.45;
    }
    .upgrade-details {
        margin: 0;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        gap: 5px;
    }
    .upgrade-details div {
        display: grid;
        grid-template-columns: 104px minmax(0, 1fr);
        gap: 8px;
        align-items: baseline;
    }
    .upgrade-details dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .upgrade-details dd {
        margin: 0;
        color: var(--color-text-strong);
        overflow-wrap: anywhere;
    }
    .mono {
        font-family: var(--font-mono);
    }
    .upgrade-ack {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        color: var(--color-text);
    }
    .upgrade-note {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.45;
    }
    p {
        margin: 0;
    }
</style>
