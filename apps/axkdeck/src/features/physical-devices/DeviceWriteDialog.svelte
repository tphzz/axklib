<script lang="ts">
    import type { DeviceWriteImageWorkflow } from './writeImageWorkflow.svelte';
    import { deviceTargetTabs } from './deviceTargetSelection.svelte';
    import TransferProgressPanel from './TransferProgressPanel.svelte';
    import DeviceWriteConfirmation from './DeviceWriteConfirmation.svelte';
    import DeviceWriteInspectionPanel from './DeviceWriteInspectionPanel.svelte';
    import DevicePicker from '../dialogs/DevicePicker.svelte';
    import DeviceTargetDetails from '../dialogs/DeviceTargetDetails.svelte';
    import { deviceTargetLabel } from '../dialogs/deviceTargetPresentation';
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';
    import Icon from '../../lib/components/Icon.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import TabBar from '../../lib/components/TabBar.svelte';
    import TabStrip from '../../lib/components/TabStrip.svelte';
    import { modal } from '../../lib/modal';

    let {
        workflow,
        onrecovery,
    }: {
        workflow: DeviceWriteImageWorkflow;
        onrecovery?: () => void;
    } = $props();
    const isDesktop = '__TAURI_INTERNALS__' in window;
    const selection = $derived(workflow.selection);
    const inspection = $derived(workflow.inspection);
    const isActiveWrite = $derived(['submitting', 'writing', 'verifying', 'cancelling'].includes(workflow.phase));
    const isUnconfirmedView = $derived(workflow.phase === 'unconfirmed' || workflow.phase === 'checking');
    const isCompleteView = $derived(workflow.phase === 'complete' || workflow.phase === 'opening');
    const isSetupView = $derived(['setup', 'inspecting', 'planning', 'confirming'].includes(workflow.phase));
    const footerStatus = $derived(
        !workflow.writesSupported
            ? 'Writing to physical devices is unavailable on this platform'
            : workflow.status || selection.progressStatus || (selection.busy ? 'Reading device configuration…' : ''),
    );
    let xmlInput = $state<HTMLInputElement>();

    const progressRows = $derived.by(() => {
        const rows: { label: string; value: string; mono?: boolean }[] = [];
        const insp = workflow.plan?.inspection;
        if (insp) {
            rows.push({ label: 'Source', value: insp.sourceImage.displayName });
            rows.push({
                label: 'Target',
                value: `${insp.candidate.model || 'USB storage'} · ${insp.target.label}`,
            });
            rows.push({ label: 'Journal', value: 'None (raw sector write)' });
        }
        return rows;
    });
</script>

<div class="dialog-backdrop dialog-backdrop-raised" role="presentation">
    <div
        class="dialog-shell write-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="device-write-title"
        use:modal={{ onescape: workflow.canDismiss ? () => void workflow.close() : undefined }}
    >
        <header class="dialog-header">
            <div class="header-title">
                <Icon name="upload" size={16} />
                <h2 id="device-write-title">Write image to device</h2>
            </div>
            <button
                class="icon-button"
                type="button"
                title="Close"
                aria-label="Close Write image to device"
                disabled={!workflow.canDismiss}
                onclick={() => void workflow.close()}
            >
                <Icon name="close" size={15} />
            </button>
        </header>

        <div class="write-content">
            {#if !workflow.writesSupported}
                <section class="callout callout-warning" role="note" aria-label="Device writing unavailable">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Writing to physical devices is unavailable on this platform</strong>
                    </div>
                    <p>{workflow.writesUnavailableReason}</p>
                    <p class="muted-note">
                        Reading physical media to an image file remains available through Read device to image….
                    </p>
                </section>
            {:else if isActiveWrite}
                <TransferProgressPanel
                    phaseLabel={workflow.phaseLabel}
                    completedBytes={workflow.completedBytes}
                    totalBytes={workflow.totalBytes}
                    sectorSize={workflow.plan?.inspection.target.sectorSize ?? 512}
                    startedAtMs={workflow.startedAtMs}
                    tone="copper"
                    rows={progressRows}
                />
                <div class="callout callout-warning" role="alert">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Keep the device connected — cancelling cannot restore prior data</strong>
                    </div>
                    <p>
                        This write is not journaled. Cancelling stops after the current 1 MiB chunk, leaving already
                        written sectors overwritten on the target.
                    </p>
                </div>
            {:else if isUnconfirmedView}
                <section class="callout callout-warning" role="alert">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Write status unconfirmed — do not disconnect or resubmit</strong>
                    </div>
                    <p>{workflow.error || 'Connection to the local write job was interrupted.'}</p>
                    <p>
                        Keep the physical device connected and click <strong>Check status</strong> to confirm whether the
                        write finished, stopped cleanly, or left partial sectors.
                    </p>
                </section>
                {#if workflow.operationId}
                    <dl class="summary-grid">
                        <dt>Operation</dt>
                        <dd class="mono">{workflow.operationId}</dd>
                    </dl>
                {/if}
            {:else if workflow.phase === 'cancelled_partial'}
                <section class="callout callout-danger" role="alert">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Write interrupted — target partially overwritten</strong>
                    </div>
                    <p>{workflow.error || 'The image write did not finish.'}</p>
                    <p>
                        {#if workflow.partialBytesWritten > 0}
                            Approximately {formatDeviceCapacity(workflow.partialBytesWritten)} had been written before the
                            operation stopped.{' '}
                        {/if}Because raw writes are not journaled, previous data cannot be restored automatically.
                        Rewrite a complete image or format the target before using it in a sampler.
                    </p>
                </section>
            {:else if workflow.phase === 'error'}
                <section class="callout callout-danger" role="alert">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Image write failed</strong>
                    </div>
                    <p>{workflow.error || 'Unable to complete the physical media write.'}</p>
                </section>
            {:else if isCompleteView && workflow.result && workflow.plan}
                {@const res = workflow.result}
                {@const insp = workflow.plan.inspection}
                <section
                    class={res.verificationCancelled ? 'callout callout-warning' : 'callout callout-success'}
                    aria-label="Write complete"
                >
                    <div class="callout-head">
                        <Icon name={res.verificationCancelled ? 'triangle-alert' : 'check'} size={14} />
                        <strong>Image written to physical device</strong>
                    </div>
                    <p>
                        Wrote {formatDeviceCapacity(res.bytesWritten)} ({res.bytesWritten.toLocaleString()} bytes) to
                        {insp.candidate.model || 'USB storage'} ({insp.target.label}).
                        {res.verified
                            ? ' Streaming SHA-256 readback matched the source image.'
                            : res.verificationCancelled
                              ? ' All bytes were written and flushed, but readback verification was cancelled.'
                              : ' Readback verification was skipped.'}
                    </p>
                </section>
                <dl class="summary-grid">
                    <dt>Source image</dt>
                    <dd>{insp.sourceImage.displayName}</dd>
                    <dt>Target</dt>
                    <dd>{insp.candidate.model || 'USB storage'} · {insp.target.label}</dd>
                    <dt>Verification</dt>
                    <dd>
                        {res.verified
                            ? 'Verified (SHA-256 readback matched)'
                            : res.verificationCancelled
                              ? 'Cancelled after write completed'
                              : 'Skipped'}
                    </dd>
                    {#if res.sha256}
                        <dt>SHA-256</dt>
                        <dd class="sha-row">
                            <code class="mono">{res.sha256}</code>
                            <button
                                type="button"
                                class="secondary-button compact-btn"
                                onclick={() => void workflow.copySha256()}
                            >
                                <Icon name={workflow.copiedSha ? 'check' : 'copy'} size={13} />
                                {workflow.copiedSha ? 'Copied' : 'Copy SHA-256'}
                            </button>
                        </dd>
                    {/if}
                    <dt>Operation</dt>
                    <dd class="mono">{res.operationId}</dd>
                </dl>
                {#if workflow.error}
                    <div class="callout callout-danger" role="alert"><p>{workflow.error}</p></div>
                {/if}
            {:else if isSetupView}
                {#if workflow.openDeviceActive}
                    <section class="callout callout-warning" role="alert">
                        <div class="callout-head">
                            <Icon name="triangle-alert" size={14} />
                            <strong>Eject the currently open USB device first</strong>
                        </div>
                        <p>
                            axkdeck holds an active session on a physical device. Eject it before writing an image to
                            physical media.
                        </p>
                        <div>
                            <button
                                type="button"
                                class="secondary-button"
                                disabled={workflow.busy}
                                onclick={() => void workflow.ejectOpenDevice()}
                            >
                                <Icon name="eject" size={14} /> Eject open device
                            </button>
                        </div>
                    </section>
                {/if}

                <section class="source-section" aria-label="Source image">
                    <div class="section-header">
                        <h3>Source disk image</h3>
                        {#if isDesktop}
                            <div class="dialog-segmented-control" role="group" aria-label="Source location">
                                <button
                                    type="button"
                                    aria-pressed={workflow.sourceKind === 'workspace'}
                                    disabled={workflow.busy}
                                    onclick={() => workflow.setSourceKind('workspace')}
                                >
                                    Storage location
                                </button>
                                <button
                                    type="button"
                                    aria-pressed={workflow.sourceKind === 'computer'}
                                    disabled={workflow.busy}
                                    onclick={() => workflow.setSourceKind('computer')}
                                >
                                    This computer
                                </button>
                            </div>
                        {/if}
                    </div>
                    <div class="path-well">
                        <span class="path-value mono" title={workflow.sourceDisplayPath}>
                            {#if workflow.hasSource}
                                {workflow.sourceDisplayPath}
                                {#if workflow.sourceKind === 'computer' && workflow.localSourceSizeBytes > 0}
                                    ({formatDeviceCapacity(workflow.localSourceSizeBytes)})
                                {/if}
                            {:else}
                                Choose a .hds, .hda, or .img disk image…
                            {/if}
                        </span>
                        <button
                            type="button"
                            class="secondary-button"
                            disabled={workflow.busy}
                            onclick={() => void workflow.chooseSource()}
                        >
                            <Icon name="folder-open" size={14} />
                            {workflow.hasSource ? 'Change…' : 'Choose…'}
                        </button>
                    </div>
                </section>

                <TabBar context="dialog">
                    <TabStrip
                        tabs={deviceTargetTabs.map((tab) => ({ id: tab, label: tab }))}
                        active={selection.tab}
                        label="Target device layout"
                        disabled={workflow.busy || workflow.openDeviceActive}
                        onselect={(tab) => workflow.activateTab(tab)}
                    />
                </TabBar>

                <fieldset disabled={workflow.busy || workflow.openDeviceActive}>
                    {#if selection.tab === 'SCSI2SD XML'}
                        <div class="xml-field">
                            <span>{selection.xmlName || 'No configuration XML selected'}</span>
                            <button type="button" class="secondary-button" onclick={() => xmlInput?.click()}>
                                <Icon name="folder-open" size={14} /> Browse XML
                            </button>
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
                        id="write-device"
                        mode="create"
                        candidates={selection.visibleCandidates}
                        value={selection.candidateId}
                        disabled={workflow.busy ||
                            workflow.openDeviceActive ||
                            (selection.tab === 'SCSI2SD XML' && !selection.xml)}
                        onchange={(id) => void workflow.selectCandidate(id)}
                        onrefresh={() => void selection.refresh()}
                    />
                    {#if selection.tab !== 'Device'}
                        <label class="field-row">
                            SCSI target
                            <SelectControl
                                label="SCSI target"
                                value={selection.targetId}
                                disabled={workflow.busy || workflow.openDeviceActive || !selection.connection}
                                options={[
                                    { value: '', label: 'Select a configured target' },
                                    ...(selection.connection?.targets ?? []).map((target) => ({
                                        value: target.id,
                                        label: deviceTargetLabel(target),
                                    })),
                                ]}
                                onchange={(id) => void workflow.selectTarget(id)}
                            />
                        </label>
                    {/if}
                </fieldset>

                {#if selection.target && (selection.tab !== 'Device' || !inspection)}
                    <DeviceTargetDetails target={selection.target} />
                {/if}
                {#if selection.target?.notices.length}
                    <div class="callout callout-warning">
                        {#each selection.target.notices as notice}<p>{notice}</p>{/each}
                    </div>
                {/if}

                {#if inspection}
                    <DeviceWriteInspectionPanel
                        {inspection}
                        bind:verifyReadback={workflow.verifyReadback}
                        disabled={workflow.busy}
                    />
                {/if}

                {#if workflow.error || selection.status}
                    <div class="callout callout-danger" role="alert">
                        <p>{workflow.error || selection.status}</p>
                    </div>
                {/if}
            {/if}
        </div>

        <footer class="dialog-footer">
            <span class="dialog-footer-status" role="status" title={footerStatus}>{footerStatus}</span>
            <div class="dialog-footer-actions">
                {#if !workflow.writesSupported}
                    <button type="button" class="secondary-button" onclick={() => void workflow.close()}>Close</button>
                {:else if isActiveWrite}
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={workflow.phase === 'submitting' || workflow.phase === 'cancelling'}
                        onclick={() => void workflow.cancelWrite()}
                    >
                        {workflow.phase === 'cancelling' ? 'Stopping…' : 'Cancel write'}
                    </button>
                {:else if isUnconfirmedView}
                    {#if onrecovery}
                        <button
                            type="button"
                            class="secondary-button"
                            disabled={workflow.phase === 'checking'}
                            onclick={onrecovery}
                        >
                            Device operation status…
                        </button>
                    {/if}
                    <button
                        type="button"
                        class="primary-button"
                        disabled={workflow.phase === 'checking'}
                        onclick={() => void workflow.checkStatus()}
                    >
                        <Icon name="refresh" size={14} /> Check status
                    </button>
                {:else if workflow.phase === 'cancelled_partial' || workflow.phase === 'error'}
                    <button type="button" class="secondary-button" onclick={() => void workflow.close()}>Close</button>
                    <button type="button" class="primary-button" onclick={() => void workflow.writeAgain()}>
                        Write again…
                    </button>
                {:else if isCompleteView}
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={workflow.phase === 'opening'}
                        onclick={() => void workflow.close()}
                    >
                        Done
                    </button>
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={workflow.phase === 'opening'}
                        onclick={() => void workflow.openWrittenDevice('read-only')}
                    >
                        Open Read-Only
                    </button>
                    <button
                        type="button"
                        class="primary-button"
                        disabled={workflow.phase === 'opening' ||
                            workflow.plan?.inspection.sourceImage.formatKind === 'RAW_NON_SFS'}
                        title={workflow.plan?.inspection.sourceImage.formatKind === 'RAW_NON_SFS'
                            ? 'Read & Write requires a Yamaha SFS filesystem'
                            : undefined}
                        onclick={() => void workflow.openWrittenDevice('read-write')}
                    >
                        Open Read &amp; Write
                    </button>
                {:else}
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={!workflow.canDismiss}
                        onclick={() => void workflow.close()}
                    >
                        Cancel
                    </button>
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={!workflow.canInspect}
                        onclick={() => void workflow.inspect()}
                    >
                        <Icon name="refresh" size={14} /> Inspect again
                    </button>
                    <button
                        type="button"
                        class="primary-button"
                        disabled={!workflow.canProceedToReview}
                        onclick={() => void workflow.proceedToReview()}
                    >
                        Proceed to review
                    </button>
                {/if}
            </div>
        </footer>
    </div>
</div>
<DeviceWriteConfirmation {workflow} />

<style>
    .write-dialog {
        width: min(740px, calc(100vw - 24px));
        max-height: calc(100dvh - 24px);
    }
    .header-title {
        display: flex;
        align-items: center;
        gap: 8px;
    }
    .write-content {
        padding: 12px 14px;
        display: flex;
        flex-direction: column;
        gap: 10px;
        overflow-y: auto;
        min-height: 0;
    }
    .section-header {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
    }
    h3 {
        margin: 0;
        font-size: var(--dialog-body-font-size);
        color: var(--color-text-strong);
    }
    .source-section {
        display: grid;
        gap: 6px;
    }
    .path-well {
        display: flex;
        align-items: center;
        gap: 8px;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }
    .path-value {
        flex: 1;
        min-width: 0;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text);
        overflow-wrap: anywhere;
    }
    fieldset {
        min-width: 0;
        margin: 0;
        padding: 0;
        border: 0;
        display: grid;
        gap: 10px;
    }
    .field-row {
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
        flex: 1;
        min-width: 0;
        overflow-wrap: anywhere;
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
    .callout-success {
        border-color: color-mix(in srgb, var(--color-success) 50%, transparent);
        background: color-mix(in srgb, var(--color-success) 10%, var(--color-bg-deep));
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
    }
    .callout-success .callout-head {
        color: var(--color-success);
    }
    .callout-warning .callout-head {
        color: var(--color-warning);
    }
    .callout-danger .callout-head {
        color: var(--color-danger);
    }
    .summary-grid {
        margin: 0;
        padding: 10px 12px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        display: grid;
        grid-template-columns: 96px minmax(0, 1fr);
        gap: 6px 10px;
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
    .sha-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 8px;
    }
    .compact-btn {
        height: 24px;
        padding: 0 8px;
        font-size: 10px;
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
        .field-row {
            grid-template-columns: minmax(0, 1fr);
        }
    }
</style>
