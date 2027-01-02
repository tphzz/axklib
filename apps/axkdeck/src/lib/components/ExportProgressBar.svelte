<script lang="ts">
    interface Props {
        phaseLabel: string;
        percent: number | null;
        detailLabel?: string;
        ariaLabel?: string;
        announcePhase?: boolean;
    }

    let { phaseLabel, percent, detailLabel = '', ariaLabel, announcePhase = true }: Props = $props();

    const clampedPercent = $derived(
        percent === null || !Number.isFinite(percent) ? null : Math.max(0, Math.min(100, Math.round(percent))),
    );
    const accessibleLabel = $derived(
        ariaLabel ?? (clampedPercent === null ? phaseLabel : `${phaseLabel}: ${clampedPercent}%`),
    );
</script>

<div class="export-progress-block">
    <div class="export-progress-head">
        <strong role={announcePhase ? 'status' : undefined}>{phaseLabel}</strong>
        {#if clampedPercent !== null}
            <span class="export-progress-percent">{clampedPercent}%</span>
        {/if}
    </div>
    {#if clampedPercent !== null}
        <progress class="export-progress-bar" value={clampedPercent} max={100} aria-label={accessibleLabel}></progress>
    {:else}
        <progress class="export-progress-bar is-indeterminate" aria-label={accessibleLabel}></progress>
    {/if}
    {#if detailLabel && detailLabel !== phaseLabel}
        <div class="export-detail-well" title={detailLabel}>
            <span>{detailLabel}</span>
        </div>
    {/if}
</div>

<style>
    .export-progress-block {
        display: grid;
        gap: 8px;
    }
    .export-progress-head {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
    }
    .export-progress-head strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        min-width: 0;
        overflow-wrap: anywhere;
    }
    .export-progress-percent {
        flex: none;
        color: var(--color-accent);
        font-family: var(--font-mono);
        font-size: var(--dialog-control-font-size);
        font-variant-numeric: tabular-nums;
    }
    .export-progress-bar {
        width: 100%;
        height: 8px;
        appearance: none;
        border: 1px solid var(--color-control-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
        overflow: hidden;
    }
    .export-progress-bar::-webkit-progress-bar {
        background: var(--color-bg-deep);
    }
    .export-progress-bar::-webkit-progress-value {
        background: var(--color-accent);
        border-radius: 3px;
    }
    .export-progress-bar::-moz-progress-bar {
        background: var(--color-accent);
        border-radius: 3px;
    }
    .export-progress-bar.is-indeterminate {
        background: linear-gradient(
            90deg,
            var(--color-bg-deep) 0%,
            color-mix(in srgb, var(--color-accent) 75%, var(--color-bg-deep)) 50%,
            var(--color-bg-deep) 100%
        );
        background-size: 200% 100%;
        animation: export-indeterminate 1.4s ease-in-out infinite;
    }
    @keyframes export-indeterminate {
        0% {
            background-position: 100% 0;
        }
        100% {
            background-position: -100% 0;
        }
    }
    @media (prefers-reduced-motion: reduce) {
        .export-progress-bar.is-indeterminate {
            animation: none;
            background-position: 50% 0;
        }
    }
    .export-detail-well {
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
    @media (forced-colors: active) {
        .export-progress-bar {
            forced-color-adjust: none;
            border: 2px solid Highlight;
            background: Canvas;
        }
        .export-progress-bar::-webkit-progress-bar {
            background: Canvas;
        }
        .export-progress-bar::-webkit-progress-value {
            background: Highlight;
        }
        .export-progress-bar::-moz-progress-bar {
            background: Highlight;
        }
        .export-progress-bar.is-indeterminate {
            background: linear-gradient(90deg, Canvas 0%, Highlight 50%, Canvas 100%);
            background-size: 200% 100%;
        }
    }
</style>
