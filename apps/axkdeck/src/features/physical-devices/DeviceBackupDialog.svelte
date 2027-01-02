<script lang="ts">
    import { tick } from 'svelte';
    import type { DeviceBackupWorkflow } from './backupWorkflow.svelte';
    import { deviceTargetTabs } from './deviceTargetSelection.svelte';
    import TransferProgressPanel from './TransferProgressPanel.svelte';
    import DeviceBackupScopeSection from './DeviceBackupScopeSection.svelte';
    import DevicePicker from '../dialogs/DevicePicker.svelte';
    import DeviceIdentity from '../dialogs/DeviceIdentity.svelte';
    import DeviceTargetDetails from '../dialogs/DeviceTargetDetails.svelte';
    import { deviceTargetLabel } from '../dialogs/deviceTargetPresentation';
    import { formatDeviceCapacity } from '../dialogs/devicePresentation';
    import Icon from '../../lib/components/Icon.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import TabBar from '../../lib/components/TabBar.svelte';
    import TabStrip from '../../lib/components/TabStrip.svelte';
    import { modal } from '../../lib/modal';

    let { workflow }: { workflow: DeviceBackupWorkflow } = $props();
    const isDesktop = '__TAURI_INTERNALS__' in window;
    const selection = $derived(workflow.selection);
    const inspection = $derived(workflow.inspection);
    const isActiveTransfer = $derived(workflow.phase === 'running' || workflow.phase === 'cancelling');
    const isSetupView = $derived(workflow.phase === 'setup' || workflow.phase === 'inspecting');
    const footerStatus = $derived(
        workflow.status || selection.progressStatus || (selection.busy ? 'Reading device configuration…' : ''),
    );
    let dialogEl = $state<HTMLDivElement>();
    let xmlInput = $state<HTMLInputElement>();

    $effect(() => {
        if (workflow.phase !== 'complete') return;
        void tick().then(() => {
            if (!dialogEl) return;
            const target =
                dialogEl.querySelector<HTMLElement>('[data-dialog-initial-focus]:not(:disabled)') ??
                dialogEl.querySelector<HTMLElement>('button:not(:disabled)') ??
                dialogEl;
            target.focus({ preventScroll: true });
        });
    });

    const progressRows = $derived.by(() => {
        const rows: { label: string; value: string; mono?: boolean }[] = [];
        const model = selection.connection?.candidate.model || 'USB storage';
        const target = selection.target?.label;
        rows.push({ label: 'Source', value: target ? `${model} · ${target}` : model });
        rows.push({
            label: 'Scope',
            value: workflow.scope === 'LOGICAL_SFS' ? 'Logical Yamaha SFS extent' : 'Full raw target copy',
        });
        if (workflow.destinationDisplay) {
            rows.push({ label: 'Destination', value: workflow.destinationDisplay, mono: true });
        }
        return rows;
    });
</script>

<div class="dialog-backdrop dialog-backdrop-raised" role="presentation">
    <div
        bind:this={dialogEl}
        class="dialog-shell backup-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="device-backup-title"
        use:modal={{ onescape: workflow.canDismiss ? () => void workflow.close() : undefined }}
    >
        <header class="dialog-header">
            <div class="header-title">
                <Icon name="hard-drive" size={16} />
                <h2 id="device-backup-title">Read device to image</h2>
            </div>
            <button
                class="icon-button"
                type="button"
                title="Close"
                aria-label="Close Read device to image"
                disabled={!workflow.canDismiss}
                onclick={() => void workflow.close()}
            >
                <Icon name="close" size={15} />
            </button>
        </header>

        <div class="backup-content">
            {#if isActiveTransfer}
                <TransferProgressPanel
                    phaseLabel={workflow.phaseLabel}
                    completedBytes={workflow.completedBytes}
                    totalBytes={workflow.totalBytes}
                    sectorSize={selection.target?.sectorSize ?? 512}
                    startedAtMs={workflow.startedAtMs}
                    tone="accent"
                    rows={progressRows}
                />
                <div class="callout callout-info" role="note">
                    <Icon name="info" size={14} />
                    <span>
                        Physical media is read read-only. Cancelling stops cleanly after the current 1 MiB chunk and
                        removes the temporary partial file.
                    </span>
                </div>
            {:else if workflow.phase === 'complete' && workflow.result}
                {@const res = workflow.result}
                <section class="callout callout-success" aria-label="Backup complete">
                    <div class="callout-head">
                        <Icon name="check" size={14} />
                        <strong>Backup image saved</strong>
                    </div>
                    <p>
                        Read {formatDeviceCapacity(res.bytesRead)} ({res.bytesRead.toLocaleString()} bytes) from the physical
                        target without modifying it.
                    </p>
                </section>
                <dl class="summary-grid">
                    <dt>Scope</dt>
                    <dd>{res.scope === 'LOGICAL_SFS' ? 'Logical Yamaha SFS extent' : 'Full raw target copy'}</dd>
                    <dt>Size</dt>
                    <dd class="mono">{formatDeviceCapacity(res.bytesRead)} ({res.bytesRead.toLocaleString()} bytes)</dd>
                    <dt>Destination</dt>
                    <dd class="mono">
                        {workflow.destinationDisplay ||
                            (res.destination.kind === 'LOCAL_HOST_PATH'
                                ? res.destination.path
                                : res.destination.file.relativePath)}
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
                </dl>
            {:else if workflow.phase === 'cancelled'}
                <section class="callout callout-warning" role="status">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Backup cancelled cleanly</strong>
                    </div>
                    <p>
                        Stopped after reading {formatDeviceCapacity(workflow.cancelledBytes)}. The partial temporary
                        file was removed automatically and the physical device was not modified.
                    </p>
                </section>
            {:else if workflow.phase === 'error'}
                <section class="callout callout-danger" role="alert">
                    <div class="callout-head">
                        <Icon name="triangle-alert" size={14} />
                        <strong>Backup failed</strong>
                    </div>
                    <p>{workflow.error || 'Unable to complete physical media backup.'}</p>
                    <p class="muted-note">
                        Any partial temporary output was cleaned up automatically. The physical device was not modified.
                    </p>
                </section>
            {:else if isSetupView}
                {#if selection.borrowedSession}
                    <div class="callout callout-info" role="note">
                        <Icon name="info" size={14} />
                        <span>
                            Reusing the currently open USB device session — backup runs read-only without an extra OS
                            elevation prompt.
                        </span>
                    </div>
                {/if}
                <TabBar context="dialog">
                    <TabStrip
                        tabs={deviceTargetTabs.map((tab) => ({ id: tab, label: tab }))}
                        active={selection.tab}
                        label="Device layout"
                        disabled={workflow.busy}
                        onselect={(tab) => workflow.activateTab(tab)}
                    />
                </TabBar>

                <fieldset disabled={workflow.busy}>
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
                        id="backup-device"
                        mode="open"
                        candidates={selection.visibleCandidates}
                        value={selection.candidateId}
                        disabled={workflow.busy || (selection.tab === 'SCSI2SD XML' && !selection.xml)}
                        onchange={(id) => void workflow.selectCandidate(id)}
                        onrefresh={() => void selection.refresh()}
                    />
                    {#if selection.tab !== 'Device'}
                        <label class="field-row">
                            SCSI target
                            <SelectControl
                                label="SCSI target"
                                value={selection.targetId}
                                disabled={workflow.busy || !selection.connection}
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

                {#if selection.connection}
                    <div class="identity-card">
                        <DeviceIdentity candidate={selection.connection.candidate} />
                        {#if selection.target && selection.tab !== 'Device'}
                            <div class="target-divider">
                                <DeviceTargetDetails target={selection.target} />
                            </div>
                        {/if}
                    </div>
                {/if}

                {#if inspection}
                    <DeviceBackupScopeSection {workflow} {inspection} {isDesktop} />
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
                {#if isActiveTransfer}
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={workflow.phase === 'cancelling'}
                        onclick={() => void workflow.cancel()}
                    >
                        {workflow.phase === 'cancelling' ? 'Cancelling…' : 'Cancel backup'}
                    </button>
                {:else if workflow.phase === 'complete'}
                    {#if workflow.revealToken}
                        <button type="button" class="secondary-button" onclick={() => void workflow.revealResult()}>
                            <Icon name="folder-open" size={14} /> Show in folder
                        </button>
                    {:else if workflow.workspaceDestination}
                        <button
                            type="button"
                            class="secondary-button"
                            onclick={() => void workflow.openWorkspaceResult()}
                        >
                            <Icon name="folder-open" size={14} /> Open image
                        </button>
                    {/if}
                    <button
                        type="button"
                        class="primary-button"
                        data-dialog-initial-focus=""
                        onclick={() => void workflow.close()}>Done</button
                    >
                {:else if workflow.phase === 'cancelled' || workflow.phase === 'error'}
                    <button type="button" class="secondary-button" onclick={() => void workflow.close()}>Close</button>
                    <button type="button" class="primary-button" onclick={() => void workflow.backToSetup()}>
                        Back to setup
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
                        class="primary-button"
                        disabled={!workflow.canStart}
                        onclick={() => void workflow.start()}
                    >
                        Start backup
                    </button>
                {/if}
            </div>
        </footer>
    </div>
</div>

<style>
    .backup-dialog {
        width: min(680px, calc(100vw - 24px));
        max-height: calc(100dvh - 24px);
    }
    .header-title {
        display: flex;
        align-items: center;
        gap: 8px;
    }
    .backup-content {
        padding: 12px 14px;
        display: flex;
        flex-direction: column;
        gap: 12px;
        overflow-y: auto;
        min-height: 0;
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
    .identity-card {
        display: grid;
        gap: 8px;
        padding: 8px 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
    }
    .target-divider {
        padding-top: 8px;
        border-top: 1px solid color-mix(in srgb, var(--color-border) 65%, transparent);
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
    .callout-info {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        color: var(--color-text);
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
    .muted-note {
        color: var(--color-text-muted);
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
    .mono {
        font-family: var(--font-mono);
    }
    p {
        margin: 0;
    }
    @media (max-width: 540px) {
        .field-row {
            grid-template-columns: minmax(0, 1fr);
        }
    }
</style>
