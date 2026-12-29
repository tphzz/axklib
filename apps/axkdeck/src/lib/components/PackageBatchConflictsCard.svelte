<script lang="ts">
    import { onDestroy } from 'svelte';
    import type { BatchPackageItem } from '../../features/import/packageBatchTypes';
    import type { ImageSessionPackageImportPlan } from '../transport';
    import Icon from './Icon.svelte';

    type BatchPlanConflict = ImageSessionPackageImportPlan['conflicts'][number];

    interface Props {
        conflicts: readonly BatchPlanConflict[];
        conflictItems: readonly BatchPackageItem[];
    }

    let { conflicts, conflictItems }: Props = $props();

    const uid = $props.id();
    const headingId = `${uid}-heading`;
    const clipboardAvailable = typeof navigator !== 'undefined' && typeof navigator.clipboard?.writeText === 'function';

    let copied = $state(false);
    let copyAnnouncement = $state('');
    let copyTimer: ReturnType<typeof setTimeout> | undefined;
    let copyGeneration = 0;

    const heading = $derived(
        `${conflicts.length} ${conflicts.length === 1 ? 'issue prevents' : 'issues prevent'} import`,
    );

    function resetCopyState(): void {
        ++copyGeneration;
        clearTimeout(copyTimer);
        copyTimer = undefined;
        copied = false;
        copyAnnouncement = '';
    }

    function conflictSourceLabel(conflict: BatchPlanConflict): string {
        const volume = conflict.volumeName?.trim() ?? '';
        if (volume) return volume;
        if (conflict.packageIndex !== null && conflict.packageIndex >= 0) {
            const item = conflictItems[conflict.packageIndex];
            const label = item?.summary.sourceVolumeName?.trim() || item?.sourceName?.trim() || '';
            if (label) return label;
        }
        return '';
    }

    async function copyIssues(): Promise<void> {
        if (!clipboardAvailable || conflicts.length === 0) return;
        const generation = ++copyGeneration;
        clearTimeout(copyTimer);
        copyTimer = undefined;
        const lines = conflicts.map((conflict) => {
            const source = conflictSourceLabel(conflict);
            return source ? `[${source}] ${conflict.message}` : conflict.message;
        });
        try {
            await navigator.clipboard.writeText(`${heading}\n${lines.join('\n')}`);
            if (generation !== copyGeneration) return;
            copied = true;
            copyAnnouncement = 'Import issues copied to clipboard';
            copyTimer = setTimeout(() => {
                if (generation !== copyGeneration) return;
                copied = false;
                copyAnnouncement = '';
                copyTimer = undefined;
            }, 1800);
        } catch {
            if (generation !== copyGeneration) return;
            copied = false;
            copyAnnouncement = 'Could not copy import issues';
        }
    }

    $effect(() => {
        void conflicts;
        resetCopyState();
        return () => {
            ++copyGeneration;
            clearTimeout(copyTimer);
            copyTimer = undefined;
        };
    });

    onDestroy(() => {
        ++copyGeneration;
        clearTimeout(copyTimer);
        copyTimer = undefined;
    });
</script>

<section class="batch-conflicts" role="alert" aria-labelledby={headingId}>
    <div class="batch-conflicts-header">
        <div class="batch-conflicts-title-group">
            <Icon name="triangle-alert" size={14} class="batch-conflicts-icon" />
            <strong id={headingId}>{heading}</strong>
        </div>
        {#if clipboardAvailable}
            <button class="batch-copy-button" type="button" aria-label="Copy issues" onclick={() => void copyIssues()}>
                <Icon name={copied ? 'check' : 'copy'} size={12} />
                <span>{copied ? 'Copied' : 'Copy issues'}</span>
            </button>
        {/if}
    </div>
    <div class="batch-conflict-list">
        {#each conflicts as conflict, index (`${conflict.packageIndex ?? 'all'}:${conflict.code}:${conflict.nodeId}:${index}`)}
            {@const source = conflictSourceLabel(conflict)}
            <div class="batch-conflict-row">
                {#if source}
                    <span class="batch-conflict-source">{source}</span>
                {/if}
                <p>{conflict.message}</p>
            </div>
        {/each}
    </div>
    <p class="batch-conflicts-hint">Resolve or uncheck blocked items above, then choose Review to proceed.</p>
</section>
<span class="sr-only" aria-live="polite">{copyAnnouncement}</span>

<style>
    .batch-conflicts {
        display: grid;
        gap: 8px;
        padding: 9px 11px 9px 13px;
        border: 1px solid var(--color-danger-border);
        border-left: 3px solid var(--color-danger-border);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-danger-surface) 34%, var(--color-bg-deep));
    }

    .batch-conflicts-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
    }

    .batch-conflicts-title-group {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
        color: var(--color-danger);
    }

    .batch-conflicts-title-group :global(.batch-conflicts-icon) {
        flex-shrink: 0;
    }

    .batch-conflicts-title-group strong {
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        line-height: 1.3;
    }

    .batch-copy-button {
        display: inline-flex;
        align-items: center;
        justify-content: center;
        gap: 5px;
        flex: none;
        min-width: 96px;
        min-height: 22px;
        padding: 2px 8px;
        border: 1px solid var(--color-control-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        white-space: nowrap;
        cursor: pointer;
    }

    .batch-copy-button:hover {
        background: color-mix(in srgb, var(--color-accent) 12%, var(--color-bg-deep));
        border-color: var(--color-secondary-hover-border);
        color: var(--color-text-strong);
    }

    .batch-copy-button:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: 1px;
    }

    .batch-conflict-list {
        display: grid;
        gap: 6px;
    }

    .batch-conflict-row {
        display: grid;
        gap: 2px;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
    }

    .batch-conflict-source {
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.3;
        overflow-wrap: anywhere;
    }

    .batch-conflict-row p {
        margin: 0;
        color: var(--color-text-strong);
        font-size: var(--dialog-body-font-size);
        line-height: 1.4;
        overflow-wrap: anywhere;
    }

    .batch-conflicts-hint {
        margin: 0;
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
    }

    .sr-only {
        position: absolute;
        width: 1px;
        height: 1px;
        padding: 0;
        margin: -1px;
        overflow: hidden;
        clip: rect(0, 0, 0, 0);
        white-space: nowrap;
        border: 0;
    }

    @media (forced-colors: active) {
        .batch-conflicts {
            border: 2px solid Highlight;
            background: Canvas;
            color: CanvasText;
        }

        .batch-conflicts-title-group,
        .batch-conflicts-title-group :global(svg),
        .batch-conflict-source,
        .batch-conflict-row p,
        .batch-conflicts-hint {
            color: CanvasText;
        }

        .batch-conflict-row {
            border: 1px solid ButtonBorder;
            background: Canvas;
        }

        .batch-copy-button {
            border: 1px solid ButtonBorder;
            background: ButtonFace;
            color: ButtonText;
        }

        .batch-copy-button:hover {
            border-color: Highlight;
            background: ButtonFace;
            color: ButtonText;
        }

        .batch-copy-button:focus-visible {
            outline: 2px solid Highlight;
        }
    }
</style>
