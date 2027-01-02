<script lang="ts">
    import { tick } from 'svelte';
    import { revealActionLabel } from '../../lib/exportCompletion';
    import { modal } from '../../lib/modal';
    import type { DirectoryLocation, FileLocation } from '../../lib/storageLocations';
    import ExportCompletionPanel from '../../lib/components/ExportCompletionPanel.svelte';
    import ExportProgressBar from '../../lib/components/ExportProgressBar.svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import SelectControl from '../../lib/components/SelectControl.svelte';
    import DiskImportSettings from '../../lib/components/DiskImportSettings.svelte';
    import ConversionRouteHeader from '../../lib/components/ConversionRouteHeader.svelte';
    import ConversionSourceList from '../../lib/components/ConversionSourceList.svelte';
    import ConversionReport from '../../lib/components/ConversionReport.svelte';
    import {
        FLOPPY_DATA_CLUSTERS,
        extractBlockedReasons,
        extractPlannedDisks,
        extractTotalClusters,
        formatPlannedWaveDetail,
        isDiskSetProfile,
    } from './waveDiskHelpers';
    import {
        filenameError,
        folderNameError,
        type WaveDiskWorkflow,
        type WaveDiskRequest,
    } from './waveDiskWorkflow.svelte';

    let { workflow, request, browse }: { workflow: WaveDiskWorkflow; request: WaveDiskRequest; browse: () => void } =
        $props();
    let rememberedFile = $state<FileLocation | null>(null);
    let rememberedDirectory = $state<DirectoryLocation | null>(null);
    let filename = $state('Waves.img');
    let folderName = $state('TX16W Waves');
    const diskSet = $derived(isDiskSetProfile(request.profile));
    const routeOptions = $derived(
        request.routes.map((route) => ({ value: route.id, label: route.route?.targetLabel ?? route.name })),
    );
    const rows = $derived(
        request.rows.map((r) => ({
            id: r.id,
            name: r.name,
            kind: 'Wave Data',
            summary: r.summary,
            location: r.location ?? [r.volumeName, r.id].filter(Boolean).join(' · '),
            selectable: true,
            dependencies: [],
        })),
    );
    const locked = $derived(Boolean(workflow.locked || request.phase === 'inspecting'));
    const nameError = $derived(
        request.delivery.kind === 'download'
            ? diskSet
                ? folderNameError(request.delivery.folderName)
                : filenameError(request.delivery.filename)
            : '',
    );
    const error = $derived(request.error || nameError);
    const id = $props.id();
    const report = $derived(request.plan?.report ?? null);
    const blockedReasons = $derived(extractBlockedReasons(request.plan));
    const disks = $derived(extractPlannedDisks(request.plan));
    const totalClusters = $derived(extractTotalClusters(request.plan));
    const showAutoSwitchNotice = $derived(
        request.autoSwitchedToSet && diskSet && (disks.length > 1 || totalClusters > FLOPPY_DATA_CLUSTERS),
    );
    const detailById = $derived(
        new Map(
            rows.map((r) => {
                if (blockedReasons.has(r.id)) {
                    const rate = r.summary?.split(' · ')[0];
                    return [r.id, rate ? `Blocked · ${rate}` : 'Blocked'];
                }
                return [r.id, r.summary ?? 'Wave Data'];
            }),
        ),
    );
    const missingDestination = $derived(
        request.delivery.kind === 'server' && (diskSet ? !request.delivery.directory : !request.delivery.file),
    );
    const hasReveal = $derived(request.phase === 'completed' && Boolean(request.completion?.revealToken));
    const status = $derived(
        error ||
            (request.phase === 'completed'
                ? (request.completion?.headline ?? 'Conversion complete')
                : request.phase === 'inspecting'
                  ? 'Reading Wave Data'
                  : request.phase === 'preparing'
                    ? 'Preparing conversion'
                    : request.phase === 'executing'
                      ? request.progressLabel || (diskSet ? 'Creating disk set' : 'Creating disk image')
                      : !rows.length
                        ? `No Wave Data in this ${request.scopeKind}`
                        : !request.selected.length
                          ? 'Select Waves to convert'
                          : report && !report.executable
                            ? missingDestination
                                ? diskSet
                                    ? 'Conversion blocked · Choose an output folder'
                                    : 'Conversion blocked · Choose an output file'
                                : 'Conversion blocked'
                            : missingDestination
                              ? diskSet
                                  ? 'Choose an output folder'
                                  : 'Choose an output file'
                              : report?.executable
                                ? diskSet
                                    ? `Ready · ${disks.length || 1} ${disks.length === 1 ? 'disk image' : 'disk images'} to create`
                                    : 'Ready · 1 disk image to create'
                                : 'No current plan'),
    );
    let active = $state<'contents' | 'review'>('contents');
    let shell: HTMLDivElement;
    $effect(() => {
        if (!request.error) return;
        active = 'review';
        void tick().then(() => {
            const pane = shell?.querySelector('.import-pane[data-pane="review"] .import-pane-scroll');
            if (pane) pane.scrollTop = 0;
        });
    });
    $effect(() => {
        if (request.phase !== 'completed') return;
        void tick().then(() => {
            if (!shell) return;
            const target =
                shell.querySelector<HTMLElement>('[data-dialog-initial-focus]:not(:disabled)') ??
                shell.querySelector<HTMLElement>('button:not(:disabled)') ??
                shell;
            target.focus({ preventScroll: true });
        });
    });
    function mode(kind: string) {
        if (kind === request.delivery.kind) return;
        if (request.delivery.kind === 'server') {
            rememberedFile = request.delivery.file;
            rememberedDirectory = request.delivery.directory;
        } else {
            filename = request.delivery.filename;
            folderName = request.delivery.folderName;
        }
        workflow.change({
            delivery:
                kind === 'server'
                    ? { kind: 'server', file: rememberedFile, directory: rememberedDirectory }
                    : { kind: 'download', filename, folderName },
        });
    }
    const rowNameById = $derived(new Map(rows.map((row) => [row.id, row.name])));
    function actionDiskColumn(action: NonNullable<typeof report>['actions'][number]): string {
        return (
            action.details.find((detail) => detail.label === 'Disk')?.value ??
            (blockedReasons.has(action.sourceObject) ? 'Blocked' : '—')
        );
    }
    function actionDetailsColumn(action: NonNullable<typeof report>['actions'][number]): string {
        return formatPlannedWaveDetail(
            action,
            rowNameById.get(action.sourceObject),
            blockedReasons.get(action.sourceObject),
        );
    }
</script>

<div class="dialog-backdrop dialog-backdrop-raised" role="presentation">
    <div
        class="dialog-shell dialog-shell-wide dialog-popovers-visible wave-disk-dialog"
        role="dialog"
        aria-modal="true"
        aria-label="Convert"
        aria-busy={['inspecting', 'preparing', 'executing'].includes(request.phase)}
        tabindex="-1"
        bind:this={shell}
        use:modal={{ onescape: () => workflow.close() }}
    >
        <header class="dialog-header">
            <h2>Convert</h2>
            <button
                type="button"
                class="icon-button"
                aria-label="Close"
                disabled={request.phase === 'executing'}
                onclick={() => workflow.close()}><Icon name="close" size={15} /></button
            >
        </header>
        <div class="body" class:is-completed={request.phase === 'completed'}>
            {#if request.phase === 'completed' && request.completion}
                <ExportCompletionPanel completion={request.completion} />
            {:else}
                {#if request.phase === 'executing'}
                    <ExportProgressBar
                        phaseLabel={request.progressLabel || (diskSet ? 'Creating disk set' : 'Creating disk image')}
                        percent={request.progressPercent}
                        announcePhase={false}
                    />
                {/if}
                <ConversionRouteHeader
                    diskIcon
                    sourceLabel="A-series image"
                    source={request.sourceName}
                    profile={request.profile?.id}
                    targetLabel={request.profile?.route?.targetLabel}
                    routes={routeOptions}
                    onselect={(profileId) => workflow.selectProfile(profileId)}
                    disabled={locked}
                />
                <DiskImportSettings>
                    <div class="endpoint">
                        <strong>Destination</strong><SelectControl
                            label="Destination"
                            class="delivery-select"
                            value={request.delivery.kind}
                            options={[
                                { value: 'server', label: diskSet ? 'Folder' : 'File' },
                                { value: 'download', label: 'Download' },
                            ]}
                            disabled={locked}
                            onchange={mode}
                        />
                        <div class="file-field">
                            <label class="file"
                                ><span>{diskSet ? 'Folder' : 'File'}</span>
                                {#if request.delivery.kind === 'server'}<input
                                        class="dialog-field-control"
                                        readonly
                                        value={diskSet
                                            ? (request.delivery.directory?.displayName ?? '')
                                            : (request.delivery.file?.displayName ?? '')}
                                        title={diskSet
                                            ? (request.delivery.directory?.displayName ?? undefined)
                                            : (request.delivery.file?.displayName ?? undefined)}
                                        placeholder={diskSet ? 'Choose an output folder' : 'Choose a new image'}
                                    />
                                {:else}<input
                                        class="dialog-field-control"
                                        value={diskSet ? request.delivery.folderName : request.delivery.filename}
                                        disabled={locked}
                                        aria-invalid={!!nameError}
                                        aria-describedby={nameError ? `${id}-name-error` : undefined}
                                        oninput={(e) => workflow.renameDownload(e.currentTarget.value)}
                                    />{/if}
                            </label>
                            {#if request.delivery.kind === 'server'}<button
                                    type="button"
                                    class="secondary-button"
                                    disabled={locked}
                                    onclick={browse}>Browse...</button
                                >{/if}
                        </div>
                        {#if nameError}<p id={`${id}-name-error`} class="file-error problem">
                                {nameError}
                            </p>{/if}
                    </div>
                </DiskImportSettings>
                <DiskImportSettings
                    ><div class="format">
                        <strong>Disk format</strong>{#if diskSet}<span
                                >Yamaha Wave disk set · 720 KiB FAT12 per disk</span
                            ><span
                                >{request.delivery.kind === 'download'
                                    ? 'Saves folder on desktop · .tar in browser'
                                    : 'Auto-packed in selection order · Mono 12-bit Waves'}</span
                            >{:else}<span>Yamaha Wave disk · 720 KiB FAT12</span><span
                                >New image · Mono 12-bit Waves only</span
                            >{/if}
                    </div></DiskImportSettings
                >
                <div class="fidelity">
                    <span>Fidelity</span>
                    <div
                        class="dialog-segmented-control dialog-segmented-control--compact"
                        role="group"
                        aria-label="Conversion fidelity"
                    >
                        {#each ['BEST', 'STRICT'] as f}<button
                                type="button"
                                aria-pressed={request.fidelity === f}
                                disabled={locked}
                                onclick={() => workflow.change({ fidelity: f === 'BEST' ? 'BEST' : 'STRICT' })}
                                >{f === 'BEST' ? 'Best' : 'Strict'}</button
                            >{/each}
                    </div>
                </div>
                <ConversionReport
                    {report}
                    bind:active
                    feedbackNotice={request.error ? '1 issue' : ''}
                    disabled={locked}
                    sourceSummary={`${request.selected.length} selected`}
                    contentsSummary={report && diskSet && disks.length
                        ? `${report.actionCount} planned ${report.actionCount === 1 ? 'Wave' : 'Waves'} · ${disks.length} ${disks.length === 1 ? 'disk' : 'disks'}`
                        : undefined}
                    sourceCatalog={rows}
                    defaultSourceLabel="Selection"
                    actionColumns={diskSet ? ['Object', 'Disk', 'Details'] : undefined}
                    actionCompactRows={diskSet}
                    actionColumnValue={diskSet ? actionDiskColumn : undefined}
                    actionColumnDanger={diskSet ? (action) => blockedReasons.has(action.sourceObject) : undefined}
                    actionThirdColumnValue={diskSet ? actionDetailsColumn : undefined}
                    plannedSummary={report?.executable
                        ? diskSet
                            ? `${disks.length || 1} ${disks.length === 1 ? 'disk image' : 'disk images'} · ${report.actionCount} ${report.actionCount === 1 ? 'Wave' : 'Waves'}`
                            : `1 disk image · ${report.actionCount} ${report.actionCount === 1 ? 'Wave' : 'Waves'}`
                        : undefined}
                >
                    {#snippet sourceSelection()}
                        <ConversionSourceList
                            objects={rows}
                            selected={request.selected}
                            disabled={locked}
                            bulkLabel={`All Waves in ${request.scopeKind}`}
                            detailColumnLabel="Details"
                            locationLabel="Volume / occurrence"
                            {detailById}
                            {blockedReasons}
                            onuncheckblocked={() => workflow.uncheckBlocked()}
                            onchange={(ids) => workflow.change({ selected: ids ?? rows.map((r) => r.id) })}
                        />
                    {/snippet}
                    {#snippet sourceFooter()}<div class="tally">
                            {`${request.selected.length} selected ${request.selected.length === 1 ? 'Wave' : 'Waves'}${
                                diskSet && disks.length
                                    ? ` · ${disks.length} ${disks.length === 1 ? 'disk' : 'disks'}`
                                    : ''
                            }`}
                        </div>{/snippet}
                    {#snippet summaryRows()}
                        <div>
                            <dt>Media</dt>
                            <dd>
                                {diskSet
                                    ? disks.length
                                        ? `${disks.length} × 720 KiB FAT12`
                                        : '720 KiB FAT12 per disk'
                                    : totalClusters > 0
                                      ? `720 KiB FAT12 · ${totalClusters} / ${FLOPPY_DATA_CLUSTERS} clusters`
                                      : '720 KiB FAT12'}
                            </dd>
                        </div>
                    {/snippet}
                    {#snippet summaryExtra()}
                        {#if showAutoSwitchNotice}<p class="auto-switch-notice" role="note">
                                Switched automatically to Wave disk set — selection exceeds 1 floppy (713 clusters).
                            </p>{/if}
                    {/snippet}
                    {#snippet capacity()}
                        {#if diskSet && report?.executable && disks.length}
                            <ul class="disk-set-allocation" aria-label="Planned floppy disks">
                                {#each disks as disk (disk.filename)}
                                    <li>
                                        <code>{disk.filename}</code>
                                        <span
                                            >{disk.waveCount}
                                            {disk.waveCount === 1 ? 'Wave' : 'Waves'} · {disk.clusters} / {disk.capacityClusters}
                                            clusters</span
                                        >
                                    </li>
                                {/each}
                            </ul>
                        {/if}
                    {/snippet}
                    {#snippet feedback()}{#if request.error}<p class="problem" role="alert">
                                {request.error}
                            </p>{/if}{/snippet}
                </ConversionReport>
            {/if}
        </div>
        <footer class="dialog-footer">
            <span class="dialog-footer-status" role="status">{status}</span>
            <div class="dialog-footer-actions">
                {#if request.phase === 'completed'}
                    <button
                        type="button"
                        class={hasReveal ? 'secondary-button' : 'primary-button'}
                        data-dialog-initial-focus={!hasReveal ? '' : undefined}
                        onclick={() => workflow.close()}>Done</button
                    >
                    {#if hasReveal}
                        <button
                            type="button"
                            class="primary-button"
                            data-dialog-initial-focus=""
                            onclick={() => void workflow.reveal()}
                        >
                            <Icon name="folder-open" size={14} />
                            {revealActionLabel(request.completion?.revealKind)}
                        </button>
                    {/if}
                {:else}
                    <button
                        type="button"
                        class="secondary-button"
                        disabled={request.phase === 'executing'}
                        onclick={() => workflow.close()}
                        >{request.phase === 'unconfirmed' || request.phase === 'save-again'
                            ? 'Close'
                            : 'Cancel'}</button
                    >
                    {#if request.phase === 'idle' && request.error && request.rows.length && request.selected.length}<button
                            type="button"
                            class="secondary-button"
                            onclick={() => void workflow.prepare()}>Prepare again</button
                        >{/if}
                    <button
                        type="button"
                        class="primary-button"
                        disabled={!workflow.canCreate && !['unconfirmed', 'save-again'].includes(request.phase)}
                        onclick={() => void workflow.execute()}
                        >{request.phase === 'unconfirmed'
                            ? 'Check status'
                            : request.phase === 'save-again'
                              ? diskSet
                                  ? 'Save disk set'
                                  : 'Save disk image'
                              : diskSet
                                ? 'Create disk set'
                                : 'Create disk image'}</button
                    >
                {/if}
            </div>
        </footer>
    </div>
</div>

<style>
    .dialog-backdrop {
        grid-template: minmax(0, 1fr) / minmax(0, 1fr);
    }
    .wave-disk-dialog {
        width: min(1120px, calc(100% - 32px));
        height: min(614px, calc(100% - 32px));
        max-width: none;
        max-height: none;
        container: disk-import / size;
    }
    .body {
        display: flex;
        flex: 1;
        flex-direction: column;
        min-height: 0;
        padding: 12px;
        gap: 4px;
    }
    .body.is-completed {
        overflow-y: auto;
    }
    .endpoint,
    .format,
    .fidelity,
    .file,
    .file-field {
        display: flex;
        align-items: center;
        min-width: 0;
        gap: 8px;
        font-size: var(--dialog-body-font-size);
    }
    .endpoint,
    .format,
    .fidelity {
        width: 100%;
        flex-wrap: wrap;
    }
    .endpoint strong,
    .format strong {
        min-width: 106px;
    }
    .endpoint :global(.delivery-select) {
        width: min(145px, 100%);
    }
    .file-field {
        flex: 1 1 282px;
    }
    .file {
        flex: 1;
    }
    .file input {
        min-width: 0;
        flex: 1;
    }
    .file input[aria-invalid='true'] {
        border-color: var(--color-danger);
    }
    .format span,
    .file span,
    .fidelity span {
        color: var(--color-text-muted);
    }
    .auto-switch-notice {
        margin: 6px 0;
        padding: 6px 8px;
        border: 1px solid var(--state-active-border);
        border-radius: 5px;
        background: rgb(104 151 187 / 10%);
        color: var(--color-text);
        font-size: var(--dialog-metadata-font-size);
        line-height: 15px;
    }
    .disk-set-allocation {
        list-style: none;
        margin: 6px 0;
        padding: 6px 8px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: var(--color-bg);
        display: flex;
        flex-direction: column;
        gap: 3px;
    }
    .disk-set-allocation li {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text);
        font-variant-numeric: tabular-nums;
    }
    .disk-set-allocation code {
        font-family: var(--font-mono);
        font-size: var(--dialog-metadata-font-size);
        color: var(--color-text);
    }
    .problem {
        color: var(--color-danger);
        overflow-wrap: anywhere;
    }
    .file-error {
        flex-basis: 100%;
        margin: 0;
    }
    .tally {
        display: flex;
        align-items: center;
        min-height: 28px;
        padding-inline: 6px;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }
    @media (forced-colors: active) {
        .auto-switch-notice,
        .disk-set-allocation {
            border-color: CanvasText;
            background: Canvas;
            color: CanvasText;
        }
        .disk-set-allocation li,
        .disk-set-allocation code {
            color: CanvasText;
        }
    }
    @container disk-import (max-width:600px) {
        .body {
            overflow-y: auto;
        }
        .body :global(.import-review-layout) {
            flex: 1 0 240px;
        }
        .file-field {
            flex-basis: 100%;
        }
        .endpoint strong,
        .format strong {
            min-width: 0;
        }
    }
</style>
