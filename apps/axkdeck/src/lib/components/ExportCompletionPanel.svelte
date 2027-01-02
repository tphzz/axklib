<script lang="ts">
    import type { ExportCompletionState, TransferCompletionSummary } from '../exportCompletion';
    import Icon from './Icon.svelte';

    interface Props {
        completion: ExportCompletionState | TransferCompletionSummary;
        warningsLabel?: string;
        warningDetailsLabel?: string;
    }

    let {
        completion,
        warningsLabel = 'Export warnings',
        warningDetailsLabel = 'Export warning details',
    }: Props = $props();
    const revealError = $derived('revealError' in completion ? completion.revealError : '');
</script>

<div class="export-completion-panel">
    <section class="completion-callout completion-callout-success" aria-label={completion.headline}>
        <div class="completion-callout-head">
            <Icon name="check" size={14} />
            <strong>{completion.headline}</strong>
        </div>
        <p>{completion.detail}</p>
    </section>

    {#if completion.rows.length > 0}
        <dl class="completion-summary-grid">
            {#each completion.rows as row (row.label)}
                <dt>{row.label}</dt>
                <dd class:mono={row.mono}>{row.value}</dd>
            {/each}
        </dl>
    {/if}

    {#if completion.warnings.length > 0}
        <section class="completion-callout completion-callout-warning" aria-label={warningsLabel}>
            <div class="completion-callout-head">
                <Icon name="triangle-alert" size={14} />
                <strong
                    >{completion.warnings.length === 1 ? 'Warning' : `${completion.warnings.length} warnings`}</strong
                >
            </div>
            <!-- svelte-ignore a11y_no_noninteractive_tabindex (The bounded warning list supports keyboard scrolling.) -->
            <div class="completion-warning-scroll" role="region" aria-label={warningDetailsLabel} tabindex="0">
                <ul class="completion-warning-list">
                    {#each completion.warnings as warning, index (`${index}:${warning}`)}
                        <li>{warning}</li>
                    {/each}
                </ul>
            </div>
        </section>
    {/if}

    {#if revealError}
        <section class="completion-callout completion-callout-danger" role="alert">
            <div class="completion-callout-head">
                <Icon name="triangle-alert" size={14} />
                <strong>Could not open location</strong>
            </div>
            <p>{revealError}</p>
        </section>
    {/if}
</div>

<style>
    .export-completion-panel {
        display: flex;
        flex-direction: column;
        gap: 10px;
    }
    .completion-callout {
        display: grid;
        gap: 5px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
    }
    .completion-callout-success {
        border-color: color-mix(in srgb, var(--color-success) 50%, transparent);
        background: color-mix(in srgb, var(--color-success) 10%, var(--color-bg-deep));
    }
    .completion-callout-warning {
        border-color: color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, var(--color-bg-deep));
    }
    .completion-callout-danger {
        border-color: color-mix(in srgb, var(--color-danger-border) 70%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 35%, var(--color-bg-deep));
        color: var(--color-danger-ink);
    }
    .completion-callout-head {
        display: flex;
        align-items: center;
        gap: 6px;
    }
    .completion-callout-success .completion-callout-head {
        color: var(--color-success);
    }
    .completion-callout-warning .completion-callout-head {
        color: var(--color-warning);
    }
    .completion-callout-danger .completion-callout-head {
        color: var(--color-danger);
    }
    .completion-callout p {
        margin: 0;
        overflow-wrap: anywhere;
    }
    .completion-summary-grid {
        margin: 0;
        padding: 10px 12px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        grid-template-columns: 96px minmax(0, 1fr);
        gap: 6px 10px;
    }
    .completion-summary-grid dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .completion-summary-grid dd {
        margin: 0;
        min-width: 0;
        overflow-wrap: anywhere;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .completion-summary-grid dd.mono {
        font-family: var(--font-mono);
    }
    .completion-warning-scroll {
        max-height: 96px;
        overflow-y: auto;
    }
    .completion-warning-list {
        margin: 0;
        padding-left: 16px;
        display: grid;
        gap: 3px;
        font-size: var(--dialog-label-font-size);
        overflow-wrap: anywhere;
    }
    @media (forced-colors: active) {
        .completion-callout,
        .completion-summary-grid {
            border-color: CanvasText;
            background: Canvas;
            color: CanvasText;
        }
        .completion-callout-head {
            color: Highlight;
        }
    }
</style>
