<script lang="ts">
    import type { DeviceInspection } from '../../lib/httpDeviceFormatting';
    import DeviceIdentity from '../dialogs/DeviceIdentity.svelte';
    let { inspection, partitions }: { inspection: DeviceInspection; partitions: number | null } = $props();
</script>

<div class="scope-card">
    <DeviceIdentity candidate={inspection.candidate} />
    <dl class="scope" aria-label="Formatting scope">
        <dt>Target</dt>
        <dd>{inspection.target.label}</dd>
        <dt>Target range (bytes)</dt>
        <dd>
            {inspection.target.offsetBytes.toLocaleString()} to {(
                inspection.target.offsetBytes + inspection.target.sizeBytes
            ).toLocaleString()} (end exclusive)
        </dd>
        <dt>New filesystem</dt>
        <dd>
            {#if partitions !== null}
                Yamaha SFS / {partitions}
                {partitions === 1 ? 'partition' : 'partitions'} / {inspection.formattedSizeBytes.toLocaleString()} bytes
            {:else}
                Formatting blocked
            {/if}
        </dd>
        {#if partitions !== null}
            <dt>Unused target suffix</dt>
            <dd>{inspection.unusedSuffixBytes.toLocaleString()} bytes</dd>
        {/if}
    </dl>
</div>
<p class="dialog-warning">
    All existing data on this target will be lost. This is a quick format, not a secure erase. Bytes outside the new
    filesystem are not a preserved or usable old filesystem.
</p>
<p class="reader-note">
    USB descriptors may identify the reader or bridge, not the inserted card. Verify the physical device and card.
</p>

<style>
    .scope-card {
        display: grid;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
    }
    .scope {
        display: grid;
        grid-template-columns: 130px minmax(0, 1fr);
        gap: 4px 8px;
        margin: 0;
        padding-top: 8px;
        border-top: 1px solid color-mix(in srgb, var(--color-border) 65%, transparent);
    }
    dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    dd {
        margin: 0;
        overflow-wrap: anywhere;
        font-size: var(--dialog-body-font-size);
    }
    p {
        margin: 0;
        font-size: var(--dialog-body-font-size);
    }
    .reader-note {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }
    @media (max-width: 450px) {
        .scope {
            grid-template-columns: 106px minmax(0, 1fr);
        }
    }
</style>
