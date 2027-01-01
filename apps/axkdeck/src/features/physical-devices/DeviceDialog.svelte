<script lang="ts">
    import type { DeviceWorkflow } from './workflow.svelte';
    import { modal } from '../../lib/modal';
    import Icon from '../../lib/components/Icon.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import DeviceIdentity from '../dialogs/DeviceIdentity.svelte';
    import DeviceAbandonConfirmation from './DeviceAbandonConfirmation.svelte';
    import { classifyDeviceCandidate, type ClassifiedDeviceCandidate } from '../dialogs/devicePresentation';
    let { workflow }: { workflow: DeviceWorkflow } = $props();
    const pending = $derived(
        workflow.operations.filter(
            (item) =>
                ['PREPARED', 'RECOVERY_REQUIRED'].includes(item.state) ||
                (item.kind === 'WRITE_IMAGE' && item.state === 'WRITING'),
        ),
    );
    interface RecoveryDeviceOption {
        value: string;
        label: string;
        title?: string;
        classified?: ClassifiedDeviceCandidate;
    }
    const deviceOptions = $derived<RecoveryDeviceOption[]>([
        { value: '', label: 'Select a device' },
        ...workflow.visibleCandidates.map((candidate) => {
            const classified = classifyDeviceCandidate(candidate, 'open');
            return {
                value: candidate.id,
                label: classified.triggerLabel,
                title: `${classified.triggerLabel}${classified.secondaryLine ? ` — ${classified.secondaryLine}` : ''}`,
                classified,
            };
        }),
    ]);
    async function loadXml(event: Event) {
        const file = (event.currentTarget as HTMLInputElement).files?.[0];
        if (!file) return;
        if (file.size > 262144) {
            workflow.status = 'Configuration XML exceeds 256 KiB.';
            return;
        }
        workflow.xml = await file.text();
    }
</script>

<div class="dialog-backdrop dialog-backdrop-top" role="presentation">
    <div
        class="dialog-shell device-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="device-dialog-title"
        use:modal={{ onescape: workflow.busy ? undefined : () => void workflow.close() }}
    >
        <header class="dialog-header">
            <div>
                <Icon name="hard-drive" size={16} />
                <h2 id="device-dialog-title">Device recovery</h2>
            </div>
            <button
                class="icon-button"
                type="button"
                title="Close"
                aria-label="Close device dialog"
                disabled={workflow.busy}
                onclick={() => void workflow.close()}><Icon name="close" size={16} /></button
            >
        </header>
        <div class="device-content">
            <label class="field"
                >Device
                <SelectControl
                    label="Device"
                    value={workflow.candidateId}
                    onchange={(value) => (workflow.candidateId = value)}
                    options={deviceOptions}
                    disabled={workflow.busy || !!workflow.connection}
                >
                    {#snippet renderTrigger(option)}
                        {option.label}
                    {/snippet}
                    {#snippet renderOption(option)}
                        {#if option.classified}
                            <span class="recovery-device-option">
                                <span class="recovery-device-title"
                                    >{option.classified.primaryTitle} · {option.classified.capacityText}</span
                                >
                                {#if option.classified.secondaryLine}
                                    <span class="recovery-device-meta">{option.classified.secondaryLine}</span>
                                {/if}
                            </span>
                        {:else}
                            {option.label}
                        {/if}
                    {/snippet}
                </SelectControl>
            </label>
            <label class="field"
                >Layout
                <SelectControl
                    label="Layout"
                    value={workflow.layout}
                    onchange={(value) => (workflow.layout = value)}
                    options={[
                        { value: 'RAW', label: 'Single sampler disk' },
                        { value: 'SCSI2SD_V6', label: 'SCSI2SD V6 card configuration' },
                        { value: 'SCSI2SD_XML', label: 'SCSI2SD XML configuration' },
                    ] as const}
                    disabled={workflow.busy || !!workflow.connection}
                />
            </label>
            {#if workflow.layout === 'SCSI2SD_XML'}
                <label class="field"
                    >Configuration XML <input
                        type="file"
                        accept=".xml"
                        disabled={workflow.busy || !!workflow.connection}
                        onchange={(event) => void loadXml(event)}
                    /></label
                >
            {/if}
            <div class="connection-actions">
                <button
                    class="secondary-button"
                    type="button"
                    disabled={workflow.busy || !!workflow.connection}
                    onclick={() => void workflow.refresh()}><Icon name="refresh" size={14} /> Refresh</button
                >
                <button
                    class="secondary-button"
                    type="button"
                    disabled={workflow.busy ||
                        !workflow.visibleCandidates.some((candidate) => candidate.id === workflow.candidateId) ||
                        !!workflow.connection ||
                        (workflow.layout === 'SCSI2SD_XML' && !workflow.xml)}
                    onclick={() => void workflow.connect()}
                    ><Icon name="hard-drive" size={14} /> Connect read-only</button
                >
            </div>
            {#if workflow.connection}
                <DeviceIdentity candidate={workflow.connection.candidate} />
                <label class="field"
                    >Target
                    <SelectControl
                        label="Target"
                        value={workflow.targetId}
                        onchange={(value) => workflow.selectTarget(value)}
                        disabled={workflow.busy}
                        options={[
                            { value: '', label: 'Select a target' },
                            ...workflow.connection.targets.map((target) => ({
                                value: target.id,
                                label: `${target.label} / ${target.sizeBytes} bytes / ${target.sectorSize} B${target.readOnly ? ' / read-only' : ''}`,
                            })),
                        ]}
                    />
                </label>
                {#each workflow.target?.notices ?? [] as notice}<p class="dialog-warning">{notice}</p>{/each}
                {#if workflow.connection.invalidated}<p class="dialog-error">
                        This connection is invalidated. Close and select the device again.
                    </p>{/if}
            {/if}
            <p>
                Keep the device connected. A backup is recommended. Recovery journals cannot guarantee restoration after
                hardware failure or power loss.
            </p>
            <label class="acknowledgement"
                ><input
                    class="dialog-checkbox"
                    type="checkbox"
                    bind:checked={workflow.acknowledged}
                    disabled={workflow.busy}
                /> No sampler or other SCSI host is accessing this carrier.</label
            >
            {#if workflow.mode === 'recovery'}
                <p>
                    Close the active device image before connecting for recovery. Recovery accepts only the recorded
                    device and original or replacement bytes.
                </p>
                <label class="field"
                    >Interrupted operation
                    <SelectControl
                        label="Interrupted operation"
                        value={workflow.recoveryId}
                        onchange={(value) => workflow.selectOperation(value)}
                        disabled={workflow.busy}
                        options={[
                            { value: '', label: 'Select an interrupted operation' },
                            ...pending.map((operation) => ({
                                value: operation.operationId,
                                label: `${operation.targetLabel} / ${operation.serial} / ${operation.state} / ${operation.operationId}`,
                            })),
                        ]}
                    />
                </label>
                {#if workflow.tornSectorsDetected}
                    <div class="torn-sector-box" role="note">
                        <div class="torn-sector-heading">
                            <Icon name="triangle-alert" size={14} />
                            <strong>Torn sectors detected in interrupted write range</strong>
                        </div>
                        <p>
                            {#if !workflow.connection || !workflow.targetId}
                                Device identity, geometry, and unmodified guard sectors match, but patched sectors were
                                partially written before power loss. Click Connect read-only, re-select the target, and
                                confirm below to restore original journal bytes over torn patched sectors.
                            {:else}
                                Device identity, geometry, and unmodified guard sectors match, but patched sectors were
                                partially written before power loss. Confirm below to overwrite torn patched sectors
                                with the recorded original journal bytes.
                            {/if}
                        </p>
                        <label class="acknowledgement">
                            <input
                                class="dialog-checkbox"
                                type="checkbox"
                                disabled={workflow.busy || !workflow.connection || !workflow.targetId}
                                bind:checked={workflow.allowTornPatchedSectors}
                            />
                            Allow restoring original journal bytes over torn patched sectors.
                        </label>
                    </div>
                {/if}
                {#if workflow.nonRecoverableWriteOperation}
                    <p class="dialog-warning" role="note">
                        This interrupted raw image write was not journaled and cannot be recovered or rolled back. Click
                        <strong>Abandon…</strong> to clear the carrier lock, then rewrite a complete image or format the target.
                    </p>
                {/if}
                {#if workflow.formatRecovery}
                    <p class="dialog-warning">
                        Recovery will write the recorded original bytes to this device. Verify the physical device and
                        card again. No volumes will be unmounted automatically.
                    </p>
                    <label class="acknowledgement"
                        ><input
                            class="dialog-checkbox"
                            type="checkbox"
                            disabled={workflow.busy}
                            bind:checked={workflow.dataLossAcknowledged}
                        /> I have verified this device and accept the recovery write.</label
                    >
                    <label class="field"
                        >Type <code>{workflow.target?.recoveryConfirmationText || 'Select a device target'}</code>
                        <input
                            class="dialog-field-control"
                            aria-label="Device recovery confirmation"
                            disabled={workflow.busy || !workflow.target?.recoveryConfirmationText}
                            bind:value={workflow.confirmationText}
                            autocomplete="off"
                            spellcheck="false"
                            onkeydown={(event) => {
                                if (event.key === 'Enter') event.preventDefault();
                            }}
                        />
                    </label>
                {/if}
                <div class="operation-list" aria-label="Device operation status">
                    {#each workflow.operations as operation}<p>
                            <strong>{operation.state}</strong>
                            {operation.targetLabel} / {operation.serial}<br /><code>{operation.operationId}</code>
                        </p>{/each}
                    {#each workflow.uncertain as record}<p class="dialog-warning">
                            Unresolved request: {record.displayName}<br /><code>{record.operationId}</code><br
                            />{record.jobId
                                ? 'Check status again before writing.'
                                : 'No acknowledgement received. Do not repeat the write; retain this identity for review.'}
                        </p>{/each}
                    {#if !workflow.operations.length && !workflow.uncertain.length}<p>
                            No retained device operations.
                        </p>{/if}
                </div>
            {/if}
        </div>
        <footer class="dialog-footer">
            <span
                class="dialog-footer-status"
                class:status-warning={workflow.tornSectorsDetected}
                role="status"
                title={workflow.status}>{workflow.status}</span
            >
            <div class="dialog-footer-actions">
                {#if workflow.mode === 'recovery'}<button
                        class="secondary-button"
                        type="button"
                        disabled={workflow.busy}
                        onclick={() => void workflow.run('Checking status', () => workflow.checkStatus())}
                        ><Icon name="refresh" size={14} /> Check status</button
                    >{#if workflow.service.abandon}<button
                            class="secondary-button"
                            type="button"
                            disabled={!workflow.canOpenAbandon}
                            onclick={() => workflow.openAbandon()}>Abandon…</button
                        >{/if}{/if}
                <button
                    class="secondary-button"
                    type="button"
                    disabled={workflow.busy}
                    data-dialog-initial-focus
                    onclick={() => void workflow.close()}>Cancel</button
                >
                <button
                    class="danger-button"
                    type="button"
                    disabled={!workflow.canRecover}
                    onclick={() => void workflow.recover()}>Recover</button
                >
            </div>
        </footer>
    </div>
</div>
<DeviceAbandonConfirmation {workflow} />

<style>
    .device-dialog {
        width: 620px;
        max-width: calc(100vw - 32px);
        max-height: calc(100vh - 40px);
        display: flex;
        flex-direction: column;
    }
    .device-content {
        padding: 12px;
        overflow: auto;
        min-height: 0;
        font-size: var(--dialog-body-font-size);
        display: grid;
        gap: 10px;
    }
    .field {
        display: grid;
        grid-template-columns: 100px minmax(0, 1fr);
        gap: 8px;
        align-items: center;
        font-size: var(--dialog-label-font-size);
    }
    input {
        min-width: 0;
        max-width: 100%;
        font-size: 11px;
    }
    .recovery-device-option {
        display: grid;
        gap: 2px;
        min-width: 0;
        padding: 2px 0;
    }
    .recovery-device-title {
        color: var(--color-text-strong);
        font-weight: 500;
    }
    .recovery-device-meta {
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-option-metadata-font-size);
        overflow-wrap: anywhere;
    }
    @media (forced-colors: active) {
        :global(.select-popup .active) .recovery-device-title,
        :global(.select-popup .active) .recovery-device-meta {
            color: HighlightText;
        }
    }
    .connection-actions {
        display: flex;
        gap: 8px;
        justify-content: flex-end;
    }
    .acknowledgement {
        display: flex;
        align-items: flex-start;
        gap: 8px;
    }
    .operation-list {
        max-height: 180px;
        overflow: auto;
        border-top: 1px solid var(--color-border);
    }
    .torn-sector-box {
        display: grid;
        gap: 8px;
        padding: 9px 11px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 50%, transparent);
        background: color-mix(in srgb, var(--color-warning) 11%, var(--color-panel));
    }
    .torn-sector-heading {
        display: flex;
        align-items: flex-start;
        gap: 6px;
        color: var(--color-warning);
    }
    .torn-sector-heading :global(svg) {
        flex: none;
        margin-top: 1px;
    }
    .status-warning {
        color: var(--color-warning);
    }
    @media (max-width: 460px) {
        .device-dialog .dialog-footer {
            flex-direction: column;
            align-items: stretch;
            gap: 8px;
        }
        .device-dialog .dialog-footer-status:empty {
            display: none;
        }
        .device-dialog .dialog-footer-actions {
            justify-content: flex-end;
            gap: 5px;
        }
        .device-dialog .dialog-footer-actions button {
            padding: 0 8px;
            gap: 4px;
        }
    }
    p {
        margin: 0;
    }
    .operation-list p {
        padding: 6px 0;
    }
    code {
        overflow-wrap: anywhere;
    }
</style>
