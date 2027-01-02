<script lang="ts">
    import { onDestroy, untrack } from 'svelte';
    import type { ImportCompletion } from '../../features/import/importCompletion.svelte';
    import { focusDialogCompletionCta } from '../../features/import/importCompletionSummary';
    import { defaultAudioImportNames, defaultAudioSamplerSettings, validSamplerName } from '../audioImport';
    import { AudioImportAuditionController, type AudioImportAuditionState } from '../audio/audioImportAudition';
    import { browserUploadSource, type ClientUploadSource } from '../clientUploadSource';
    import type {
        ImportDestinationMode,
        ImportPartitionOption,
        ImportVolumeOption,
    } from '../../features/import/packageDestinations';
    import { modal } from '../modal';
    import type { FileLocation, InputFileLocation } from '../storageLocations';
    import type {
        AudioImportCapabilities,
        VolumeImportDestination,
        AudioImportGrouping,
        AudioImportOptions,
        AudioImportItem,
        AudioSourceInfo,
        ImageTransport,
    } from '../transport';
    import AudioImportRows from './AudioImportRows.svelte';
    import AudioImportControls from './AudioImportControls.svelte';
    import AudioImportSummary from './AudioImportSummary.svelte';
    import type { AudioImportRow, AudioImportValidation } from './audioImportDialogTypes';
    import ExportCompletionPanel from './ExportCompletionPanel.svelte';
    import ExportProgressBar from './ExportProgressBar.svelte';
    import Icon from './Icon.svelte';
    import ImportSourceChoice from './ImportSourceChoice.svelte';

    interface Props {
        transport: ImageTransport;
        files: (File | ClientUploadSource | FileLocation)[];
        target: VolumeImportDestination | null;
        destinationMode: ImportDestinationMode;
        destinationPartitionIndex: number | null;
        destinationVolumeName: string;
        partitionOptions: ImportPartitionOption[];
        volumeOptions: ImportVolumeOption[];
        existingSampleNames: string[];
        existingSampleBankNames?: string[];
        existingWaveformNames: string[];
        onchooseworkspace?: () => void;
        onchooselocal?: () => void;
        ondestinationmode: (mode: ImportDestinationMode) => void;
        ondestinationvolume: (partitionIndex: number | null, volumeName: string) => void;
        ondestinationpartition: (partitionIndex: number) => void;
        ondestinationname: (volumeName: string) => void;
        completion: ImportCompletion;
        sampleFormat?: AudioImportOptions['sampleFormat'];
        oncommit: (
            items: AudioImportItem[],
            options: AudioImportOptions,
            reviewedWarnings: string[],
        ) => Promise<boolean>;
        oncancel: () => void;
    }

    let {
        transport,
        files,
        target,
        destinationMode,
        destinationPartitionIndex,
        destinationVolumeName,
        partitionOptions,
        volumeOptions,
        existingSampleNames,
        existingSampleBankNames = [],
        existingWaveformNames,
        onchooseworkspace,
        onchooselocal,
        ondestinationmode,
        ondestinationvolume,
        ondestinationpartition,
        ondestinationname,
        oncommit,
        completion,
        sampleFormat = $bindable('A3000_188'),
        oncancel,
    }: Props = $props();
    let dialogEl = $state<HTMLDivElement>();
    let rows = $state<AudioImportRow[]>([]);
    let localBusy = $state(false);
    const isDone = $derived(completion.isDone);
    const busy = $derived(localBusy || completion.locked);
    const closeDisabled = $derived(localBusy || completion.busy || completion.phase === 'unconfirmed');
    let committing = $state(false);
    let batchStaging = $state(false);
    let generalError = $state('');
    let stagingError = $state('');
    let importMode = $state<AudioImportGrouping['kind']>('SAMPLES');
    let sampleBankName = $state('');
    let nextRowId = 0;
    let audioImportCapabilities = $state<AudioImportCapabilities>();
    let auditionState = $state<AudioImportAuditionState>({ rowId: null, status: 'idle', error: '' });
    let disposed = false;
    let stagingPromise: Promise<void> = Promise.resolve();
    const abortController = new AbortController();
    const auditionController = new AudioImportAuditionController((state) => (auditionState = state));
    const validationLocked = $derived(committing || completion.locked);
    const validationErrors = $derived.by(() =>
        validationLocked ? rows.map(() => ({ message: '' })) : validateRows(rows),
    );
    const sampleBankError = $derived.by(() => (validationLocked ? '' : validateSampleBank()));
    const completionStatus = $derived(
        completion.phase === 'warnings' || completion.phase === 'completed'
            ? 'Imported'
            : completion.phase === 'refresh-failed'
              ? 'Imported; refresh pending'
              : completion.phase === 'unconfirmed'
                ? 'Outcome unconfirmed'
                : '',
    );
    const inspectedCount = $derived(rows.filter((row) => row.status === 'inspected' || row.status === 'failed').length);
    const ready = $derived(
        rows.length > 0 &&
            target !== null &&
            rows.every((row) => row.status === 'ready') &&
            validationErrors.every((error) => error.message === '') &&
            sampleBankError === '',
    );

    function validateSampleBank(): string {
        if (importMode !== 'SAMPLE_BANK') return '';
        if (!validSamplerName(sampleBankName)) {
            return 'Sample Bank name must be 1-16 printable ASCII characters.';
        }
        if (existingSampleBankNames.some((name) => name.toLocaleLowerCase() === sampleBankName.toLocaleLowerCase())) {
            return `Sample Bank name already exists: ${sampleBankName}`;
        }
        if (rows.length > 127) return 'A Sample Bank can contain at most 127 Samples.';
        return '';
    }

    function isWorkspaceFile(candidate: ClientUploadSource | FileLocation): candidate is FileLocation {
        return 'kind' in candidate && candidate.kind === 'server-file';
    }

    $effect(() => {
        stagingError = '';
        rows = files.map((input) => {
            const candidate = 'kind' in input ? input : 'readChunk' in input ? input : browserUploadSource(input);
            const fileName = isWorkspaceFile(candidate)
                ? (candidate.reference.relativePath.split('/').at(-1) ?? candidate.displayName)
                : candidate.name;
            return {
                id: nextRowId++,
                candidate,
                fileName,
                sampleName: '',
                waveformNames: [],
                ...defaultAudioSamplerSettings,
                inspectionRevision: 0,
                progress: 0,
                status: 'waiting',
                error: '',
            };
        });
        untrack(() => {
            stagingPromise = stageFiles();
        });
    });

    onDestroy(() => {
        disposed = true;
        abortController.abort();
        void auditionController.dispose();
        if (!busy) void stagingPromise.finally(() => releaseUploads());
    });

    function replaceRow(id: number, update: Partial<AudioImportRow>): void {
        const index = rows.findIndex((row) => row.id === id);
        if (index >= 0) rows[index] = { ...rows[index], ...update };
    }

    async function stageOne(id: number): Promise<void> {
        const row = rows.find((candidate) => candidate.id === id);
        if (!row) return;
        try {
            let source: InputFileLocation;
            if (isWorkspaceFile(row.candidate)) {
                source = row.candidate;
                replaceRow(id, { source, status: 'checking' });
            } else {
                replaceRow(id, { status: 'uploading' });
                const upload = await transport.uploadClientFile(
                    row.candidate,
                    'AUDIO',
                    (sent, total) => replaceRow(id, { progress: total === 0 ? 0 : sent / total }),
                    abortController.signal,
                );
                source = upload;
                replaceRow(id, { source, upload, progress: 1, status: 'checking' });
            }
            const inspection = await transport.inspectAudio(source);
            replaceRow(id, {
                inspection,
                targetSampleRate: inspection.outputSampleRate,
                ...editableSamplerSettings(inspection),
                status: 'inspected',
            });
        } catch (error) {
            if (!abortController.signal.aborted) {
                replaceRow(id, { status: 'failed', error: error instanceof Error ? error.message : String(error) });
            }
        }
    }

    function editableSamplerSettings(inspection: AudioSourceInfo): Partial<AudioImportRow> {
        const defaults = inspection.samplerDefaults;
        return {
            rootKey: defaults.rootKey,
            fineTuneCents: defaults.fineTuneCents,
            keyLow: defaults.keyLow,
            keyHigh: defaults.keyHigh,
            velocityLow: defaults.velocityLow,
            velocityHigh: defaults.velocityHigh,
            loopMode: defaults.loopMode,
            loopStartFrame: defaults.loopStartFrame,
            loopLengthFrames: defaults.loopLengthFrames,
        };
    }

    async function stageFiles(): Promise<void> {
        if (rows.length === 0) return;
        batchStaging = true;
        try {
            audioImportCapabilities = await transport.audioImportCapabilities();
        } catch (error) {
            const message = error instanceof Error ? error.message : String(error);
            rows = rows.map((row) => ({ ...row, status: 'failed', error: message }));
            batchStaging = false;
            return;
        }
        const uploadCount = rows.filter((row) => !isWorkspaceFile(row.candidate)).length;
        if (uploadCount > audioImportCapabilities.maximumUploads) {
            stagingError = `This server can stage at most ${audioImportCapabilities.maximumUploads} local files at once; ${uploadCount} were selected.`;
            batchStaging = false;
            return;
        }
        const ids = rows.map((row) => row.id);
        const workers = Array.from({ length: Math.min(3, ids.length) }, async (_, worker) => {
            for (let index = worker; index < ids.length; index += 3) await stageOne(ids[index]);
        });
        await Promise.all(workers);
        if (disposed || abortController.signal.aborted) return;
        const usedSamples = new Set(existingSampleNames.map((name) => name.toLocaleLowerCase()));
        const usedWaveforms = new Set(existingWaveformNames.map((name) => name.toLocaleLowerCase()));
        rows = rows.map((row) => {
            if (row.status !== 'inspected' || !row.inspection) return row;
            if (!row.inspection.valid) return { ...row, status: 'ready' };
            return {
                ...row,
                ...defaultAudioImportNames(row.fileName, row.inspection, usedSamples, usedWaveforms),
                status: 'ready',
            };
        });
        batchStaging = false;
    }

    function validateRows(items: AudioImportRow[]): AudioImportValidation[] {
        const errors: AudioImportValidation[] = items.map(() => ({ message: '' }));
        const samples = new Set(existingSampleNames.map((name) => name.toLocaleLowerCase()));
        const waveforms = new Set(existingWaveformNames.map((name) => name.toLocaleLowerCase()));
        items.forEach((row, index) => {
            if (row.status === 'failed') {
                errors[index] = { message: row.error };
                return;
            }
            if (row.status !== 'ready' || !row.inspection) return;
            const admissionIssue = row.inspection.issues.find((issue) => issue.fatal !== false);
            if (!row.inspection.valid || admissionIssue) {
                errors[index] = { message: admissionIssue?.message ?? 'This audio file cannot be imported.' };
                return;
            }
            if (!validSamplerName(row.sampleName)) {
                errors[index] = {
                    message: 'Sample names must be 1-16 printable ASCII characters.',
                    field: 'sampleName',
                };
                return;
            }
            if (samples.has(row.sampleName.toLocaleLowerCase())) {
                errors[index] = {
                    message: `Sample name already exists: ${row.sampleName}`,
                    field: 'sampleName',
                    conflict: true,
                };
                return;
            }
            samples.add(row.sampleName.toLocaleLowerCase());
            if (row.waveformNames.length !== row.inspection.channels) {
                errors[index] = { message: 'Wave data channel names are incomplete.', field: 'waveformNames' };
                return;
            }
            for (const [waveformIndex, name] of row.waveformNames.entries()) {
                if (!validSamplerName(name)) {
                    errors[index] = {
                        message: 'Wave data names must be 1-16 printable ASCII characters.',
                        field: 'waveformNames',
                        waveformIndex,
                    };
                    return;
                }
                if (waveforms.has(name.toLocaleLowerCase())) {
                    errors[index] = {
                        message: `Wave data name already exists: ${name}`,
                        field: 'waveformNames',
                        waveformIndex,
                        conflict: true,
                    };
                    return;
                }
                waveforms.add(name.toLocaleLowerCase());
            }
            if (!Number.isInteger(row.rootKey) || row.rootKey < 0 || row.rootKey > 127) {
                errors[index] = { message: 'Root key must be between 0 and 127.', field: 'rootKey' };
                return;
            }
            if (!Number.isInteger(row.fineTuneCents) || row.fineTuneCents < -63 || row.fineTuneCents > 63) {
                errors[index] = { message: 'Fine tune must be between -63 and 63 cents.', field: 'fineTuneCents' };
                return;
            }
            if (
                !Number.isInteger(row.keyLow) ||
                !Number.isInteger(row.keyHigh) ||
                row.keyLow < 0 ||
                row.keyHigh > 127 ||
                row.keyLow > row.keyHigh
            ) {
                errors[index] = { message: 'Key range must be an ordered range from 0 to 127.', field: 'keyRange' };
                return;
            }
            if (
                !Number.isInteger(row.velocityLow) ||
                !Number.isInteger(row.velocityHigh) ||
                row.velocityLow < 0 ||
                row.velocityHigh > 127 ||
                row.velocityLow > row.velocityHigh
            ) {
                errors[index] = {
                    message: 'Velocity range must be an ordered range from 0 to 127.',
                    field: 'velocityRange',
                };
                return;
            }
            if (![1, 4].includes(row.loopMode)) {
                errors[index] = { message: 'Loop mode must be forward loop or one-shot.', field: 'loop' };
                return;
            }
            if (row.loopMode === 4 && (row.loopStartFrame !== 0 || row.loopLengthFrames !== 0)) {
                errors[index] = { message: 'One-shot imports cannot contain an active loop range.', field: 'loop' };
                return;
            }
            if (
                row.loopMode === 1 &&
                (!Number.isInteger(row.loopStartFrame) ||
                    !Number.isInteger(row.loopLengthFrames) ||
                    row.loopStartFrame < 0 ||
                    row.loopLengthFrames <= 0 ||
                    row.loopStartFrame + row.loopLengthFrames > row.inspection.projectedOutputFrameCount)
            ) {
                errors[index] = {
                    message: 'Forward loop must be non-empty and contained within the converted audio.',
                    field: 'loop',
                };
            }
        });
        return errors;
    }

    async function changeTargetSampleRate(row: AudioImportRow, targetSampleRate: number): Promise<void> {
        if (!row.source || !Number.isInteger(targetSampleRate) || row.targetSampleRate === targetSampleRate) return;
        auditionController.stop(row.id);
        const revision = row.inspectionRevision + 1;
        replaceRow(row.id, { targetSampleRate, inspectionRevision: revision, status: 'checking', error: '' });
        try {
            const inspection = await transport.inspectAudio(row.source, targetSampleRate);
            const current = rows.find((candidate) => candidate.id === row.id);
            if (!current || current.inspectionRevision !== revision || disposed) return;
            replaceRow(row.id, { inspection, ...editableSamplerSettings(inspection), status: 'ready' });
        } catch (error) {
            const current = rows.find((candidate) => candidate.id === row.id);
            if (!current || current.inspectionRevision !== revision || disposed) return;
            replaceRow(row.id, {
                status: 'failed',
                error: error instanceof Error ? error.message : String(error),
            });
        }
    }

    async function releaseUploads(): Promise<void> {
        const uploads = rows.flatMap((row) => (row.upload ? [row.upload] : []));
        await Promise.all(uploads.map((upload) => transport.releaseClientUpload(upload).catch(() => undefined)));
        rows = rows.map((row) => ({ ...row, upload: undefined }));
    }

    async function cancel(): Promise<void> {
        if (closeDisabled) return;
        abortController.abort();
        localBusy = true;
        await stagingPromise;
        await auditionController.dispose();
        await releaseUploads();
        oncancel();
    }

    async function removeRow(row: AudioImportRow): Promise<void> {
        if (busy || !['ready', 'failed'].includes(row.status)) return;
        auditionController.stop(row.id);
        replaceRow(row.id, { status: 'removing' });
        if (row.upload) await transport.releaseClientUpload(row.upload).catch(() => undefined);
        rows = rows.filter((candidate) => candidate.id !== row.id);
        if (rows.length === 0) {
            abortController.abort();
            oncancel();
        }
    }

    async function commit(): Promise<void> {
        if (!ready || busy) return;
        auditionController.stop();
        localBusy = true;
        committing = true;
        generalError = '';
        try {
            const items = rows.map((row) => ({
                source: row.source!,
                sampleName: row.sampleName,
                waveformNames: [...row.waveformNames],
                rootKey: row.rootKey,
                fineTuneCents: row.fineTuneCents,
                keyLow: row.keyLow,
                keyHigh: row.keyHigh,
                velocityLow: row.velocityLow,
                velocityHigh: row.velocityHigh,
                loopMode: row.loopMode,
                loopStartFrame: row.loopStartFrame,
                loopLengthFrames: row.loopLengthFrames,
                targetSampleRate: row.targetSampleRate!,
            }));
            const completed = await oncommit(
                items,
                {
                    sampleFormat,
                    grouping:
                        importMode === 'SAMPLE_BANK' ? { kind: 'SAMPLE_BANK', sampleBankName } : { kind: 'SAMPLES' },
                },
                rows.flatMap((row) => row.inspection?.issues.map((issue) => issue.message) ?? []),
            );
            if (completed || completion.isDone) {
                await releaseUploads();
            }
        } catch (error) {
            generalError = error instanceof Error ? error.message : String(error);
        } finally {
            committing = false;
            localBusy = false;
        }
    }

    async function recover(): Promise<void> {
        const completed = await completion.recover();
        if (completed || completion.isDone) {
            await releaseUploads();
        }
    }

    function updateRow(id: number, update: Partial<AudioImportRow>): void {
        if (
            'loopMode' in update ||
            'loopStartFrame' in update ||
            'loopLengthFrames' in update ||
            'targetSampleRate' in update
        ) {
            auditionController.stop(id);
        }
        replaceRow(id, update);
    }

    async function loadAuditionBlob(row: AudioImportRow): Promise<Blob> {
        if (isWorkspaceFile(row.candidate)) return (await transport.downloadFile(row.candidate)).blob;
        return row.candidate.readChunk(0, row.candidate.size);
    }

    function audition(row: AudioImportRow): void {
        if (auditionState.rowId === row.id && ['preparing', 'playing'].includes(auditionState.status)) {
            auditionController.stop(row.id);
            return;
        }
        if (!row.inspection || row.targetSampleRate === undefined) return;
        void auditionController.play({
            rowId: row.id,
            loadBlob: () => loadAuditionBlob(row),
            timeline: {
                frameCount: row.inspection!.projectedOutputFrameCount,
                sampleRate: row.targetSampleRate!,
                direction: 'FORWARD',
                looping: row.loopMode === 1,
                loopStartFrame: row.loopStartFrame,
                loopLengthFrames: row.loopLengthFrames,
            },
        });
    }

    $effect(() => {
        if (isDone && !closeDisabled) focusDialogCompletionCta(dialogEl);
    });
</script>

<div class="dialog-backdrop dialog-backdrop-raised" role="presentation">
    <div
        bind:this={dialogEl}
        class="dialog-shell dialog-shell-wide audio-import-dialog"
        role="dialog"
        aria-modal="true"
        aria-label="Import audio"
        aria-busy={localBusy || completion.busy}
        tabindex="-1"
        use:modal={{ onescape: () => void cancel() }}
    >
        <header class="dialog-header">
            <h2>Import audio</h2>
            <button
                class="icon-button"
                type="button"
                aria-label="Close"
                disabled={closeDisabled}
                onclick={() => void cancel()}
            >
                <Icon name="close" size={15} />
            </button>
        </header>
        <div class="audio-import-body" class:is-completed={isDone}>
            {#if isDone}
                <ExportCompletionPanel
                    completion={completion.displaySummary}
                    warningsLabel="Import warnings"
                    warningDetailsLabel="Import warning details"
                />
            {:else}
                {#if completion.busy}
                    <ExportProgressBar
                        phaseLabel={completion.progressLabel || 'Importing audio'}
                        percent={completion.progressPercent}
                        announcePhase={false}
                    />
                {/if}
                <AudioImportControls
                    bind:mode={importMode}
                    bind:sampleBankName
                    bind:sampleFormat
                    error={sampleBankError}
                    disabled={busy}
                    hasFiles={files.length > 0}
                    capacity={completion.capacity}
                    {destinationMode}
                    partitionIndex={destinationPartitionIndex}
                    volumeName={destinationVolumeName}
                    partitions={partitionOptions}
                    volumes={volumeOptions}
                    onmode={ondestinationmode}
                    onvolume={ondestinationvolume}
                    onpartition={ondestinationpartition}
                    onname={ondestinationname}
                />
                <AudioImportSummary {rows} capacity={completion.capacity} />
                {#if files.length === 0}
                    <ImportSourceChoice
                        label="Audio source"
                        heading="Choose audio files"
                        description="Choose audio files from a configured storage location or this computer."
                        workspaceDetail="Choose one or more files from a configured workspace"
                        computerDetail="Choose local audio files and upload them"
                        computerAvailable={onchooselocal !== undefined}
                        onchooseworkspace={() => onchooseworkspace?.()}
                        onchooselocal={() => onchooselocal?.()}
                    />
                {:else}
                    {#if stagingError}
                        <p class="dialog-error" role="alert">{stagingError}</p>
                    {:else}
                        {#if batchStaging && !completion.busy}
                            <ExportProgressBar
                                phaseLabel={`Inspecting ${inspectedCount} of ${rows.length} files`}
                                percent={Math.round((inspectedCount / Math.max(1, rows.length)) * 100)}
                                ariaLabel="Inspecting audio files"
                                announcePhase={false}
                            />
                        {/if}
                        <AudioImportRows
                            {rows}
                            {validationErrors}
                            capabilities={audioImportCapabilities}
                            {busy}
                            committing={validationLocked}
                            {completionStatus}
                            audition={auditionState}
                            onchangeTargetSampleRate={(row, rate) => void changeTargetSampleRate(row, rate)}
                            onupdate={updateRow}
                            onremove={(row) => void removeRow(row)}
                            onaudition={audition}
                        />
                    {/if}
                {/if}
                {#if generalError}<p class="dialog-error" role="alert">{generalError}</p>{/if}
            {/if}
        </div>
        <footer class="dialog-footer">
            <span
                class="dialog-footer-status"
                role="status"
                title={completion.capacity.message || completion.message || generalError}
                >{(completion.capacity.busy ? completion.capacity.message : '') ||
                    completion.message ||
                    generalError ||
                    (ready ? 'Ready to import' : files.length ? 'Checking audio files' : 'Choose audio files')}</span
            >
            {#if isDone}
                <button
                    class="primary-button"
                    type="button"
                    data-dialog-initial-focus=""
                    disabled={closeDisabled}
                    onclick={() => void cancel()}>Done</button
                >
            {:else}
                <button class="secondary-button" type="button" disabled={closeDisabled} onclick={() => void cancel()}
                    >{completion.phase === 'refresh-failed' ? 'Close' : 'Cancel'}</button
                >
                {#if completion.phase === 'refresh-failed' || completion.phase === 'unconfirmed' || completion.phase === 'checking' || completion.phase === 'refreshing'}
                    <button
                        class="primary-button"
                        type="button"
                        disabled={completion.busy || (completion.phase === 'unconfirmed' && !completion.canCheck)}
                        onclick={() => void recover()}
                        >{completion.phase === 'refresh-failed' || completion.phase === 'refreshing'
                            ? 'Refresh'
                            : 'Check status'}</button
                    >
                {:else if files.length > 0}
                    <button
                        class="primary-button"
                        type="button"
                        disabled={!ready || busy}
                        onclick={() => void commit()}
                    >
                        Import
                    </button>
                {/if}
            {/if}
        </footer>
    </div>
</div>

<style>
    .audio-import-dialog {
        width: min(1280px, calc(100% - 32px));
        max-width: none;
        max-height: min(720px, calc(100% - 48px));
    }
    .audio-import-body {
        container: audio-import / inline-size;
        min-height: 0;
        overflow: hidden;
        display: flex;
        flex-direction: column;
        padding: 12px;
        gap: 4px;
    }
    .audio-import-body.is-completed {
        overflow-y: auto;
    }
    @media (max-width: 900px) {
        .audio-import-dialog {
            width: calc(100% - 24px);
        }
    }
</style>
