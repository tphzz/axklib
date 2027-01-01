<script lang="ts">
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';

    interface Props {
        phaseLabel: string;
        completedBytes: number;
        totalBytes: number;
        sectorSize?: number;
        startedAtMs: number;
        tone?: 'accent' | 'copper';
        rows?: { label: string; value: string; mono?: boolean }[];
    }

    let {
        phaseLabel,
        completedBytes,
        totalBytes,
        sectorSize = 512,
        startedAtMs,
        tone = 'accent',
        rows = [],
    }: Props = $props();

    let nowMs = $state(Date.now());
    $effect(() => {
        void startedAtMs;
        void completedBytes;
        nowMs = Date.now();
        const timer = setInterval(() => {
            nowMs = Date.now();
        }, 500);
        return () => clearInterval(timer);
    });

    const percent = $derived(
        totalBytes > 0 ? Math.max(0, Math.min(100, Math.round((completedBytes * 100) / totalBytes))) : 0,
    );
    const elapsedSeconds = $derived(Math.max(0.05, (nowMs - startedAtMs) / 1000));
    const bytesPerSecond = $derived(completedBytes > 0 ? completedBytes / elapsedSeconds : 0);
    const speedLabel = $derived.by(() => {
        if (bytesPerSecond <= 0) return 'Measuring speed…';
        const mibPerSec = bytesPerSecond / (1024 * 1024);
        const speedText =
            mibPerSec >= 0.1 ? `${mibPerSec.toFixed(1)} MiB/s` : `${Math.round(bytesPerSecond / 1024)} KiB/s`;
        const remainingBytes = Math.max(0, totalBytes - completedBytes);
        if (remainingBytes === 0) return `${speedText} · Finishing…`;
        const etaSec = Math.ceil(remainingBytes / bytesPerSecond);
        if (etaSec < 60) return `${speedText} · ~${etaSec}s remaining`;
        const mins = Math.floor(etaSec / 60);
        const secs = etaSec % 60;
        return `${speedText} · ~${mins}m ${secs}s remaining`;
    });
    const transferLine = $derived.by(() => {
        const done = formatDeviceCapacity(completedBytes);
        const total = totalBytes > 0 ? formatDeviceCapacity(totalBytes) : '—';
        if (sectorSize > 0 && totalBytes > 0) {
            const doneSectors = Math.floor(completedBytes / sectorSize).toLocaleString();
            const totalSectors = Math.floor(totalBytes / sectorSize).toLocaleString();
            return `${done} / ${total} (${doneSectors} / ${totalSectors} sectors)`;
        }
        return `${done} / ${total}`;
    });
</script>

<div class="transfer-progress">
    <div class="transfer-progress-head">
        <strong>{phaseLabel}</strong>
        <span class="transfer-progress-percent" class:copper={tone === 'copper'}>{percent}%</span>
    </div>
    <progress
        class="transfer-progress-bar"
        class:copper={tone === 'copper'}
        value={percent}
        max={100}
        aria-label={`${phaseLabel}: ${percent}%`}
    ></progress>
    <dl class="transfer-telemetry">
        <dt>Transferred</dt>
        <dd class="mono strong">{transferLine}</dd>
        <dt>Speed / ETA</dt>
        <dd class="mono">{speedLabel}</dd>
        {#each rows as row (row.label)}
            <dt>{row.label}</dt>
            <dd class:mono={row.mono}>{row.value}</dd>
        {/each}
    </dl>
</div>

<style>
    .transfer-progress {
        display: flex;
        flex-direction: column;
        gap: 10px;
    }
    .transfer-progress-head {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
        font-size: var(--dialog-section-font-size);
        color: var(--color-text-strong);
    }
    .transfer-progress-percent {
        font-family: var(--font-mono);
        font-variant-numeric: tabular-nums;
        font-weight: 600;
        color: var(--color-accent);
    }
    .transfer-progress-percent.copper {
        color: var(--color-brand);
    }
    .transfer-progress-bar {
        width: 100%;
        height: 8px;
        appearance: none;
        border: 1px solid var(--color-border);
        border-radius: 999px;
        background: var(--color-bg-deep);
        overflow: hidden;
    }
    .transfer-progress-bar::-webkit-progress-bar {
        background: var(--color-bg-deep);
    }
    .transfer-progress-bar::-webkit-progress-value {
        background: var(--color-accent);
        border-radius: 999px;
    }
    .transfer-progress-bar::-moz-progress-bar {
        background: var(--color-accent);
        border-radius: 999px;
    }
    .transfer-progress-bar.copper::-webkit-progress-value {
        background: var(--color-brand);
    }
    .transfer-progress-bar.copper::-moz-progress-bar {
        background: var(--color-brand);
    }
    .transfer-telemetry {
        margin: 0;
        padding: 10px 12px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        grid-template-columns: 96px minmax(0, 1fr);
        gap: 5px 12px;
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
        color: var(--color-text);
    }
    dd.mono {
        font-family: var(--font-mono);
        font-variant-numeric: tabular-nums;
    }
    dd.strong {
        color: var(--color-text-strong);
    }
    @media (forced-colors: active) {
        .transfer-progress-bar {
            border: 1px solid CanvasText;
        }
    }
</style>
