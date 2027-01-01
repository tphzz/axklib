<script lang="ts">
    import { untrack } from 'svelte';
    import type { ASeriesGeneration } from '../aSeriesPreferences.svelte';
    import { formatStoredSize } from '../formatBytes';
    import type { CapacityAdmission } from '../importCapacity';
    import type { SampleBankAssignmentOption } from '../types';
    import type { SampleBankCapacityStatus } from '../../features/mutation/sampleBankAssignmentWorkflow.svelte';

    interface Props {
        volumeName: string;
        mode: 'existing' | 'new';
        selected: SampleBankAssignmentOption | undefined;
        disabled: boolean;
        capacityTarget: ASeriesGeneration;
        capacityStatus: SampleBankCapacityStatus;
        capacityAdmission: CapacityAdmission | null;
        capacityError: string;
        capacityMatches: boolean;
        capacityErrorMatches: boolean;
        capacityChecking: boolean;
        capacityRejected: boolean;
        onselecttarget: (target: ASeriesGeneration) => void;
        onretry: () => void;
    }

    let {
        volumeName,
        mode,
        selected,
        disabled,
        capacityTarget,
        capacityStatus,
        capacityAdmission,
        capacityError,
        capacityMatches,
        capacityErrorMatches,
        capacityChecking,
        capacityRejected,
        onselecttarget,
        onretry,
    }: Props = $props();

    let targetSwitcherOpen = $state(false);
    let retryingCapacity = $state(false);
    let pendingCapacityFocus = $state<'target' | 'retry' | null>(null);
    let a3kTargetButton = $state<HTMLButtonElement>();
    let a4kTargetButton = $state<HTMLButtonElement>();
    let changeTargetButton = $state<HTMLButtonElement>();
    let retryButton = $state<HTMLButtonElement>();

    const targetLabel = $derived(capacityTarget === 'A3000' ? 'a3k' : 'a4k/a5k');
    const existingSelectionEligible = $derived(
        mode === 'new' || (selected !== undefined && selected.movedSampleCount > 0 && selected.finalMemberCount <= 127),
    );
    const showTargetSwitcher = $derived(targetSwitcherOpen || capacityRejected);
    const showRetryButton = $derived(capacityErrorMatches || (retryingCapacity && capacityStatus === 'checking'));

    const capacitySummary = $derived.by(() => {
        if (!existingSelectionEligible && mode === 'existing') {
            if (!selected) return `Select a Sample Bank to check ${targetLabel} load capacity.`;
            if (selected.movedSampleCount === 0) return `All selected Samples are already in ${selected.name}.`;
            if (selected.finalMemberCount > 127) return 'Target exceeds the 127-Sample bank limit.';
        }
        if (capacityChecking) return `Checking ${targetLabel} load capacity…`;
        if (capacityErrorMatches) return capacityError || 'Sampler load capacity check failed.';
        if (capacityMatches && capacityAdmission) {
            const lines = capacityAdmission.reports
                .map((report) => {
                    const profile = report.profiles.find((entry) => entry.target === capacityAdmission.target);
                    if (!profile) return '';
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
                    return `${report.volumeName}: ${profile.status === 'FITS' ? 'Fits' : 'Does not fit'} · ${memory} / ${formatStoredSize(profile.parameterByteLimit)} · ${slots}${reasons}`;
                })
                .filter(Boolean)
                .join('\n');
            if (lines) return lines;
            return capacityAdmission.allowed
                ? `${volumeName}: Fits ${targetLabel} load target`
                : `${volumeName}: Does not fit ${targetLabel} load target`;
        }
        return `Load target: ${targetLabel}.`;
    });

    function activeTargetButton(): HTMLButtonElement | undefined {
        return capacityTarget === 'A3000' ? a3kTargetButton : a4kTargetButton;
    }

    $effect(() => {
        const status = capacityStatus;
        const target = capacityTarget;
        void target;
        if (status === 'checking') return;
        untrack(() => {
            retryingCapacity = false;
            const restore = pendingCapacityFocus;
            if (!restore) return;
            pendingCapacityFocus = null;
            queueMicrotask(() => {
                if (document.activeElement && document.activeElement !== document.body) return;
                if (restore === 'retry') {
                    if (capacityErrorMatches) retryButton?.focus();
                    else if (showTargetSwitcher) activeTargetButton()?.focus();
                    else if (capacityMatches) changeTargetButton?.focus();
                } else {
                    activeTargetButton()?.focus();
                }
            });
        });
    });

    function openTargetSwitcher(): void {
        if (disabled) return;
        targetSwitcherOpen = true;
        queueMicrotask(() => activeTargetButton()?.focus());
    }

    function selectTarget(next: ASeriesGeneration): void {
        if (disabled || capacityStatus === 'checking' || next === capacityTarget) return;
        targetSwitcherOpen = true;
        pendingCapacityFocus = 'target';
        onselecttarget(next);
    }

    function retry(): void {
        if (disabled || capacityStatus === 'checking') return;
        retryingCapacity = true;
        pendingCapacityFocus = 'retry';
        onretry();
    }
</script>

<div class="sample-bank-capacity" class:sample-bank-capacity-danger={capacityRejected || capacityErrorMatches}>
    <div class="sample-bank-capacity-header">
        {#if showTargetSwitcher}
            <span>Sampler load target</span>
            <div class="sample-bank-capacity-controls">
                <div class="dialog-segmented-control" role="group" aria-label="Sampler load target">
                    <button
                        bind:this={a3kTargetButton}
                        type="button"
                        disabled={disabled || capacityStatus === 'checking'}
                        aria-pressed={capacityTarget === 'A3000'}
                        onclick={() => selectTarget('A3000')}>a3k</button
                    >
                    <button
                        bind:this={a4kTargetButton}
                        type="button"
                        disabled={disabled || capacityStatus === 'checking'}
                        aria-pressed={capacityTarget === 'A4000_A5000'}
                        onclick={() => selectTarget('A4000_A5000')}>a4k/a5k</button
                    >
                </div>
                {#if showRetryButton}
                    <button
                        bind:this={retryButton}
                        class="secondary-button capacity-inline-action"
                        type="button"
                        disabled={disabled || capacityStatus === 'checking'}
                        onclick={retry}>Retry</button
                    >
                {/if}
            </div>
        {:else}
            <span>Sampler load capacity ({targetLabel})</span>
            {#if capacityMatches}
                <button
                    bind:this={changeTargetButton}
                    class="secondary-button capacity-inline-action"
                    type="button"
                    {disabled}
                    onclick={openTargetSwitcher}>Change target</button
                >
            {:else if showRetryButton}
                <button
                    bind:this={retryButton}
                    class="secondary-button capacity-inline-action"
                    type="button"
                    disabled={disabled || capacityStatus === 'checking'}
                    onclick={retry}>Retry</button
                >
            {/if}
        {/if}
    </div>
    {#if capacityRejected || capacityErrorMatches}
        <p class="sample-bank-capacity-summary sample-bank-capacity-error" role="alert">
            {capacitySummary}
        </p>
    {:else}
        <p
            class="sample-bank-capacity-summary"
            class:sample-bank-capacity-muted={!capacityMatches}
            role="status"
            aria-live="polite"
        >
            {capacitySummary}
        </p>
    {/if}
</div>

<style>
    .sample-bank-capacity {
        display: grid;
        gap: 6px;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 4px;
        background: var(--color-bg-deep);
        min-width: 0;
    }
    .sample-bank-capacity-danger {
        border-color: var(--color-danger-border);
        background: color-mix(in srgb, var(--color-danger-surface) 28%, var(--color-panel));
    }
    .sample-bank-capacity-header {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
        min-height: 24px;
    }
    .sample-bank-capacity-header > span {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .sample-bank-capacity-controls {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 6px;
    }
    .capacity-inline-action {
        height: 22px;
        padding: 0 8px;
        border-radius: 4px;
        font-size: var(--dialog-label-font-size);
        font-weight: 500;
    }
    .sample-bank-capacity-summary {
        margin: 0;
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
        white-space: pre-line;
        overflow-wrap: anywhere;
    }
    .sample-bank-capacity-muted {
        color: var(--color-text-muted);
    }
    .sample-bank-capacity-error {
        color: var(--color-danger);
    }
    @media (forced-colors: active) {
        .sample-bank-capacity {
            border-color: CanvasText;
        }
        .sample-bank-capacity-danger {
            border-color: Highlight;
            border-width: 2px;
            padding: 7px 9px;
        }
    }
</style>
