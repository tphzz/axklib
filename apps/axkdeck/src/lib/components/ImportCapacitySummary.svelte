<script lang="ts">
    import type { ImportCapacityReview } from '../../features/import/importCapacityReview.svelte';
    import { formatStoredSize } from '../formatBytes';
    import type { CapacityAdmission } from '../importCapacity';
    import Icon from './Icon.svelte';

    let {
        review,
        admission = null,
        compact = false,
    }: {
        review: ImportCapacityReview;
        admission?: CapacityAdmission | null;
        compact?: boolean;
    } = $props();
    const current = $derived(admission?.target === review.target ? admission : review.admission);
    const targetLabel = $derived(review.target === 'A3000' ? 'a3k' : 'a4k/a5k');
    const blocked = $derived(!review.busy && Boolean(current && !current.allowed));
    const reportLines = $derived.by(() => {
        if (!current) return [];
        const entries = current.reports
            .map((report) => {
                const profile = report.profiles.find((entry) => entry.target === review.target);
                if (!profile) return null;
                const memory =
                    profile.peakBytes !== null
                        ? `${formatStoredSize(profile.peakBytes)} peak`
                        : profile.minimumResidentBytes !== null
                          ? `at least ${formatStoredSize(profile.minimumResidentBytes)}`
                          : 'parameter memory unavailable';
                const slots =
                    profile.peakSlots === null
                        ? 'shared slots unavailable'
                        : `${profile.peakSlots} / ${profile.sharedObjectSlotLimit} shared slots`;
                const reasons = profile.reasons.length
                    ? `. ${profile.reasons.map((reason) => reason.message).join(' ')}`
                    : '';
                return {
                    fits: profile.status === 'FITS',
                    text: `${report.volumeName}: ${profile.status === 'FITS' ? 'Fits' : 'Does not fit'} · ${memory} / ${formatStoredSize(profile.parameterByteLimit)} · ${slots}${reasons}`,
                };
            })
            .filter((entry): entry is { fits: boolean; text: string } => entry !== null);
        return [...entries.filter((entry) => !entry.fits), ...entries.filter((entry) => entry.fits)].map(
            (entry) => entry.text,
        );
    });
    const summary = $derived(
        reportLines.join('\n') ||
            'Fresh power-on, Wipe, then full Volume Load. Parameter memory is separate from audio RAM and disk space.',
    );
    const blockedDetail = $derived(reportLines.join('\n') || `Does not fit ${targetLabel} sampler load target.`);
    const blockedHint = $derived(
        review.target === 'A3000'
            ? 'Switch Sampler load target to a4k/a5k above or reduce selected items, then review again.'
            : 'Reduce selected items or split across volumes, then review again.',
    );
</script>

{#if blocked}
    <div
        class="capacity-summary capacity-summary-blocked"
        class:compact
        role="alert"
        aria-label="Sampler load capacity"
    >
        <div class="capacity-alert-header">
            <Icon name="triangle-alert" size={14} class="capacity-alert-icon" />
            <strong>Does not fit {targetLabel} sampler load target</strong>
        </div>
        <!-- svelte-ignore a11y_no_noninteractive_tabindex (The bounded capacity report must support keyboard scrolling.) -->
        <div class="capacity-alert-detail" tabindex="0" title={blockedDetail}>{blockedDetail}</div>
        {#if !compact}
            <p class="capacity-alert-hint">{blockedHint}</p>
        {/if}
    </div>
{:else if compact}
    <!-- svelte-ignore a11y_no_noninteractive_tabindex (The bounded capacity report must support keyboard scrolling.) -->
    <div
        class="capacity-summary compact"
        aria-live="polite"
        role="region"
        aria-label="Sampler load capacity"
        tabindex="0"
        title={summary}
    >
        {review.busy ? review.message : summary}
    </div>
{:else}
    <div class="capacity-summary" aria-live="polite" title={summary}>{review.busy ? review.message : summary}</div>
{/if}

<style>
    .capacity-summary {
        min-height: 16px;
        max-height: 36px;
        min-width: 0;
        overflow: auto;
        white-space: pre-line;
        overflow-wrap: anywhere;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text-muted);
    }
    .capacity-summary.compact {
        height: auto;
        max-height: 42px;
        line-height: 14px;
    }
    .capacity-summary:focus-visible,
    .capacity-alert-detail:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: 1px;
    }
    .capacity-summary.capacity-summary-blocked {
        display: grid;
        gap: 6px;
        max-height: none;
        margin: 2px 0 6px;
        padding: 9px 11px 9px 13px;
        overflow: visible;
        border: 1px solid var(--color-danger-border);
        border-left: 3px solid var(--color-danger-border);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-danger-surface) 34%, var(--color-bg-deep));
        color: var(--color-text-strong);
        white-space: normal;
    }
    .capacity-summary.capacity-summary-blocked.compact {
        gap: 4px;
        margin: 2px 0;
        padding: 6px 8px 6px 10px;
        line-height: 1.35;
    }
    .capacity-alert-header {
        display: flex;
        align-items: center;
        gap: 6px;
        min-width: 0;
        color: var(--color-danger);
    }
    .capacity-alert-header :global(.capacity-alert-icon) {
        flex-shrink: 0;
    }
    .capacity-alert-header strong {
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        line-height: 1.3;
    }
    .capacity-summary-blocked.compact .capacity-alert-header strong {
        font-size: var(--dialog-body-font-size);
    }
    .capacity-alert-detail {
        max-height: 84px;
        overflow-y: auto;
        border-radius: 3px;
        color: var(--color-text-strong);
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
        white-space: pre-line;
        overflow-wrap: anywhere;
    }
    .capacity-summary-blocked.compact .capacity-alert-detail {
        max-height: 56px;
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.35;
    }
    .capacity-alert-hint {
        margin: 0;
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
    }
    @media (forced-colors: active) {
        .capacity-summary.capacity-summary-blocked {
            border: 2px solid Highlight;
            background: Canvas;
            color: CanvasText;
        }
        .capacity-alert-header,
        .capacity-alert-header :global(svg),
        .capacity-alert-detail,
        .capacity-alert-hint {
            color: CanvasText;
        }
        .capacity-summary:focus-visible,
        .capacity-alert-detail:focus-visible {
            outline: 2px solid Highlight;
        }
    }
</style>
