<script lang="ts">
    import { onDestroy } from 'svelte';
    import Icon from './Icon.svelte';
    import type { PackageBatchCalloutVariant } from './packageBatchDialogState';

    interface Props {
        variant: PackageBatchCalloutVariant;
        message: string;
        canCheck?: boolean;
    }

    let { variant, message, canCheck = false }: Props = $props();

    const uid = $props.id();
    const headingId = `${uid}-heading`;
    const clipboardAvailable = typeof navigator !== 'undefined' && typeof navigator.clipboard?.writeText === 'function';

    let copied = $state(false);
    let copyAnnouncement = $state('');
    let copyTimer: ReturnType<typeof setTimeout> | undefined;
    let copyGeneration = 0;

    function resetCopyState(): void {
        ++copyGeneration;
        clearTimeout(copyTimer);
        copyTimer = undefined;
        copied = false;
        copyAnnouncement = '';
    }

    const tone = $derived<'danger' | 'warning'>(
        variant === 'choosing' || variant === 'review' || variant === 'apply' ? 'danger' : 'warning',
    );
    const heading = $derived.by(() => {
        switch (variant) {
            case 'choosing':
                return 'Could not load packages';
            case 'review':
                return 'Import review failed';
            case 'apply':
                return 'Import failed';
            case 'unconfirmed':
                return 'Import outcome unconfirmed';
            case 'checking':
                return 'Checking import status';
            case 'refresh-failed':
                return 'Import saved — refresh failed';
            case 'refreshing':
                return 'Import saved — refreshing workspace';
        }
    });
    const hint = $derived.by(() => {
        switch (variant) {
            case 'choosing':
                return 'No changes were written to the open image. Choose valid package files and try again.';
            case 'review':
                return 'No changes were written to the open image. Adjust the selected items or destination, then choose Review to proceed.';
            case 'apply':
                return 'Original image was left unchanged. Free disk space or reduce the selected items, then choose Review to proceed.';
            case 'unconfirmed':
                return canCheck
                    ? 'Do not repeat the import until status is confirmed. Choose Check status below.'
                    : 'Do not repeat the import until you verify whether the image was updated.';
            case 'checking':
                return 'Do not repeat the import while checking whether the previous import finished.';
            case 'refresh-failed':
                return 'Your changes were written to the image. Choose Refresh to reload the workspace, or Close.';
            case 'refreshing':
                return 'Your changes were written to the image. Reloading workspace contents…';
        }
    });

    async function copyDetails(): Promise<void> {
        if (!clipboardAvailable) return;
        const generation = ++copyGeneration;
        clearTimeout(copyTimer);
        copyTimer = undefined;
        try {
            await navigator.clipboard.writeText(`${heading}\n${message}`);
            if (generation !== copyGeneration) return;
            copied = true;
            copyAnnouncement = 'Error details copied to clipboard';
            copyTimer = setTimeout(() => {
                if (generation !== copyGeneration) return;
                copied = false;
                copyAnnouncement = '';
                copyTimer = undefined;
            }, 1800);
        } catch {
            if (generation !== copyGeneration) return;
            copied = false;
            copyAnnouncement = 'Could not copy error details';
        }
    }

    $effect(() => {
        void variant;
        void message;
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

<section class="batch-error-card" class:is-warning={tone === 'warning'} role="alert" aria-labelledby={headingId}>
    <div class="batch-error-header">
        <div class="batch-error-title-group">
            <Icon name="triangle-alert" size={14} class="batch-error-icon" />
            <strong id={headingId}>{heading}</strong>
        </div>
        {#if clipboardAvailable}
            <button
                class="batch-copy-button"
                type="button"
                aria-label="Copy details"
                onclick={() => void copyDetails()}
            >
                <Icon name={copied ? 'check' : 'copy'} size={12} />
                <span>{copied ? 'Copied' : 'Copy details'}</span>
            </button>
        {/if}
    </div>
    <!-- svelte-ignore a11y_no_noninteractive_tabindex (Bounded scrollable error message must be keyboard scrollable.) -->
    <div class="batch-error-message" tabindex="0">
        <p>{message}</p>
    </div>
    <p class="batch-error-hint">{hint}</p>
</section>
<span class="sr-only" aria-live="polite">{copyAnnouncement}</span>

<style>
    .batch-error-card {
        flex: none;
        display: grid;
        gap: 6px;
        padding: 9px 11px 9px 13px;
        border: 1px solid var(--color-danger-border);
        border-left: 3px solid var(--color-danger-border);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-danger-surface) 34%, var(--color-bg-deep));
    }

    .batch-error-card.is-warning {
        border-color: color-mix(in srgb, var(--color-warning) 68%, transparent);
        border-left-color: var(--color-warning);
        background: color-mix(in srgb, var(--color-warning) 14%, var(--color-bg-deep));
    }

    .batch-error-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
    }

    .batch-error-title-group {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
        color: var(--color-danger);
    }

    .batch-error-card.is-warning .batch-error-title-group {
        color: var(--color-warning);
    }

    .batch-error-title-group :global(.batch-error-icon) {
        flex-shrink: 0;
    }

    .batch-error-title-group strong {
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

    .batch-copy-button:focus-visible,
    .batch-error-message:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: 1px;
    }

    .batch-error-message {
        max-height: 96px;
        overflow-y: auto;
        border-radius: 3px;
    }

    .batch-error-message p {
        margin: 0;
        color: var(--color-text-strong);
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
        overflow-wrap: anywhere;
        white-space: pre-wrap;
    }

    .batch-error-hint {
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
        .batch-error-card,
        .batch-error-card.is-warning {
            border: 2px solid Highlight;
            background: Canvas;
            color: CanvasText;
        }

        .batch-error-title-group,
        .batch-error-card.is-warning .batch-error-title-group,
        .batch-error-title-group :global(svg),
        .batch-error-message p,
        .batch-error-hint {
            color: CanvasText;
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

        .batch-copy-button:focus-visible,
        .batch-error-message:focus-visible {
            outline: 2px solid Highlight;
        }
    }
</style>
