<script lang="ts">
    import type { DeviceWriteImageInspection } from '../../lib/httpDeviceImaging';
    import DeviceIdentity from '../dialogs/DeviceIdentity.svelte';
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';
    import Icon from '../../lib/components/Icon.svelte';

    let {
        inspection,
        verifyReadback = $bindable(true),
        disabled = false,
    }: {
        inspection: DeviceWriteImageInspection;
        verifyReadback: boolean;
        disabled: boolean;
    } = $props();
</script>

<div class="scope-card">
    <DeviceIdentity candidate={inspection.candidate} />
    <dl class="fit-grid" aria-label="Write fit">
        <dt>Source image</dt>
        <dd>
            {inspection.sourceImage.displayName} ·
            {formatDeviceCapacity(inspection.sourceImage.sizeBytes)} ({inspection.sourceImage.summary})
        </dd>
        <dt>Write range</dt>
        <dd class="mono">
            {inspection.target.offsetBytes.toLocaleString()} to
            {(inspection.target.offsetBytes + inspection.writeBytes).toLocaleString()} bytes
            {#if inspection.unusedTailBytes > 0}
                · {formatDeviceCapacity(inspection.unusedTailBytes)} trailing bytes untouched
            {/if}
        </dd>
    </dl>
</div>

{#if inspection.mountedVolumes.length}
    <div class="callout callout-warning">
        {#each inspection.mountedVolumes as volume}
            <p>
                Mounted: {volume.device} / {volume.mountPoint} /
                {volume.filesystem || 'Filesystem not reported'}
                {volume.label}
            </p>
        {/each}
    </div>
{/if}
{#if inspection.blockedReasons.length}
    <div class="callout callout-danger" role="alert">
        {#each inspection.blockedReasons as reason}<p>{reason}</p>{/each}
    </div>
{/if}
{#if inspection.warnings.length}
    <div class="callout callout-warning">
        {#each inspection.warnings as warning}<p>{warning}</p>{/each}
    </div>
{/if}

<section class="existing-contents" aria-label="Existing target contents">
    <h3>Existing contents on target</h3>
    <div class="contents-table-wrap">
        <table>
            <thead>
                <tr><th>Structure / name</th><th>Range (bytes)</th><th>Validation</th></tr>
            </thead>
            <tbody>
                {#each inspection.contents as entry, index (index)}
                    <tr>
                        <td>{entry.type}{entry.label ? ` / ${entry.label}` : ''}</td>
                        <td class="mono">
                            {entry.offsetBytes.toLocaleString()} to
                            {(entry.offsetBytes + entry.sizeBytes).toLocaleString()}
                        </td>
                        <td>
                            {entry.validation === 'STRUCTURE_VALIDATED' ? 'Validated structure' : 'Signature only'}
                        </td>
                    </tr>
                {/each}
            </tbody>
        </table>
    </div>
    {#if !inspection.contents.length}
        <p class="muted-note">No supported signatures detected. Existing data may still be present.</p>
    {/if}
</section>

<label class="checkbox-row">
    <input
        class="dialog-checkbox"
        type="checkbox"
        disabled={disabled || inspection.blockedReasons.length > 0}
        bind:checked={verifyReadback}
    />
    Verify written bytes after writing (streaming SHA-256 readback, recommended)
</label>

<div class="callout callout-warning" role="note">
    <div class="callout-head">
        <Icon name="triangle-alert" size={14} />
        <strong>Non-journaled overwrite</strong>
    </div>
    <p>
        Writing a raw disk image is not journaled. Cancelling mid-write leaves the target partially overwritten and
        previous data cannot be restored automatically.
    </p>
</div>

<style>
    h3 {
        margin: 0;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .scope-card {
        display: grid;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
    }
    .fit-grid {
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
        min-width: 0;
        overflow-wrap: anywhere;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .existing-contents {
        display: grid;
        gap: 6px;
    }
    .contents-table-wrap {
        overflow-x: auto;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }
    table {
        width: 100%;
        border-collapse: collapse;
        table-layout: fixed;
        font-size: var(--dialog-metadata-font-size);
    }
    th {
        background: var(--color-panel);
        color: var(--color-text-muted);
        text-align: left;
        font-weight: 500;
    }
    th,
    td {
        padding: 5px 8px;
        border-bottom: 1px solid color-mix(in srgb, var(--color-border) 70%, transparent);
        vertical-align: top;
        overflow-wrap: anywhere;
    }
    tbody tr:last-child td {
        border-bottom: 0;
    }
    .checkbox-row {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        font-size: var(--dialog-body-font-size);
    }
    .callout {
        display: grid;
        gap: 5px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        font-size: var(--dialog-body-font-size);
        line-height: 1.45;
    }
    .callout-warning {
        border-color: color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, var(--color-bg-deep));
    }
    .callout-danger {
        border-color: color-mix(in srgb, var(--color-danger-border) 70%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 35%, var(--color-bg-deep));
        color: var(--color-danger-ink);
    }
    .callout-head {
        display: flex;
        align-items: center;
        gap: 6px;
        color: var(--color-warning);
    }
    .muted-note {
        color: var(--color-text-muted);
    }
    .mono {
        font-family: var(--font-mono);
    }
    p {
        margin: 0;
    }
    @media (max-width: 520px) {
        .fit-grid {
            grid-template-columns: minmax(0, 1fr);
        }
    }
</style>
