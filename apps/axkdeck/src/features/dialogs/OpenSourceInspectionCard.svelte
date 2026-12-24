<script lang="ts">
    import type { DeviceContentInspection } from '../../lib/httpDevices';
    import Icon from '../../lib/components/Icon.svelte';

    let {
        inspection,
        sourceTab,
    }: {
        inspection: DeviceContentInspection;
        sourceTab: 'Device' | 'SCSI2SDv6' | 'SCSI2SD XML';
    } = $props();

    const hasWarnings = $derived(inspection.openable && inspection.warnings.length > 0);
    const visibleWarnings = $derived(
        inspection.partitions.length === 0
            ? inspection.warnings.filter((warning) => warning !== inspection.summary)
            : inspection.warnings,
    );

    function revealWhenMounted(node: HTMLElement) {
        node.scrollIntoView?.({ block: 'nearest' });
    }
</script>

<section
    class="open-source-inspection"
    class:inspection-supported={inspection.openable && !hasWarnings}
    class:inspection-warning={hasWarnings}
    class:inspection-unsupported={!inspection.openable}
    aria-label="Detected sampler contents"
    use:revealWhenMounted
>
    <div class="inspection-header">
        <Icon name={inspection.openable && !hasWarnings ? 'hard-drive' : 'triangle-alert'} size={14} />
        <strong>{inspection.detectedFormat}</strong>
        <span class="inspection-status">
            {#if !inspection.openable}
                Not openable
            {:else if hasWarnings}
                {inspection.writable ? 'Warnings detected' : 'Read-only · inconsistencies detected'}
            {:else}
                Supported sampler media
            {/if}
        </span>
    </div>
    {#if inspection.partitions.length === 0}
        <p class="inspection-summary">{inspection.summary}</p>
    {:else}
        <ul class="inspection-partitions">
            {#each inspection.partitions as partition (partition.index)}
                <li>
                    <span class="inspection-partition-name">{partition.name || `Partition ${partition.index + 1}`}</span
                    >
                    <span class="inspection-partition-volumes">
                        {#if partition.volumeCount === 0}
                            Empty
                        {:else}
                            {partition.volumeCount}
                            {partition.volumeCount === 1 ? 'volume' : 'volumes'}:
                            {partition.volumeNames.join(', ')}{partition.volumeCount > partition.volumeNames.length
                                ? ', …'
                                : ''}
                        {/if}
                    </span>
                </li>
            {/each}
        </ul>
    {/if}
    {#if visibleWarnings.length > 0}
        <div class="inspection-warnings">
            <ul class="inspection-warning-list">
                {#each visibleWarnings as warning}
                    <li>{warning}</li>
                {/each}
            </ul>
            {#if inspection.openable && !inspection.writable}
                <p class="inspection-guidance">
                    {#if sourceTab === 'Device'}
                        Open read-only to inspect or export surviving partitions before recreating or re-initializing
                        the card.
                    {:else}
                        Open read-only to inspect or export surviving partitions, or restore the original target size in
                        scsi2sd-util before writing or reformatting.
                    {/if}
                </p>
            {/if}
        </div>
    {/if}
</section>

<style>
    .open-source-inspection {
        display: grid;
        gap: 6px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        font-size: var(--dialog-body-font-size);
    }
    .open-source-inspection.inspection-supported {
        border-color: color-mix(in srgb, var(--color-success) 45%, transparent);
        background: color-mix(in srgb, var(--color-success) 8%, var(--color-bg-deep));
    }
    .open-source-inspection.inspection-supported .inspection-header {
        color: var(--color-success);
    }
    .open-source-inspection.inspection-warning {
        border-color: color-mix(in srgb, var(--color-warning) 55%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, var(--color-bg-deep));
    }
    .open-source-inspection.inspection-warning .inspection-header {
        color: var(--color-warning);
    }
    .open-source-inspection.inspection-unsupported {
        border-color: color-mix(in srgb, var(--color-danger-border) 60%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 20%, transparent);
    }
    .inspection-header {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 2px 6px;
        color: var(--color-text-strong);
    }
    .inspection-header :global(svg) {
        flex: none;
        margin-top: 1px;
    }
    .open-source-inspection.inspection-unsupported .inspection-header {
        color: var(--color-danger);
    }
    .inspection-status {
        margin-left: auto;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }
    .open-source-inspection.inspection-supported .inspection-status {
        color: var(--color-success);
    }
    .open-source-inspection.inspection-warning .inspection-status {
        color: var(--color-warning);
    }
    .open-source-inspection.inspection-unsupported .inspection-status {
        color: var(--color-danger);
    }
    .inspection-summary {
        margin: 0;
        color: var(--color-text);
        line-height: 1.4;
        overflow-wrap: anywhere;
    }
    .inspection-warnings {
        display: grid;
        gap: 6px;
        padding-top: 6px;
        border-top: 1px solid color-mix(in srgb, var(--color-border) 75%, transparent);
    }
    .inspection-warning-list {
        margin: 0;
        padding-left: 16px;
        list-style: disc;
        display: grid;
        gap: 3px;
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
        overflow-wrap: anywhere;
    }
    .inspection-guidance {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.35;
        overflow-wrap: anywhere;
    }
    @media (forced-colors: active) {
        .open-source-inspection.inspection-warning,
        .open-source-inspection.inspection-unsupported {
            border: 2px solid Highlight;
        }
    }
    .inspection-partitions {
        margin: 0;
        padding: 0;
        list-style: none;
        display: grid;
        gap: 3px;
        font-size: var(--dialog-metadata-font-size);
    }
    .inspection-partitions li {
        display: flex;
        flex-wrap: wrap;
        gap: 6px;
    }
    .inspection-partition-name {
        color: var(--color-text-strong);
        font-family: var(--font-mono);
    }
    .inspection-partition-volumes {
        color: var(--color-text-muted);
        overflow-wrap: anywhere;
    }
</style>
