<script lang="ts">
    import { onDestroy, onMount, tick, type ComponentProps } from 'svelte';
    import { modal } from '../../lib/modal';
    import Icon from '../../lib/components/Icon.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import StorageBrowserPanel from '../../lib/components/StorageBrowserPanel.svelte';
    import OpenSourceImagePanel from './OpenSourceImagePanel.svelte';
    import OpenSourceInspectionCard from './OpenSourceInspectionCard.svelte';
    import DeviceTargetDetails from './DeviceTargetDetails.svelte';
    import DeviceIdentity from './DeviceIdentity.svelte';
    import { classifyDeviceCandidate } from './devicePresentation';
    import { deviceTargetLabel } from './deviceTargetPresentation';
    import { useDevices } from '../physical-devices/workflow.svelte';
    import { OpenSourceWorkflow } from './openSource.svelte';
    import SourceTabs from './SourceTabs.svelte';
    import DevicePicker from './DevicePicker.svelte';

    let browser: ComponentProps<typeof StorageBrowserPanel> = $props();
    const devices = useDevices();
    const workflow = new OpenSourceWorkflow(
        devices?.service,
        async (location, prepare) => {
            if (!devices || location.kind !== 'device') return false;
            await devices.images.open(
                [location],
                undefined,
                prepare
                    ? async (candidate) => {
                          devices.images.openProgressCancellable = false;
                          devices.images.openProgressLabel = 'Verifying device metadata';
                          devices.images.openProgressCompleted = 0;
                          devices.images.openProgressTotal = undefined;
                          await prepare(candidate, (progress) => {
                              devices.images.openProgressLabel = progress.label;
                              devices.images.openProgressCompleted = progress.completed;
                              devices.images.openProgressTotal = progress.total;
                          });
                      }
                    : undefined,
                { preserveDeviceSessionOnFailure: true },
            );
            if (
                devices.images.location?.kind === 'device' &&
                devices.images.location.reference.sessionId === location.reference.sessionId &&
                devices.images.location.reference.targetId === location.reference.targetId
            )
                return true;
            throw new Error(devices.images.status || 'Device opening was cancelled or failed.');
        },
        async () => {
            await devices?.images.cleanupOpen();
        },
    );
    const deviceTabs = ['Device', 'SCSI2SDv6', 'SCSI2SD XML'] as const;
    let fileInput = $state<HTMLInputElement>();
    let dialogElement = $state<HTMLDivElement>();
    let returnFocusToInspect = false;
    let wasInspecting = false;
    const selectedClassification = $derived(
        workflow.selectedCandidate ? classifyDeviceCandidate(workflow.selectedCandidate, 'open') : null,
    );
    function revealWhenMounted(node: HTMLElement) {
        node.scrollIntoView?.({ block: 'nearest' });
    }
    function focusPanelControl(tab: string, selector: string): boolean {
        const control = dialogElement?.querySelector<HTMLButtonElement>(
            `#open-panel-${tab.replaceAll(' ', '-')} ${selector}:not(:disabled)`,
        );
        if (!control) return false;
        control.focus();
        return true;
    }
    $effect(() => {
        const inspecting = workflow.inspecting;
        const tab = workflow.tab;
        if (inspecting) {
            wasInspecting = true;
            if (dialogElement && !dialogElement.contains(document.activeElement)) {
                dialogElement.focus();
            }
            return;
        }
        if (wasInspecting) {
            wasInspecting = false;
            const shouldRestore = returnFocusToInspect;
            returnFocusToInspect = false;
            void tick().then(() => {
                if (!dialogElement) return;
                const active = document.activeElement;
                if (shouldRestore && (!active || active === document.body || active === dialogElement)) {
                    if (
                        !focusPanelControl(tab, '.device-inspect-button') &&
                        !focusPanelControl(tab, '.open-source-read-only-button')
                    ) {
                        dialogElement.focus();
                    }
                }
            });
        }
    });
    $effect(() => {
        const reason = workflow.writeUnavailableReason;
        const tab = workflow.tab;
        if (reason && !workflow.inspecting && !workflow.busy) {
            void tick().then(() => {
                if (!dialogElement) return;
                const active = document.activeElement;
                if (!active || active === document.body) {
                    if (!focusPanelControl(tab, '.open-source-read-only-button')) {
                        dialogElement.focus();
                    }
                }
            });
        }
    });
    onMount(() => {
        void workflow.initialize();
    });
    onDestroy(() => {
        void workflow.dispose();
    });

    async function cancel() {
        if (await workflow.cancel()) browser.oncancel();
    }
    async function open() {
        if (await workflow.open()) browser.oncancel();
    }
    function inspectDevice() {
        returnFocusToInspect = true;
        void workflow.inspectDevice();
    }
</script>

<div
    class="dialog-backdrop storage-picker-backdrop"
    role="presentation"
    onclick={(event) => {
        if (event.target === event.currentTarget) void cancel();
    }}
>
    <div
        bind:this={dialogElement}
        class="dialog-shell dialog-shell-wide storage-picker open-source-dialog"
        role="dialog"
        aria-modal="true"
        aria-label="Open"
        tabindex="-1"
        use:modal={{ onescape: workflow.busy ? undefined : () => void cancel() }}
    >
        <header class="dialog-header">
            <h2>Open</h2>
            <button
                class="icon-button"
                type="button"
                aria-label="Close"
                disabled={workflow.busy}
                onclick={() => void cancel()}><Icon name="close" size={15} /></button
            >
        </header>
        <SourceTabs
            id="open"
            label="Open source"
            value={workflow.tab}
            available={workflow.available}
            reason={workflow.unavailableReason}
            disabled={workflow.busy || workflow.connectionBlocksControls}
            onchange={(tab) => workflow.activate(tab)}
        />
        <div
            class="open-source-panel"
            id="open-panel-Image"
            role="tabpanel"
            aria-labelledby="open-tab-Image"
            hidden={workflow.tab !== 'Image'}
            inert={workflow.tab !== 'Image' || workflow.busy}
        >
            <OpenSourceImagePanel {...browser} active={workflow.tab === 'Image'} oncancel={() => void cancel()} />
        </div>
        {#each deviceTabs as tab}
            <div
                class="open-source-panel"
                id={`open-panel-${tab.replaceAll(' ', '-')}`}
                role="tabpanel"
                aria-labelledby={`open-tab-${tab.replaceAll(' ', '-')}`}
                hidden={workflow.tab !== tab}
            >
                <div class="open-source-content">
                    {#if tab === 'SCSI2SD XML'}
                        <div class="open-source-field">
                            <span>Configuration XML</span>
                            <div class="open-source-file">
                                <span title={workflow.xmlName}>{workflow.xmlName || 'No file selected'}</span>
                                <button
                                    class="secondary-button"
                                    type="button"
                                    disabled={workflow.busy || workflow.inspecting || workflow.connectionBlocksControls}
                                    onclick={() => fileInput?.click()}
                                    ><Icon name="folder-open" size={14} /> Browse</button
                                >
                                <input
                                    bind:this={fileInput}
                                    type="file"
                                    accept=".xml"
                                    aria-label="Configuration XML"
                                    hidden
                                    onchange={(event) => {
                                        const file = event.currentTarget.files?.[0];
                                        event.currentTarget.value = '';
                                        if (file) void workflow.loadXml(file);
                                    }}
                                />
                            </div>
                        </div>
                    {/if}
                    <DevicePicker
                        id={`open-device-${tab.replaceAll(' ', '-')}`}
                        mode="open"
                        candidates={workflow.visibleCandidates}
                        value={tab === 'Device'
                            ? workflow.candidateId
                            : tab === 'SCSI2SDv6'
                              ? workflow.v6CandidateId
                              : workflow.xmlCandidateId}
                        disabled={workflow.busy ||
                            workflow.listing ||
                            workflow.inspecting ||
                            workflow.connectionBlocksControls ||
                            (tab === 'SCSI2SD XML' && !workflow.xml)}
                        refreshDisabled={workflow.readingConfiguration || workflow.inspecting}
                        showInspect={true}
                        inspecting={workflow.inspecting}
                        inspectDisabled={!workflow.canInspect}
                        onchange={(value) => {
                            if (tab === 'Device') void workflow.selectDevice(value);
                            else if (tab === 'SCSI2SDv6') void workflow.selectV6Device(value);
                            else void workflow.selectXmlDevice(value);
                        }}
                        onrefresh={() => void workflow.refresh()}
                        oninspect={() => inspectDevice()}
                    />
                    {#if tab === 'SCSI2SDv6'}
                        <label class="open-source-field"
                            >SCSI target
                            <SelectControl
                                label="SCSI target"
                                value={workflow.v6TargetId}
                                onchange={(value) => (workflow.v6TargetId = value)}
                                options={[
                                    { value: '', label: 'Select a configured target' },
                                    ...workflow.v6Targets.map((target) => ({
                                        value: target.id,
                                        label: deviceTargetLabel(target),
                                    })),
                                ]}
                                disabled={workflow.busy ||
                                    workflow.listing ||
                                    workflow.readingConfiguration ||
                                    workflow.inspecting ||
                                    !workflow.v6Targets.length}
                            />
                        </label>
                        <DeviceTargetDetails
                            target={workflow.v6Targets.find((target) => target.id === workflow.v6TargetId)}
                        />
                        {#each workflow.selectedTarget?.notices ?? [] as notice}<p class="dialog-warning">
                                {notice}
                            </p>{/each}
                    {/if}
                    {#if tab === 'SCSI2SD XML'}
                        <label class="open-source-field"
                            >SCSI target
                            <SelectControl
                                label="SCSI target"
                                value={workflow.xmlTargetId}
                                onchange={(value) => void workflow.selectXmlTarget(value)}
                                options={[
                                    { value: '', label: 'Select a configured target' },
                                    ...workflow.xmlTargets.map((target, index) => ({
                                        value: target.id,
                                        key: `${target.id}:${index}`,
                                        disabled: !target.enabled || !target.eligible,
                                        label: `${target.label} / ${(target.sizeBytes / 1e9).toFixed(2)} GB / ${target.sectorSize} B${!target.enabled ? ' / disabled' : !target.eligible ? ' / unavailable' : target.readOnly ? ' / read-only' : ''}`,
                                    })),
                                ]}
                                disabled={!workflow.xml ||
                                    workflow.busy ||
                                    workflow.validating ||
                                    workflow.inspecting ||
                                    workflow.connectionBlocksControls}
                            />
                        </label>
                        {#each workflow.selectedTarget?.notices ?? [] as notice}<p class="dialog-warning">
                                {notice}
                            </p>{/each}
                    {/if}
                    <div class="open-source-field">
                        <span id={`open-access-${tab.replaceAll(' ', '-')}`}>Access</span>
                        <div
                            class="dialog-segmented-control"
                            role="group"
                            aria-labelledby={`open-access-${tab.replaceAll(' ', '-')}`}
                        >
                            <button
                                class="open-source-read-only-button"
                                type="button"
                                aria-pressed={workflow.access === 'read-only'}
                                disabled={workflow.busy ||
                                    workflow.listing ||
                                    workflow.validating ||
                                    workflow.inspecting ||
                                    workflow.connectionBlocksControls ||
                                    workflow.readingConfiguration}
                                onclick={() => (workflow.access = 'read-only')}>Read only</button
                            >
                            <button
                                type="button"
                                aria-pressed={workflow.access === 'read-write'}
                                disabled={workflow.busy ||
                                    workflow.listing ||
                                    workflow.validating ||
                                    workflow.inspecting ||
                                    workflow.connectionBlocksControls ||
                                    workflow.readingConfiguration ||
                                    !!workflow.writeUnavailableReason}
                                aria-describedby={workflow.writeUnavailableReason
                                    ? `open-access-reason-${tab.replaceAll(' ', '-')}`
                                    : undefined}
                                onclick={() => (workflow.access = 'read-write')}>Read &amp; write</button
                            >
                        </div>
                    </div>
                    <div class="open-source-acknowledgement">
                        {#if workflow.access === 'read-write'}
                            <label
                                ><input
                                    class="dialog-checkbox"
                                    type="checkbox"
                                    bind:checked={workflow.acknowledged}
                                    disabled={workflow.busy ||
                                        workflow.listing ||
                                        workflow.validating ||
                                        workflow.inspecting ||
                                        workflow.connectionBlocksControls ||
                                        workflow.readingConfiguration ||
                                        !workflow.selectedCandidate ||
                                        ((tab === 'SCSI2SD XML' || tab === 'SCSI2SDv6') && !workflow.selectedTarget)}
                                /> No sampler or other SCSI host is accessing this carrier.</label
                            >
                        {:else}
                            <p id={`open-access-reason-${tab.replaceAll(' ', '-')}`}>
                                {workflow.writeUnavailableReason || 'The device will be opened without write access.'}
                            </p>
                        {/if}
                    </div>
                    {#if selectedClassification?.cautionBanner}
                        <div class="open-source-caution" role="note">
                            <Icon name="triangle-alert" size={14} />
                            <span>{selectedClassification.cautionBanner}</span>
                        </div>
                    {/if}
                    {#if workflow.selectedCandidate}
                        <div class="open-source-details">
                            <DeviceIdentity candidate={workflow.selectedCandidate} />
                            <dl class="open-source-access-row">
                                <dt>Access</dt>
                                <dd>{workflow.access === 'read-write' ? 'Read & write' : 'Read-only'}</dd>
                            </dl>
                        </div>
                    {/if}
                    {#if workflow.tab === tab && workflow.inspectionResult}
                        <OpenSourceInspectionCard inspection={workflow.inspectionResult} sourceTab={tab} />
                    {/if}
                    {#if workflow.statusIsError && workflow.status && workflow.tab === tab}
                        <div class="open-source-error dialog-error" role="alert" use:revealWhenMounted>
                            <Icon name="triangle-alert" size={14} />
                            <span>{workflow.status}</span>
                        </div>
                    {/if}
                </div>
                <footer class="dialog-footer">
                    <span
                        class="dialog-footer-status"
                        class:status-warning={workflow.tab === tab &&
                            !workflow.statusIsError &&
                            Boolean(workflow.status) &&
                            !!workflow.inspectionResult &&
                            workflow.inspectionResult.openable &&
                            workflow.inspectionResult.warnings.length > 0}
                        class:status-error={workflow.tab === tab &&
                            !workflow.statusIsError &&
                            Boolean(workflow.status) &&
                            !!workflow.inspectionResult &&
                            !workflow.inspectionResult.openable}
                        role="status"
                        title={workflow.statusIsError ? '' : workflow.status}
                        >{workflow.statusIsError
                            ? workflow.access === 'read-write'
                                ? 'Read & write access'
                                : 'Read-only access'
                            : workflow.status ||
                              (workflow.access === 'read-write' ? 'Read & write access' : 'Read-only access')}</span
                    >
                    <div class="dialog-footer-actions">
                        <button
                            class="secondary-button"
                            type="button"
                            disabled={workflow.busy}
                            onclick={() => void cancel()}>Cancel</button
                        >
                        <button
                            class="primary-button"
                            type="button"
                            disabled={!workflow.canOpen}
                            onclick={() => void open()}>Open</button
                        >
                    </div>
                </footer>
            </div>
        {/each}
    </div>
</div>

<style>
    .open-source-panel {
        display: flex;
        flex-direction: column;
        flex: 1 1 auto;
        min-height: 0;
    }
    .open-source-panel[hidden] {
        display: none;
    }
    .open-source-content {
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
        padding: 12px;
        display: flex;
        flex-direction: column;
        gap: 10px;
    }
    .open-source-content > * {
        flex: none;
    }
    .open-source-field {
        display: grid;
        grid-template-columns: 110px minmax(0, 1fr);
        align-items: center;
        gap: 8px;
        font-size: var(--dialog-label-font-size);
    }
    .open-source-file {
        display: flex;
        align-items: center;
        min-width: 0;
        gap: 8px;
    }
    .open-source-file > span {
        flex: 1;
        overflow: hidden;
        white-space: nowrap;
        text-overflow: ellipsis;
        font-size: var(--dialog-body-font-size);
    }
    .open-source-details {
        display: grid;
        gap: 4px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid var(--color-border);
        background: var(--color-bg-deep);
    }
    .open-source-access-row {
        display: grid;
        grid-template-columns: 130px minmax(0, 1fr);
        gap: 4px 8px;
        margin: 0;
    }
    .open-source-access-row dt {
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .open-source-access-row dd {
        margin: 0;
        font-size: var(--dialog-body-font-size);
    }
    .open-source-acknowledgement {
        display: flex;
        align-items: center;
        min-height: 28px;
        font-size: var(--dialog-body-font-size);
    }
    .open-source-acknowledgement label {
        display: flex;
        align-items: flex-start;
        gap: 6px;
    }
    .open-source-acknowledgement p {
        margin: 0;
    }
    .open-source-caution {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 45%, transparent);
        background: color-mix(in srgb, var(--color-warning) 10%, transparent);
        color: var(--color-warning);
        font-size: var(--dialog-body-font-size);
        line-height: 1.4;
    }
    .open-source-error {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        border: 1px solid color-mix(in srgb, var(--color-danger-border) 65%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 28%, transparent);
        font-size: var(--dialog-body-font-size);
        line-height: 1.4;
        overflow-wrap: anywhere;
    }
    .open-source-caution :global(svg),
    .open-source-error :global(svg) {
        flex: none;
        margin-top: 1px;
    }
    .status-warning {
        color: var(--color-warning);
    }
    .status-error {
        color: var(--color-danger);
    }
    @media (forced-colors: active) {
        .open-source-error {
            border: 2px solid Highlight;
        }
    }
    @media (max-width: 540px) {
        .open-source-field {
            grid-template-columns: 1fr;
            gap: 4px;
        }
    }
    @media (max-width: 450px) {
        .open-source-access-row {
            grid-template-columns: 106px minmax(0, 1fr);
        }
    }
</style>
