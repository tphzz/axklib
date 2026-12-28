<script lang="ts">
    import { tick } from 'svelte';
    import { modal } from '../modal';
    import Icon from './Icon.svelte';

    interface Props {
        mode: 'import' | 'export';
        title: string;
        phase: 'running' | 'error';
        percent: number;
        phaseLabel: string;
        detailLabel: string;
        retainedSummary: string;
        cancelling: boolean;
        error: string;
        oncancel: () => void;
        onretry?: () => void;
    }

    let {
        mode,
        title,
        phase,
        percent,
        phaseLabel,
        detailLabel,
        retainedSummary,
        cancelling,
        error,
        oncancel,
        onretry,
    }: Props = $props();

    let dialogEl = $state<HTMLDivElement>();

    const clampedPercent = $derived(Math.max(0, Math.min(100, Math.round(percent))));
    const runningHint = $derived(
        mode === 'import'
            ? 'Converting into temporary staging. The target A-Series image is not modified until you confirm in Import packages.'
            : 'Synthesizing temporary A-Series image and running ConvertWithMoss. Temporary staging files are removed automatically.',
    );
    const footerStatus = $derived(
        phase === 'error'
            ? mode === 'import'
                ? 'Conversion failed'
                : 'Export failed'
            : cancelling
              ? 'Cancelling ConvertWithMoss…'
              : 'Running ConvertWithMoss…',
    );

    $effect(() => {
        const currentPhase = phase;
        void currentPhase;
        void tick().then(() => {
            if (!dialogEl || dialogEl.contains(document.activeElement)) return;
            const target =
                dialogEl.querySelector<HTMLElement>('[data-dialog-initial-focus]:not(:disabled)') ??
                dialogEl.querySelector<HTMLElement>('button:not(:disabled)') ??
                dialogEl;
            target.focus({ preventScroll: true });
        });
    });
</script>

<div class="dialog-backdrop" role="presentation">
    <div
        bind:this={dialogEl}
        class="dialog-shell cwm-progress-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="cwm-progress-title"
        aria-busy={phase === 'running'}
        tabindex="-1"
        use:modal={{ onescape: cancelling ? undefined : oncancel }}
    >
        <header class="dialog-header">
            <h2 id="cwm-progress-title">{title}</h2>
            <button class="icon-button" type="button" aria-label="Close" disabled={cancelling} onclick={oncancel}>
                <Icon name="close" size={15} />
            </button>
        </header>

        <div class="cwm-progress-body">
            {#if phase === 'running'}
                <div class="cwm-progress-header">
                    <strong>{phaseLabel || 'Running ConvertWithMoss'}</strong>
                    <span class="cwm-progress-percent">{clampedPercent}%</span>
                </div>
                <progress
                    class="cwm-progress-bar"
                    value={clampedPercent}
                    max={100}
                    aria-label={`${title}: ${clampedPercent}%`}
                ></progress>
                <div class="cwm-detail-well" title={detailLabel}>
                    <span>{detailLabel || 'Waiting for ConvertWithMoss progress…'}</span>
                </div>
                <p class="cwm-progress-hint">{runningHint}</p>
            {:else}
                <!-- svelte-ignore a11y_no_noninteractive_tabindex (The bounded error region must support keyboard scrolling.) -->
                <div class="cwm-error-card" role="alert" tabindex="0" aria-label="Error details">
                    <Icon name="triangle-alert" size={14} />
                    <div class="cwm-error-copy">
                        <strong>
                            {mode === 'import' ? 'ConvertWithMoss conversion failed' : 'ConvertWithMoss export failed'}
                        </strong>
                        <p>{error}</p>
                        <p>Temporary staging files were cleaned up automatically.</p>
                    </div>
                </div>
                {#if retainedSummary}
                    <div class="cwm-retained-well">
                        <span class="cwm-retained-eyebrow">Retained selection</span>
                        <span class="cwm-retained-value">{retainedSummary}</span>
                    </div>
                {/if}
            {/if}
        </div>

        <footer class="dialog-footer">
            <span class="dialog-footer-status" class:dialog-error={phase === 'error'} role="status" title={footerStatus}
                >{footerStatus}</span
            >
            <div class="dialog-footer-actions">
                {#if phase === 'running'}
                    <button
                        class="secondary-button"
                        type="button"
                        data-dialog-initial-focus=""
                        disabled={cancelling}
                        onclick={oncancel}
                    >
                        Cancel
                    </button>
                {:else}
                    <button
                        class="secondary-button"
                        type="button"
                        data-dialog-initial-focus={!onretry ? '' : undefined}
                        onclick={oncancel}>Close</button
                    >
                    {#if onretry}
                        <button class="primary-button" type="button" data-dialog-initial-focus="" onclick={onretry}
                            >Try again</button
                        >
                    {/if}
                {/if}
            </div>
        </footer>
    </div>
</div>

<style>
    .cwm-progress-dialog {
        width: min(440px, calc(100vw - 32px));
    }
    .cwm-progress-body {
        display: grid;
        align-content: start;
        gap: 12px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .cwm-progress-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
    }
    .cwm-progress-header strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        min-width: 0;
        overflow-wrap: anywhere;
    }
    .cwm-progress-percent {
        flex: none;
        color: var(--color-accent);
        font-family: var(--font-mono);
        font-size: var(--dialog-control-font-size);
        font-variant-numeric: tabular-nums;
    }
    .cwm-progress-bar {
        width: 100%;
        height: 8px;
        appearance: none;
        border: 1px solid var(--color-control-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
        overflow: hidden;
    }
    .cwm-progress-bar::-webkit-progress-bar {
        background: var(--color-bg-deep);
    }
    .cwm-progress-bar::-webkit-progress-value {
        background: var(--color-accent);
        border-radius: 3px;
    }
    .cwm-progress-bar::-moz-progress-bar {
        background: var(--color-accent);
        border-radius: 3px;
    }
    .cwm-detail-well {
        padding: 7px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        color: var(--color-text);
        font-family: var(--font-mono);
        font-size: var(--dialog-label-font-size);
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
    }
    .cwm-progress-hint {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .cwm-error-card {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 10px 12px;
        max-height: 180px;
        overflow-y: auto;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-danger-border) 70%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 35%, transparent);
    }
    .cwm-error-card:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: 1px;
    }
    .cwm-error-card :global(svg) {
        flex: none;
        margin-top: 1px;
        color: var(--color-danger);
    }
    .cwm-error-copy {
        display: grid;
        gap: 4px;
        min-width: 0;
    }
    .cwm-error-copy strong {
        color: var(--color-danger);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
    }
    .cwm-error-copy p {
        margin: 0;
        color: var(--color-text);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
        overflow-wrap: anywhere;
    }
    .cwm-retained-well {
        display: grid;
        gap: 4px;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }
    .cwm-retained-eyebrow {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        font-weight: 500;
        letter-spacing: 0;
    }
    .cwm-retained-value {
        color: var(--color-text);
        font-family: var(--font-mono);
        font-size: var(--dialog-label-font-size);
        overflow-wrap: anywhere;
    }
    .dialog-error {
        color: var(--color-danger);
    }
    @media (forced-colors: active) {
        .cwm-error-card {
            border: 2px solid Highlight;
        }
        .cwm-error-card :global(svg) {
            color: CanvasText;
        }
        .cwm-progress-bar {
            forced-color-adjust: none;
            border: 2px solid Highlight;
            background: Canvas;
        }
        .cwm-progress-bar::-webkit-progress-bar {
            background: Canvas;
        }
        .cwm-progress-bar::-webkit-progress-value {
            background: Highlight;
        }
        .cwm-progress-bar::-moz-progress-bar {
            background: Highlight;
        }
    }
</style>
