<script lang="ts">
    import { onDestroy, tick } from 'svelte';
    import type { ExportCompletionState } from '../exportCompletion';
    import { revealActionLabel } from '../exportCompletion';
    import type { JobOutputLine } from '../jobOutput';
    import { modal } from '../modal';
    import ExportCompletionPanel from './ExportCompletionPanel.svelte';
    import Icon from './Icon.svelte';

    interface Props {
        mode: 'import' | 'export';
        title: string;
        phase: 'running' | 'completed' | 'error';
        percent: number;
        phaseLabel: string;
        detailLabel: string;
        retainedSummary: string;
        cancelling: boolean;
        error: string;
        completion?: ExportCompletionState | null;
        consoleLines?: readonly JobOutputLine[];
        consoleTruncated?: boolean;
        stagingCleanedUp?: boolean;
        oncancel: () => void;
        onretry?: () => void;
        onreveal?: () => void;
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
        completion = null,
        consoleLines = [],
        consoleTruncated = false,
        stagingCleanedUp = true,
        oncancel,
        onretry,
        onreveal,
    }: Props = $props();

    let dialogEl = $state<HTMLDivElement>();
    let consoleBodyEl = $state<HTMLDivElement>();
    let consoleExpanded = $state(true);
    let autoScroll = $state(true);
    let copied = $state(false);
    let copyTimer: ReturnType<typeof setTimeout> | undefined;

    const clampedPercent = $derived(Math.max(0, Math.min(100, Math.round(percent))));
    const runningHint = $derived(
        mode === 'import'
            ? 'Converting into temporary staging. The target A-Series image is not modified until you confirm in Import packages.'
            : 'Synthesizing temporary A-Series image and running ConvertWithMoss. Temporary staging files are removed automatically.',
    );
    const footerStatus = $derived(
        phase === 'completed'
            ? completion && completion.warnings.length > 0
                ? 'Exported with warnings'
                : 'Export complete'
            : phase === 'error'
              ? mode === 'import'
                  ? 'Conversion failed'
                  : 'Export failed'
              : cancelling
                ? 'Cancelling ConvertWithMoss…'
                : 'Running ConvertWithMoss…',
    );
    const hasReveal = $derived(phase === 'completed' && Boolean(completion?.revealToken && onreveal));
    const showConsole = $derived(phase === 'running' || consoleLines.length > 0);
    const consoleMeta = $derived.by(() => {
        const count = consoleLines.length;
        const noun = count === 1 ? 'line' : 'lines';
        if (consoleTruncated) {
            return `Last ${count} ${noun} · truncated`;
        }
        if (count === 0) return phase === 'running' ? 'waiting' : 'empty';
        if (phase === 'completed') return `${count} ${noun} · finished`;
        return phase === 'running' ? `${count} ${noun} · live` : `${count} ${noun} · failed`;
    });

    function formatConsoleLine(line: JobOutputLine): string {
        if (line.stream === 'STDERR' && !line.text.startsWith('[stderr]') && !line.text.startsWith('[axklib]')) {
            return `[stderr] ${line.text}`;
        }
        return line.text;
    }

    function consoleLineClass(line: JobOutputLine): string {
        if (line.stream === 'STDERR') {
            if (/exception|error|failed|fatal|corrupt|exited with code/i.test(line.text)) return 'is-stderr-error';
            return 'is-stderr';
        }
        if (line.text.startsWith('[axklib]')) return 'is-meta';
        return 'is-stdout';
    }

    function handleConsoleScroll(): void {
        if (!consoleBodyEl) return;
        const distanceToBottom = consoleBodyEl.scrollHeight - consoleBodyEl.scrollTop - consoleBodyEl.clientHeight;
        autoScroll = distanceToBottom <= 20;
    }

    async function copyConsole(): Promise<void> {
        if (consoleLines.length === 0 || !navigator.clipboard?.writeText) return;
        const payload = consoleLines.map(formatConsoleLine).join('\n');
        try {
            await navigator.clipboard.writeText(payload);
            copied = true;
            clearTimeout(copyTimer);
            copyTimer = setTimeout(() => {
                copied = false;
            }, 1500);
        } catch {
            // Clipboard API may be unavailable in restricted contexts.
        }
    }

    $effect(() => {
        const currentPhase = phase;
        if (currentPhase === 'completed') consoleExpanded = false;
        void tick().then(() => {
            if (!dialogEl || dialogEl.contains(document.activeElement)) return;
            const target =
                dialogEl.querySelector<HTMLElement>('[data-dialog-initial-focus]:not(:disabled)') ??
                dialogEl.querySelector<HTMLElement>('button:not(:disabled)') ??
                dialogEl;
            target.focus({ preventScroll: true });
        });
    });

    $effect(() => {
        const count = consoleLines.length;
        const expanded = consoleExpanded;
        if (!expanded || !autoScroll || count === 0) return;
        void tick().then(() => {
            if (consoleBodyEl && autoScroll) {
                consoleBodyEl.scrollTop = consoleBodyEl.scrollHeight;
            }
        });
    });

    onDestroy(() => {
        clearTimeout(copyTimer);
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
            {:else if phase === 'completed' && completion}
                <ExportCompletionPanel {completion} />
            {:else}
                <!-- svelte-ignore a11y_no_noninteractive_tabindex (The bounded error region must support keyboard scrolling.) -->
                <div class="cwm-error-card" role="alert" tabindex="0" aria-label="Error details">
                    <Icon name="triangle-alert" size={14} />
                    <div class="cwm-error-copy">
                        <strong>
                            {mode === 'import' ? 'ConvertWithMoss conversion failed' : 'ConvertWithMoss export failed'}
                        </strong>
                        <p>{error}</p>
                        {#if stagingCleanedUp}
                            <p>Temporary staging files were cleaned up automatically.</p>
                        {/if}
                    </div>
                </div>
                {#if retainedSummary}
                    <div class="cwm-retained-well">
                        <span class="cwm-retained-eyebrow">Retained selection</span>
                        <span class="cwm-retained-value">{retainedSummary}</span>
                    </div>
                {/if}
            {/if}

            {#if showConsole}
                <section class="cwm-console-panel" aria-label="ConvertWithMoss output">
                    <div class="cwm-console-header">
                        <button
                            class="cwm-console-toggle"
                            type="button"
                            aria-expanded={consoleExpanded}
                            aria-controls={consoleExpanded ? 'cwm-console-log' : undefined}
                            onclick={() => (consoleExpanded = !consoleExpanded)}
                        >
                            <Icon
                                name="chevron"
                                size={12}
                                class={consoleExpanded ? 'cwm-console-chevron expanded' : 'cwm-console-chevron'}
                            />
                            <strong>ConvertWithMoss output</strong>
                            <span class="cwm-console-meta">{consoleMeta}</span>
                        </button>
                        <div class="cwm-console-actions">
                            <button
                                class="cwm-console-action"
                                type="button"
                                disabled={consoleLines.length === 0}
                                onclick={() => void copyConsole()}
                            >
                                {copied ? 'Copied' : 'Copy'}
                            </button>
                        </div>
                    </div>
                    {#if consoleExpanded}
                        <!-- svelte-ignore a11y_no_noninteractive_tabindex (Bounded scrollable output log must be keyboard accessible.) -->
                        <div
                            bind:this={consoleBodyEl}
                            id="cwm-console-log"
                            class="cwm-console-body"
                            role="log"
                            aria-label="ConvertWithMoss console log"
                            aria-live="off"
                            tabindex="0"
                            onscroll={handleConsoleScroll}
                        >
                            {#if consoleLines.length === 0}
                                <div class="cwm-console-line is-meta">Waiting for ConvertWithMoss output…</div>
                            {:else}
                                {#each consoleLines as line (line.lineNumber)}
                                    <div class={`cwm-console-line ${consoleLineClass(line)}`}>
                                        {formatConsoleLine(line)}
                                    </div>
                                {/each}
                            {/if}
                        </div>
                    {/if}
                </section>
            {/if}

            {#if phase === 'running'}
                <p class="cwm-progress-hint">{runningHint}</p>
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
                {:else if phase === 'completed'}
                    <button
                        class={hasReveal ? 'secondary-button' : 'primary-button'}
                        type="button"
                        data-dialog-initial-focus={!hasReveal ? '' : undefined}
                        onclick={oncancel}
                    >
                        Done
                    </button>
                    {#if hasReveal}
                        <button class="primary-button" type="button" data-dialog-initial-focus="" onclick={onreveal}>
                            <Icon name="folder-open" size={14} />
                            {revealActionLabel(completion?.revealKind)}
                        </button>
                    {/if}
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
        width: min(560px, calc(100vw - 32px));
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
    .cwm-console-panel {
        border: 1px solid var(--color-border);
        border-radius: 6px;
        background: var(--color-panel-raised);
        overflow: hidden;
    }
    .cwm-console-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
        padding: 6px 8px;
    }
    .cwm-console-toggle {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
        padding: 2px 6px 2px 4px;
        border: 0;
        border-radius: 4px;
        background: transparent;
        color: var(--color-text-strong);
        font-size: var(--dialog-label-font-size);
        cursor: pointer;
    }
    .cwm-console-toggle:hover {
        background: var(--color-secondary-hover);
    }
    .cwm-console-toggle:focus-visible,
    .cwm-console-action:focus-visible,
    .cwm-console-body:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: -2px;
    }
    .cwm-console-toggle strong {
        font-weight: 600;
        white-space: nowrap;
    }
    .cwm-console-meta {
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        font-variant-numeric: tabular-nums;
        white-space: nowrap;
        overflow: hidden;
        text-overflow: ellipsis;
    }
    .cwm-console-toggle :global(.cwm-console-chevron) {
        flex: none;
        color: var(--color-text-muted);
        transition: transform 0.12s ease;
    }
    .cwm-console-toggle :global(.cwm-console-chevron.expanded) {
        transform: rotate(90deg);
    }
    .cwm-console-actions {
        display: flex;
        align-items: center;
        gap: 6px;
        flex: none;
    }
    .cwm-console-action {
        padding: 2px 8px;
        min-height: 22px;
        border: 1px solid var(--color-control-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        cursor: pointer;
    }
    .cwm-console-action:hover:not(:disabled) {
        background: var(--color-secondary-hover);
        border-color: var(--color-secondary-hover-border);
    }
    .cwm-console-action:disabled {
        opacity: 0.45;
        cursor: default;
    }
    .cwm-console-body {
        height: 164px;
        max-height: 180px;
        overflow-y: auto;
        padding: 8px 10px;
        border-top: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.45;
    }
    .cwm-console-line {
        white-space: pre-wrap;
        overflow-wrap: anywhere;
    }
    .cwm-console-line.is-stdout {
        color: var(--color-text);
    }
    .cwm-console-line.is-meta {
        color: var(--color-text-muted);
    }
    .cwm-console-line.is-stderr {
        color: var(--color-warning);
    }
    .cwm-console-line.is-stderr-error {
        color: var(--color-danger);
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
        max-height: 150px;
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
        .cwm-console-panel {
            border: 1px solid ButtonBorder;
        }
        .cwm-console-toggle,
        .cwm-console-toggle :global(.cwm-console-chevron) {
            color: ButtonText;
        }
        .cwm-console-body {
            border-top: 1px solid ButtonBorder;
            background: Canvas;
            color: CanvasText;
        }
        .cwm-console-line.is-stdout,
        .cwm-console-line.is-meta,
        .cwm-console-line.is-stderr,
        .cwm-console-line.is-stderr-error {
            color: CanvasText;
        }
        .cwm-console-action {
            border: 1px solid ButtonBorder;
            background: ButtonFace;
            color: ButtonText;
        }
        .cwm-console-toggle:focus-visible,
        .cwm-console-action:focus-visible,
        .cwm-console-body:focus-visible {
            outline: 2px solid Highlight;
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
