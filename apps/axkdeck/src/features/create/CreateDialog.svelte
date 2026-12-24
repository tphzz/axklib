<script lang="ts">
    import type { CreateWorkflow } from './workflow.svelte';
    import type { ImageTransport } from '../../lib/transport';
    import type { DirectoryLocation, FileLocation } from '../../lib/storageLocations';
    import SourceTabs from '../dialogs/SourceTabs.svelte';
    import DevicePicker from '../dialogs/DevicePicker.svelte';
    import DeviceTargetDetails from '../dialogs/DeviceTargetDetails.svelte';
    import { deviceTargetLabel } from '../dialogs/deviceTargetPresentation';
    import { formatDeviceDisplayName } from '../dialogs/deviceDisplayName';
    import CreateImagePanel from '../../lib/components/CreateImagePanel.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import SfsPartitionControls from '../../lib/components/SfsPartitionControls.svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import DeviceFormatScope from './DeviceFormatScope.svelte';
    import DeviceFormatConfirmation from './DeviceFormatConfirmation.svelte';
    import { modal } from '../../lib/modal';
    let {
        workflow,
        transport,
        directory,
        onbrowse,
        onsuccess,
        onrecovery,
    }: {
        workflow: CreateWorkflow;
        transport: ImageTransport;
        directory: DirectoryLocation | null;
        onbrowse: () => void;
        onsuccess: (file: FileLocation) => void;
        onrecovery: () => void;
    } = $props();
    const selection = $derived(workflow.selection);
    const platformUnavailable = $derived(
        selection.tab !== 'Image' && !selection.formattingSupported && !!selection.formattingUnavailableReason,
    );
    const inspectionBlocked = $derived(Boolean(workflow.inspection?.blockedReasons.length));
    const isCompleteView = $derived(workflow.phase === 'complete' || workflow.phase === 'opening');
    const completeDeviceName = $derived(
        workflow.inspection
            ? formatDeviceDisplayName(
                  workflow.inspection.candidate.model,
                  workflow.inspection.candidate.serial,
                  workflow.inspection.target.label,
              )
            : '',
    );
    const completePartitionCount = $derived(workflow.result?.partitionCount ?? workflow.partitionCount ?? 0);
    const completeSizeBytes = $derived(workflow.result?.sizeBytes ?? workflow.inspection?.formattedSizeBytes ?? 0);
    const footerStatus = $derived(
        platformUnavailable
            ? selection.formattingUnavailableReason.toLowerCase().includes('windows')
                ? 'Formatting physical devices is unavailable on Windows'
                : 'Formatting physical devices is unavailable on this platform'
            : workflow.status || selection.progressStatus || (workflow.busy ? 'Reading device configuration...' : ''),
    );
    let xmlInput = $state<HTMLInputElement>();
</script>

<div class="dialog-backdrop dialog-backdrop-raised" role="presentation">
    <div
        class="dialog-shell create-dialog"
        role="dialog"
        aria-modal="true"
        aria-label="Create"
        use:modal={{ onescape: () => void workflow.cancel() }}
    >
        <header class="dialog-header">
            <h2>Create</h2>
            <button
                class="icon-button"
                type="button"
                title="Close"
                aria-label="Close Create"
                disabled={workflow.locked || (workflow.busy && (!workflow.imageBusy || !workflow.imageCancellable))}
                onclick={() => void workflow.cancel()}><Icon name="close" size={15} /></button
            >
        </header>
        <SourceTabs
            id="create"
            label="Create destination"
            value={selection.tab}
            available={selection.available}
            reason={selection.reason}
            disabled={workflow.busy || workflow.locked || workflow.phase === 'complete'}
            onchange={(tab) => workflow.activate(tab)}
        />
        <div
            id="create-panel-Image"
            role="tabpanel"
            aria-labelledby="create-tab-Image"
            class="image-panel"
            hidden={selection.tab !== 'Image'}
        >
            <CreateImagePanel
                {transport}
                {directory}
                {onbrowse}
                oncancel={() => {
                    workflow.imageBusy = false;
                    void workflow.cancel();
                }}
                onsuccess={(file) => {
                    workflow.imageBusy = false;
                    workflow.visible = false;
                    onsuccess(file);
                }}
                onstatechange={({ busy, cancellable, cancel }) => {
                    workflow.imageBusy = busy;
                    workflow.imageCancellable = cancellable;
                    workflow.cancelImage = cancel;
                }}
            />
        </div>
        {#if selection.tab !== 'Image'}
            <div
                id={`create-panel-${selection.tab.replaceAll(' ', '-')}`}
                role="tabpanel"
                aria-labelledby={`create-tab-${selection.tab.replaceAll(' ', '-')}`}
                class="device-panel"
            >
                <div class="device-content">
                    {#if platformUnavailable}
                        <section class="platform-unavailable" role="note" aria-label="Device formatting unavailable">
                            <div class="callout-header callout-header-warning">
                                <Icon name="triangle-alert" size={14} />
                                <strong
                                    >{selection.formattingUnavailableReason.toLowerCase().includes('windows')
                                        ? 'Physical device formatting is not available on Windows'
                                        : 'Physical device formatting is unavailable on this platform'}</strong
                                >
                            </div>
                            <p>{selection.formattingUnavailableReason}</p>
                            <p class="callout-guidance">
                                You can create a Yamaha SFS disk image on the Image tab, or open and edit an
                                already-formatted card via Open → Device.
                            </p>
                        </section>
                    {/if}
                    {#if isCompleteView && workflow.inspection}
                        <section class="format-complete-banner" aria-label="Format complete">
                            <div class="callout-header callout-header-success">
                                <Icon name="check" size={14} />
                                <strong>Yamaha SFS format complete</strong>
                            </div>
                            <p>
                                {completePartitionCount}
                                {completePartitionCount === 1 ? 'partition was' : 'partitions were'} created and verified
                                on {completeDeviceName}. Open for editing right away or open read-only to inspect.
                            </p>
                        </section>
                        <dl class="format-complete-summary">
                            <dt>Device</dt>
                            <dd>{completeDeviceName}</dd>
                            <dt>New filesystem</dt>
                            <dd>
                                Yamaha SFS · {completePartitionCount}
                                {completePartitionCount === 1 ? 'partition' : 'partitions'} ·
                                {completeSizeBytes.toLocaleString()} bytes
                            </dd>
                            {#if workflow.operationId}
                                <dt>Operation</dt>
                                <dd><code>{workflow.operationId}</code></dd>
                            {/if}
                        </dl>
                        {#if workflow.statusIsError && workflow.status}
                            <div class="notices notices-error" role="alert">
                                <p class="dialog-error">{workflow.status}</p>
                            </div>
                        {/if}
                    {:else}
                        <fieldset disabled={workflow.busy || workflow.locked || platformUnavailable}>
                            {#if selection.tab === 'SCSI2SD XML'}
                                <div class="xml-field">
                                    <span>{selection.xmlName || 'No configuration XML selected'}</span>
                                    <button type="button" class="secondary-button" onclick={() => xmlInput?.click()}
                                        ><Icon name="folder-open" size={14} /> Browse XML</button
                                    >
                                    <input
                                        bind:this={xmlInput}
                                        type="file"
                                        accept=".xml"
                                        hidden
                                        aria-label="Configuration XML"
                                        onchange={(event) => {
                                            const file = event.currentTarget.files?.[0];
                                            event.currentTarget.value = '';
                                            if (file) void selection.loadXml(file);
                                        }}
                                    />
                                </div>
                            {/if}
                            <DevicePicker
                                id="create-device"
                                mode="create"
                                candidates={selection.visibleCandidates}
                                value={selection.candidateId}
                                placeholder={platformUnavailable
                                    ? 'Formatting unavailable on this platform'
                                    : 'Select a device'}
                                disabled={workflow.busy ||
                                    workflow.locked ||
                                    platformUnavailable ||
                                    (selection.tab === 'SCSI2SD XML' && !selection.xml)}
                                onchange={(id) => void workflow.select(id)}
                                onrefresh={() => void selection.refresh()}
                            />
                            {#if selection.tab !== 'Device'}<label class="target-field"
                                    >SCSI target
                                    <SelectControl
                                        label="SCSI target"
                                        value={selection.targetId}
                                        disabled={workflow.busy ||
                                            workflow.locked ||
                                            platformUnavailable ||
                                            !selection.connection}
                                        options={[
                                            { value: '', label: 'Select a configured target' },
                                            ...(selection.connection?.targets ?? []).map((target) => ({
                                                value: target.id,
                                                label: deviceTargetLabel(target),
                                            })),
                                        ]}
                                        onchange={(id) => void workflow.selectTarget(id)}
                                    />
                                </label>{/if}
                        </fieldset>
                        {#if selection.target && (selection.tab !== 'Device' || !workflow.inspection)}<DeviceTargetDetails
                                target={selection.target}
                            />{/if}
                        {#if selection.target?.notices.length}<div class="notices notices-warning">
                                {#each selection.target.notices as notice}<p class="dialog-warning">{notice}</p>{/each}
                            </div>{/if}
                        {#if workflow.inspection}
                            <DeviceFormatScope inspection={workflow.inspection} partitions={workflow.partitionCount} />
                            {#if workflow.inspection.mountedVolumes.length}<div class="notices notices-warning">
                                    {#each workflow.inspection.mountedVolumes as volume}<p class="dialog-warning">
                                            Mounted: {volume.device} / {volume.mountPoint} / {volume.filesystem ||
                                                'Filesystem not reported'}
                                            {volume.label}
                                        </p>{/each}
                                </div>{/if}
                            {#if workflow.inspection.blockedReasons.length}<div
                                    class="notices notices-error"
                                    role="alert"
                                >
                                    {#each workflow.inspection.blockedReasons as reason}<p class="dialog-error">
                                            {reason}
                                        </p>{/each}
                                </div>{/if}
                            {#if workflow.inspection.warnings.length}<div class="notices notices-warning">
                                    {#each workflow.inspection.warnings as warning}<p class="dialog-warning">
                                            {warning}
                                        </p>{/each}
                                </div>{/if}
                            <section class="existing-contents" aria-label="Existing device contents">
                                <h3>Existing contents</h3>
                                <div class="contents-table-wrap">
                                    <table>
                                        <thead
                                            ><tr><th>Structure / name</th><th>Range (bytes)</th><th>Validation</th></tr
                                            ></thead
                                        >
                                        <tbody
                                            >{#each workflow.inspection.contents as entry, index (index)}<tr
                                                    ><td>{entry.type}{entry.label ? ` / ${entry.label}` : ''}</td><td
                                                        >{entry.offsetBytes.toLocaleString()} to {(
                                                            entry.offsetBytes + entry.sizeBytes
                                                        ).toLocaleString()}</td
                                                    ><td
                                                        >{entry.validation === 'STRUCTURE_VALIDATED'
                                                            ? 'Validated structure'
                                                            : 'Signature only'}</td
                                                    ></tr
                                                >{/each}</tbody
                                        >
                                    </table>
                                </div>
                                {#if !workflow.inspection.contents.length}<p>
                                        No supported signatures detected. Existing data may still be present.
                                    </p>{/if}
                            </section>
                            <SfsPartitionControls
                                options={workflow.inspection.partitionOptions}
                                value={workflow.partitionCount}
                                disabled={workflow.busy || workflow.locked || inspectionBlocked}
                                onchange={(count) => workflow.setPartitions(count)}
                            />
                        {/if}
                        {#if workflow.operationId}<p class="operation">
                                Operation: <code>{workflow.operationId}</code>
                            </p>{/if}
                        {#if workflow.statusIsError && workflow.status}<div class="notices notices-error" role="alert">
                                <p class="dialog-error">{workflow.status}</p>
                            </div>{/if}
                        {#if selection.status}<p class="dialog-error" role="alert">{selection.status}</p>{/if}
                    {/if}
                </div>
                <footer class="dialog-footer">
                    <span
                        class="dialog-footer-status"
                        class:status-warning={platformUnavailable}
                        class:status-success={isCompleteView && !workflow.statusIsError}
                        role="status"
                        title={footerStatus}>{footerStatus}</span
                    >
                    <div class="dialog-footer-actions">
                        <button
                            type="button"
                            class="secondary-button"
                            disabled={(workflow.busy && workflow.phase !== 'running') ||
                                (workflow.locked && workflow.phase !== 'running')}
                            onclick={() => void workflow.cancel()}>{isCompleteView ? 'Done' : 'Cancel'}</button
                        >
                        {#if workflow.locked && !workflow.busy}<button
                                type="button"
                                class="primary-button"
                                onclick={() => void workflow.checkStatus()}
                                ><Icon name="refresh" size={14} /> Check status</button
                            >{/if}
                        {#if workflow.phase === 'recovery'}<button
                                type="button"
                                class="secondary-button"
                                onclick={onrecovery}>Device operation status</button
                            >{/if}
                        {#if isCompleteView}
                            <button
                                type="button"
                                class="secondary-button"
                                disabled={workflow.phase === 'opening'}
                                onclick={() => void workflow.openFormatted({ writable: false })}>Open Read-Only</button
                            >
                            <button
                                type="button"
                                class="primary-button"
                                disabled={workflow.phase === 'opening'}
                                onclick={() => void workflow.openFormatted({ writable: true })}
                                >Open Read &amp; Write</button
                            >
                        {:else if !workflow.locked}<button
                                type="button"
                                class="secondary-button"
                                disabled={workflow.busy || platformUnavailable || !selection.target}
                                onclick={() => void workflow.inspect()}
                                ><Icon name="refresh" size={14} /> Inspect again</button
                            >
                            <button
                                type="button"
                                class="primary-button"
                                disabled={!workflow.canReview}
                                onclick={() => void workflow.review()}>Proceed to review</button
                            >{/if}
                    </div>
                </footer>
            </div>
        {/if}
    </div>
</div>
{#if workflow.phase === 'confirming'}<DeviceFormatConfirmation {workflow} />{/if}

<style>
    .create-dialog {
        width: min(760px, calc(100vw - 24px));
        height: min(820px, calc(100dvh - 24px));
        max-height: calc(100dvh - 24px);
    }
    .image-panel,
    .device-panel {
        display: flex;
        flex-direction: column;
        flex: 1;
        min-height: 0;
    }
    .image-panel[hidden] {
        display: none;
    }
    .device-content {
        flex: 1 1 auto;
        display: flex;
        flex-direction: column;
        min-height: 0;
        gap: 10px;
        overflow-y: auto;
        overflow-x: hidden;
        padding: 12px;
    }
    .device-content > * {
        flex: none;
    }
    fieldset {
        min-width: 0;
        margin: 0;
        padding: 0;
        border: 0;
        display: grid;
        gap: 10px;
    }
    .target-field {
        display: grid;
        grid-template-columns: 110px minmax(0, 1fr);
        gap: 8px;
        align-items: center;
        font-size: var(--dialog-label-font-size);
    }
    .xml-field {
        display: flex;
        gap: 8px;
        align-items: center;
        font-size: var(--dialog-body-font-size);
    }
    .xml-field span {
        min-width: 0;
        flex: 1;
        overflow-wrap: anywhere;
    }
    .existing-contents {
        display: grid;
        gap: 6px;
    }
    .existing-contents h3 {
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
        margin: 0;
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
    th:first-child {
        width: 42%;
    }
    th:nth-child(2) {
        width: 36%;
    }
    .notices {
        display: grid;
        gap: 5px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
    }
    .notices-error {
        border-color: color-mix(in srgb, var(--color-danger-border) 65%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 28%, transparent);
    }
    .notices-warning {
        border-color: color-mix(in srgb, var(--color-warning) 45%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, transparent);
    }
    .platform-unavailable,
    .format-complete-banner {
        display: grid;
        gap: 6px;
        padding: 10px 12px;
        border-radius: 6px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        line-height: 1.45;
    }
    .platform-unavailable {
        border-color: color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, var(--color-bg-deep));
    }
    .format-complete-banner {
        border-color: color-mix(in srgb, var(--color-success) 50%, transparent);
        background: color-mix(in srgb, var(--color-success) 10%, var(--color-bg-deep));
    }
    .callout-header {
        display: flex;
        align-items: center;
        gap: 7px;
        font-size: var(--dialog-body-font-size);
    }
    .callout-header :global(svg) {
        flex: none;
    }
    .callout-header-warning {
        color: var(--color-warning);
    }
    .callout-header-success {
        color: var(--color-success);
    }
    .callout-guidance {
        color: var(--color-text-muted);
    }
    .format-complete-summary {
        display: grid;
        grid-template-columns: 118px minmax(0, 1fr);
        gap: 6px 10px;
        margin: 0;
        padding: 10px 12px;
        border-radius: 6px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
        font-size: var(--dialog-body-font-size);
    }
    .format-complete-summary dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .format-complete-summary dd {
        margin: 0;
        color: var(--color-text-strong);
        overflow-wrap: anywhere;
    }
    .status-warning {
        color: var(--color-warning);
    }
    .status-success {
        color: var(--color-success);
    }
    p {
        margin: 0;
        font-size: var(--dialog-body-font-size);
        overflow-wrap: anywhere;
    }
    .operation {
        font-size: var(--dialog-metadata-font-size);
    }
    @media (max-width: 520px) {
        .target-field {
            grid-template-columns: minmax(0, 1fr);
        }
    }
    @media (max-width: 460px) {
        .create-dialog .dialog-footer {
            flex-direction: column;
            align-items: stretch;
            gap: 8px;
        }
        .create-dialog .dialog-footer-status:empty {
            display: none;
        }
        .create-dialog .dialog-footer-actions {
            justify-content: flex-end;
            gap: 5px;
        }
        .create-dialog .dialog-footer-actions button {
            padding: 0 9px;
        }
    }
</style>
