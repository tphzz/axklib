<script lang="ts">
    import type { DeviceCandidate } from '../../lib/httpDevices';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import {
        partitionDeviceCandidates,
        type ClassifiedDeviceCandidate,
        type DevicePickerMode,
    } from './devicePresentation';

    interface DeviceSelectOption {
        value: string;
        label: string;
        title?: string;
        classified?: ClassifiedDeviceCandidate;
    }

    let {
        id,
        candidates,
        value,
        mode = 'open',
        disabled = false,
        refreshDisabled = false,
        showInspect = false,
        inspectDisabled = false,
        inspecting = false,
        placeholder = 'Select a device',
        onchange,
        onrefresh,
        oninspect,
    }: {
        id: string;
        candidates: DeviceCandidate[];
        value: string;
        mode?: DevicePickerMode;
        disabled?: boolean;
        refreshDisabled?: boolean;
        showInspect?: boolean;
        inspectDisabled?: boolean;
        inspecting?: boolean;
        placeholder?: string;
        onchange: (value: string) => void;
        onrefresh: () => void;
        oninspect?: () => void;
    } = $props();

    let showAll = $state(false);
    const partitioned = $derived(partitionDeviceCandidates(candidates, mode, showAll, value));
    const options = $derived<DeviceSelectOption[]>([
        { value: '', label: placeholder },
        ...partitioned.visible.map((classified) => ({
            value: classified.candidate.id,
            label: classified.triggerLabel,
            title: `${classified.triggerLabel}${classified.secondaryLine ? ` — ${classified.secondaryLine}` : ''}`,
            classified,
        })),
    ]);
</script>

<div class="device-picker">
    <div class="device-field">
        <label for={id}>Device</label>
        <div class="device-control">
            <SelectControl
                {id}
                label="Device"
                {value}
                {disabled}
                {options}
                emptyLabel="No devices available"
                {onchange}
            >
                {#snippet renderTrigger(option)}
                    {option.label}
                {/snippet}
                {#snippet renderOption(option)}
                    {#if option.classified}
                        <span class="device-option">
                            <span class="device-option-header">
                                <span class="device-option-title">{option.classified.primaryTitle}</span>
                                <span class="device-option-capacity">{option.classified.capacityText}</span>
                                {#each option.classified.badges as badge}
                                    <span class={`device-badge device-badge-${badge.tone}`}>{badge.text}</span>
                                {/each}
                            </span>
                            {#if option.classified.secondaryParts.length > 0}
                                <span class="device-option-meta">
                                    {#each option.classified.secondaryParts as part, idx (idx)}
                                        <span class="device-option-meta-item">{part}</span>
                                    {/each}
                                </span>
                            {/if}
                        </span>
                    {:else}
                        {option.label}
                    {/if}
                {/snippet}
            </SelectControl>
            <button
                class="icon-button"
                type="button"
                aria-label="Refresh devices"
                title="Refresh devices"
                disabled={disabled || refreshDisabled}
                onclick={onrefresh}><Icon name="refresh" size={14} /></button
            >
            {#if showInspect && oninspect}
                <button
                    class="secondary-button device-inspect-button"
                    type="button"
                    title="Inspect selected device read-only (reads partitions and filesystem metadata)"
                    disabled={disabled || inspectDisabled || inspecting || !value}
                    onclick={oninspect}
                >
                    <Icon name="search" size={13} />
                    {inspecting ? 'Inspecting…' : 'Inspect'}
                </button>
            {/if}
        </div>
    </div>
    {#if partitioned.hiddenCount > 0}
        <div class="device-filter-row">
            <span class="device-filter-summary">{partitioned.hiddenSummary}</span>
            <label class="device-show-all">
                <input class="dialog-checkbox" type="checkbox" bind:checked={showAll} {disabled} />
                Show all USB drives
            </label>
        </div>
    {/if}
</div>

<style>
    .device-picker {
        display: grid;
        gap: 6px;
    }
    .device-field {
        display: grid;
        grid-template-columns: 110px minmax(0, 1fr);
        align-items: center;
        gap: 8px;
        font-size: var(--dialog-label-font-size);
    }
    .device-control {
        display: flex;
        align-items: center;
        min-width: 0;
        gap: 6px;
    }
    .device-control > :global(.select-control) {
        flex: 1;
        min-width: 0;
        width: 100%;
    }
    .device-inspect-button {
        height: var(--density-control);
        padding: 0 9px;
        gap: 5px;
        flex: none;
        font-size: var(--dialog-label-font-size);
    }
    .device-filter-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 6px 12px;
        padding-left: 118px;
        font-size: var(--dialog-metadata-font-size);
    }
    .device-filter-summary {
        color: var(--color-text-muted);
    }
    .device-show-all {
        display: inline-flex;
        align-items: center;
        gap: 6px;
        color: var(--color-text);
        cursor: pointer;
    }
    .device-option {
        display: grid;
        gap: 3px;
        min-width: 0;
        padding: 3px 0;
    }
    .device-option-header {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 5px;
        min-width: 0;
    }
    .device-option-title {
        color: var(--color-text-strong);
        font-weight: 500;
    }
    .device-option-capacity {
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-option-metadata-font-size);
    }
    .device-option-meta {
        display: flex;
        flex-wrap: wrap;
        column-gap: 10px;
        row-gap: 2px;
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-option-metadata-font-size);
        line-height: 1.3;
    }
    .device-option-meta-item {
        overflow-wrap: anywhere;
    }
    .device-badge {
        display: inline-flex;
        align-items: center;
        padding: 0 5px;
        border-radius: 3px;
        font-size: 9px;
        font-weight: 600;
        line-height: 14px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        color: var(--color-text);
    }
    .device-badge-danger {
        color: var(--color-danger);
        border-color: color-mix(in srgb, var(--color-danger-border) 70%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 40%, var(--color-bg-deep));
    }
    .device-badge-warning {
        color: var(--color-warning);
        border-color: color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 14%, var(--color-bg-deep));
    }
    :global(.select-popup [role='option']:has(.device-option)) {
        border-top: 1px solid color-mix(in srgb, var(--color-border) 50%, transparent);
        border-radius: 0;
    }
    @media (max-width: 520px) {
        .device-field {
            grid-template-columns: minmax(0, 1fr);
        }
        .device-filter-row {
            padding-left: 0;
        }
    }
    @media (forced-colors: active) {
        :global(.select-popup .active) .device-option-title,
        :global(.select-popup .active) .device-option-capacity,
        :global(.select-popup .active) .device-option-meta {
            color: HighlightText;
        }
        .device-badge {
            border-color: CanvasText;
            background: Canvas;
            color: CanvasText;
            forced-color-adjust: none;
        }
    }
</style>
