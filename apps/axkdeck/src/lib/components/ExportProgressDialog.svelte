<script lang="ts">
    import { tick } from 'svelte';
    import type { ExportCompletionState } from '../exportCompletion';
    import { revealActionLabel } from '../exportCompletion';
    import { modal } from '../modal';
    import ExportCompletionPanel from './ExportCompletionPanel.svelte';
    import ExportProgressBar from './ExportProgressBar.svelte';
    import Icon from './Icon.svelte';

    interface Props {
        title: string;
        phase?: 'running' | 'completed';
        progressLabel?: string;
        progressPercent?: number | null;
        detailLabel?: string;
        cancellable?: boolean;
        completion?: ExportCompletionState | null;
        oncancel: () => void;
        ondone?: () => void;
        onreveal?: () => void;
    }

    let {
        title,
        phase = 'running',
        progressLabel = '',
        progressPercent = null,
        detailLabel = '',
        cancellable = false,
        completion = null,
        oncancel,
        ondone,
        onreveal,
    }: Props = $props();

    let dialogEl = $state<HTMLDivElement>();
    const isCompleted = $derived(phase === 'completed' && completion !== null);
    const hasReveal = $derived(isCompleted && Boolean(completion?.revealToken && onreveal));
    const closeHandler = $derived(isCompleted ? (ondone ?? oncancel) : cancellable ? oncancel : undefined);

    $effect(() => {
        if (!isCompleted) return;
        void tick().then(() => {
            if (!dialogEl) return;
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
        class="dialog-shell export-progress-dialog"
        role="dialog"
        aria-modal="true"
        aria-label={isCompleted ? `${title} complete` : `${title} progress`}
        aria-busy={!isCompleted}
        use:modal={{ onescape: closeHandler }}
    >
        <header class="dialog-header">
            <div class="export-progress-title">
                <Icon name="save" size={16} />
                <h2>{title}</h2>
            </div>
            {#if isCompleted}
                <button class="icon-button" type="button" aria-label="Close" onclick={ondone ?? oncancel}>
                    <Icon name="close" size={15} />
                </button>
            {/if}
        </header>

        <div class="export-progress-content">
            {#if isCompleted && completion}
                <ExportCompletionPanel {completion} />
            {:else}
                <ExportProgressBar phaseLabel={progressLabel || `${title}…`} percent={progressPercent} {detailLabel} />
            {/if}
        </div>

        {#if isCompleted}
            <footer class="dialog-footer">
                <span class="dialog-footer-status" role="status">
                    {completion && completion.warnings.length > 0 ? 'Exported with warnings' : 'Export complete'}
                </span>
                <div class="dialog-footer-actions">
                    {#if hasReveal}
                        <button class="secondary-button" type="button" onclick={onreveal}>
                            <Icon name="folder-open" size={14} />
                            {revealActionLabel(completion?.revealKind)}
                        </button>
                    {/if}
                    <button
                        class="primary-button"
                        type="button"
                        data-dialog-initial-focus=""
                        onclick={ondone ?? oncancel}
                    >
                        Done
                    </button>
                </div>
            </footer>
        {:else if cancellable}
            <footer class="dialog-footer">
                <span class="dialog-footer-status">{progressLabel}</span>
                <div class="dialog-footer-actions">
                    <button class="secondary-button" type="button" onclick={oncancel}>Cancel export</button>
                </div>
            </footer>
        {/if}
    </div>
</div>

<style>
    .export-progress-dialog {
        width: min(520px, calc(100vw - 32px));
    }

    .export-progress-title {
        display: flex;
        align-items: center;
        gap: 8px;
    }

    .export-progress-content {
        padding: 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
        display: flex;
        flex-direction: column;
        gap: 12px;
    }
</style>
