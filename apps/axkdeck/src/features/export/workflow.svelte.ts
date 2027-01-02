import { jobProgressPercent, releaseExportRevealToken, runRevealExport } from '../../lib/exportCompletion';
import { selectLocalDirectoryExportDestination } from '../../lib/nativeDirectoryExports';
import { saveRetainedPackage, selectLocalPackageDestination } from '../../lib/nativePackages';
import { packageExportFilename } from '../../lib/packageExport';
import type { DirectoryRef, ImageLocation } from '../../lib/storageLocations';
import type {
    ImageSessionAudioExportDestination,
    ImageSessionAudioExportResult,
    ImageSessionAudioExportSelectionMode,
    ImageSessionPackageExportResult,
    ImageSessionSequenceExportDestination,
    ImageSessionSequenceExportResult,
    ImageTransport,
} from '../../lib/transport';
import type { PackageExportSelection } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import { exportSelectionLabel, imageSessionExportRoots } from './selection';
import {
    audioInspectionHasFatalIssues,
    buildAudioCompletion,
    buildPackageCompletion,
    buildSequenceCompletion,
    clearBusyWithError,
    initialAudioRequest,
    initialPackageRequest,
    initialSequenceRequest,
    isValidWavSelection,
    LocalDirectorySaveTracker,
    markCompleted,
    sequenceDirectoryName,
    sequenceSelectionLabel,
    withRevealError,
    type AudioExportDestinationFlow,
    type AudioExportRequest,
    type ExportCompanionRetry,
    type PackageExportDestination,
    type PackageExportRequest,
    type SequenceExportRequest,
} from './workflowHelpers';

export {
    audioInspectionHasFatalIssues,
    type AudioExportDestinationFlow,
    type AudioExportRequest,
    type ExportCompanionRetry,
    type PackageExportDestination,
    type PackageExportRequest,
    type SequenceExportRequest,
};

interface ExportWorkflowDependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    isDesktop: boolean;
    sessionId: () => number | null;
    imageLocation: () => ImageLocation | null;
    setStatus: (status: string) => void;
    requestCompanionDisks: (retry: ExportCompanionRetry) => void;
}

export class ExportWorkflow {
    packageRequest = $state<PackageExportRequest | null>(null);
    audioRequest = $state<AudioExportRequest | null>(null);
    sequenceRequest = $state<SequenceExportRequest | null>(null);
    private generation = 0;
    private audioGeneration = 0;
    private sequenceGeneration = 0;
    private readonly audioSaves = new LocalDirectorySaveTracker();
    private readonly sequenceSaves = new LocalDirectorySaveTracker();
    private lastPackageDirectory = $state<DirectoryRef | null>(null);
    private lastAudioDirectory = $state<DirectoryRef | null>(null);
    private lastSequenceDirectory = $state<DirectoryRef | null>(null);

    constructor(private readonly dependencies: ExportWorkflowDependencies) {}

    dispose(): void {
        this.audioSaves.dispose();
        this.sequenceSaves.dispose();
        releaseExportRevealToken(this.packageRequest?.completion?.revealToken);
        releaseExportRevealToken(this.audioRequest?.completion?.revealToken);
        releaseExportRevealToken(this.sequenceRequest?.completion?.revealToken);
        ++this.generation;
        ++this.audioGeneration;
        ++this.sequenceGeneration;
        this.audioRequest = null;
        this.packageRequest = null;
        this.sequenceRequest = null;
    }

    requestPackage(items: PackageExportSelection[]): void {
        releaseExportRevealToken(this.packageRequest?.completion?.revealToken);
        ++this.generation;
        this.packageRequest = initialPackageRequest(items);
    }

    closePackage(): void {
        if (this.packageRequest?.busy) return;
        releaseExportRevealToken(this.packageRequest?.completion?.revealToken);
        ++this.generation;
        this.packageRequest = null;
    }

    async revealPackage(): Promise<void> {
        await runRevealExport(this.packageRequest?.completion?.revealToken, (message) => {
            this.packageRequest = withRevealError(this.packageRequest, message);
        });
    }

    async runPackage(destination: PackageExportDestination, localDestination?: { candidateId: string }): Promise<void> {
        const request = this.packageRequest;
        const sessionId = this.dependencies.sessionId();
        if (!request || sessionId === null) return;
        const generation = this.generation;
        const exportLabel = exportSelectionLabel(request.items);
        this.packageRequest = {
            ...request,
            busy: true,
            progressLabel: 'Building package',
            progressPercent: null,
            completion: null,
            error: '',
        };
        this.dependencies.setStatus(`Exporting ${exportLabel}`);
        let retained: ImageSessionPackageExportResult['download'] = null;
        try {
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startImagePackageExport(
                        sessionId,
                        imageSessionExportRoots(request.items),
                        destination,
                    ),
                (update) => {
                    if (generation === this.generation && this.packageRequest && update.progress) {
                        this.packageRequest = {
                            ...this.packageRequest,
                            progressLabel: update.progress.label || this.packageRequest.progressLabel,
                            progressPercent: jobProgressPercent(update.progress),
                        };
                    }
                },
            );
            if (completed.status !== 'completed') {
                if (completed.errorCode === 'companion_disks_required') {
                    this.packageRequest = {
                        ...request,
                        busy: false,
                        progressLabel: '',
                        progressPercent: null,
                        completion: null,
                        error: '',
                    };
                    this.dependencies.requestCompanionDisks({
                        kind: 'package-export',
                        destination,
                        localDestination,
                    });
                    return;
                }
                throw new Error(completed.error ?? 'Package export did not complete');
            }
            const result = completed.result as ImageSessionPackageExportResult;
            retained = result.download;
            let revealToken: string | null = null;
            if (localDestination) {
                if (!retained) throw new Error('Package export did not provide a retained download');
                if (generation === this.generation && this.packageRequest) {
                    this.packageRequest = {
                        ...this.packageRequest,
                        progressLabel: 'Saving package file',
                        progressPercent: null,
                    };
                }
                const saved = await saveRetainedPackage(
                    localDestination.candidateId,
                    retained.contentPath,
                    retained.sizeBytes,
                );
                revealToken = saved?.revealToken ?? null;
            }
            if (generation !== this.generation) {
                releaseExportRevealToken(revealToken);
                return;
            }
            const { completion, statusMessage } = buildPackageCompletion(exportLabel, destination, result, revealToken);
            this.packageRequest = markCompleted(request, completion);
            this.dependencies.setStatus(statusMessage);
        } catch (error) {
            const message = userFacingMessage(error);
            this.dependencies.setStatus(message);
            if (this.packageRequest) {
                this.packageRequest = clearBusyWithError(this.packageRequest, message);
            }
        } finally {
            if (retained) await this.dependencies.transport.deleteRetainedPackage(retained).catch(() => undefined);
        }
    }

    async packageToWorkspace(): Promise<void> {
        const request = this.packageRequest;
        if (!request || request.busy) return;
        const generation = this.generation;
        const filename = packageExportFilename(request.items, this.dependencies.imageLocation());
        const selection = await this.dependencies.picker.chooseLocation(
            'save-file',
            'Export axklib package',
            [filename.slice(filename.lastIndexOf('.') + 1)],
            filename,
            {
                parentDialog: 'package-export',
                initialDirectory: this.lastPackageDirectory,
                ondirectorychange: (directory) => (this.lastPackageDirectory = directory),
            },
        );
        if (selection?.kind !== 'server-file' || generation !== this.generation || !this.packageRequest) return;
        await this.runPackage({ kind: 'WORKSPACE', output: selection.reference, overwrite: false });
    }

    async packageToComputer(closeOnCancel = false): Promise<void> {
        const request = this.packageRequest;
        if (!request || request.busy || !this.dependencies.isDesktop) return;
        const generation = this.generation;
        try {
            const destination = await selectLocalPackageDestination(
                packageExportFilename(request.items, this.dependencies.imageLocation()),
            );
            if (!destination) {
                if (closeOnCancel) this.closePackage();
                return;
            }
            if (generation !== this.generation || !this.packageRequest) return;
            await this.runPackage(
                { kind: 'DOWNLOAD', filename: destination.filename },
                { candidateId: destination.candidateId },
            );
        } catch (error) {
            if (!this.packageRequest) return;
            const message = userFacingMessage(error);
            this.packageRequest = { ...this.packageRequest, error: message };
            this.dependencies.setStatus(message);
        }
    }

    private async requestAudioSelection(
        items: PackageExportSelection[],
        selectionMode: ImageSessionAudioExportSelectionMode,
        destinationFlow: AudioExportDestinationFlow,
    ): Promise<void> {
        const sessionId = this.dependencies.sessionId();
        if (sessionId === null || items.length === 0) return;
        releaseExportRevealToken(this.audioRequest?.completion?.revealToken);
        const generation = ++this.audioGeneration;
        this.audioRequest = initialAudioRequest(items, selectionMode, destinationFlow);
        try {
            const inspection = await this.dependencies.transport.inspectImageAudioExport(
                sessionId,
                imageSessionExportRoots(items),
                selectionMode,
            );
            if (
                generation !== this.audioGeneration ||
                this.dependencies.sessionId() !== sessionId ||
                !this.audioRequest
            )
                return;
            this.audioRequest = {
                ...this.audioRequest,
                inspection,
                format: selectionMode === 'SELECTED_AUDIO_OBJECTS' || !inspection.sfzEligible ? 'WAV' : 'SFZ',
                loading: false,
            };
        } catch (error) {
            if (generation !== this.audioGeneration || !this.audioRequest) return;
            const message = userFacingMessage(error);
            this.audioRequest = { ...this.audioRequest, loading: false, error: message };
            this.dependencies.setStatus(message);
        }
    }

    async requestAudio(items: PackageExportSelection[]): Promise<void> {
        await this.requestAudioSelection(items, 'DEPENDENCY_CLOSURE', 'CHOOSER');
    }

    async requestAudioToComputer(items: PackageExportSelection[]): Promise<void> {
        await this.requestAudioSelection(items, 'DEPENDENCY_CLOSURE', 'DIRECT_COMPUTER');
    }

    private async requestWavSelection(
        items: PackageExportSelection[],
        destinationFlow: AudioExportDestinationFlow,
    ): Promise<void> {
        if (!isValidWavSelection(items)) {
            this.dependencies.setStatus('Export WAV requires only Samples or only Wave Data');
            return;
        }
        await this.requestAudioSelection(items, 'SELECTED_AUDIO_OBJECTS', destinationFlow);
    }

    async requestWav(items: PackageExportSelection[]): Promise<void> {
        await this.requestWavSelection(items, 'CHOOSER');
    }

    async requestWavToComputer(items: PackageExportSelection[]): Promise<void> {
        await this.requestWavSelection(items, 'DIRECT_COMPUTER');
    }

    async runAudio(
        destination: ImageSessionAudioExportDestination,
        format: 'SFZ' | 'WAV',
        localDestination?: { candidateId: string },
    ): Promise<void> {
        const request = this.audioRequest;
        const sessionId = this.dependencies.sessionId();
        if (!request?.inspection || sessionId === null || request.busy) return;
        const generation = this.audioGeneration;
        const label = exportSelectionLabel(request.items);
        this.audioRequest = {
            ...request,
            format,
            busy: true,
            jobId: null,
            progressLabel: 'Preparing audio export',
            progressPercent: null,
            completion: null,
            error: '',
        };
        this.dependencies.setStatus(`Exporting audio from ${label}`);
        let retained: ImageSessionAudioExportResult['download'] = null;
        try {
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startImageAudioExport(
                        sessionId,
                        imageSessionExportRoots(request.items),
                        request.selectionMode,
                        format,
                        destination,
                    ),
                (update) => {
                    if (generation === this.audioGeneration && this.audioRequest && update.progress) {
                        this.audioRequest = {
                            ...this.audioRequest,
                            progressLabel: update.progress.label || this.audioRequest.progressLabel,
                            progressPercent: jobProgressPercent(update.progress),
                        };
                    }
                },
                async (job) => {
                    if (generation !== this.audioGeneration || !this.audioRequest) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                        throw new Error('Audio export was superseded');
                    }
                    this.audioRequest = { ...this.audioRequest, jobId: job.jobId };
                },
            );
            if (completed.status === 'cancelled' || this.audioSaves.isCancelled(generation)) {
                if (generation === this.audioGeneration) this.audioRequest = null;
                this.dependencies.setStatus('Audio export cancelled');
                return;
            }
            if (completed.status !== 'completed') {
                if (completed.errorCode === 'companion_disks_required') {
                    this.audioRequest = {
                        ...request,
                        format,
                        busy: false,
                        jobId: null,
                        progressLabel: '',
                        progressPercent: null,
                        completion: null,
                        error: '',
                    };
                    this.dependencies.requestCompanionDisks({
                        kind: 'audio-export',
                        destination,
                        format,
                        localDestination,
                    });
                    return;
                }
                throw new Error(completed.error ?? 'Audio export did not complete');
            }
            const result = completed.result as ImageSessionAudioExportResult;
            retained = result.download;
            let revealToken: string | null = null;
            if (localDestination) {
                if (!retained) throw new Error('Audio export did not provide a retained download');
                if (generation === this.audioGeneration && this.audioRequest) {
                    this.audioRequest = {
                        ...this.audioRequest,
                        progressLabel: 'Saving exported files',
                        progressPercent: null,
                    };
                }
                revealToken = await this.audioSaves.save(localDestination.candidateId, generation, retained);
            }
            if (generation !== this.audioGeneration || this.audioSaves.isCancelled(generation)) {
                releaseExportRevealToken(revealToken);
                if (generation === this.audioGeneration && this.audioSaves.isCancelled(generation)) {
                    this.audioRequest = null;
                    this.dependencies.setStatus('Audio export cancelled');
                }
                return;
            }
            this.audioRequest = markCompleted(
                { ...request, format },
                buildAudioCompletion(label, format, destination, result, request.inspection, revealToken),
            );
            this.dependencies.setStatus(`Exported audio from ${label}`);
        } catch (error) {
            if (generation !== this.audioGeneration || !this.audioRequest) return;
            if (this.audioSaves.isCancelled(generation)) {
                this.audioRequest = null;
                this.dependencies.setStatus('Audio export cancelled');
                return;
            }
            const message = userFacingMessage(error);
            this.audioRequest = clearBusyWithError(this.audioRequest, message);
            this.dependencies.setStatus(message);
        } finally {
            if (retained) await this.dependencies.transport.deleteRetainedPackage(retained).catch(() => undefined);
        }
    }

    async audioToWorkspace(): Promise<void> {
        const request = this.audioRequest;
        if (!request?.inspection || request.busy) return;
        const generation = this.audioGeneration;
        const selection = await this.dependencies.picker.chooseLocation(
            'save-directory',
            request.selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'Export WAV' : 'Export SFZ',
            [],
            request.inspection.defaultDirectoryName,
            {
                parentDialog: 'audio-export',
                initialDirectory: this.lastAudioDirectory,
                ondirectorychange: (directory) => (this.lastAudioDirectory = directory),
                requireWritableDirectory: true,
            },
        );
        if (selection?.kind !== 'server-directory' || generation !== this.audioGeneration || !this.audioRequest) return;
        await this.runAudio({ kind: 'WORKSPACE', output: selection.reference }, this.audioRequest.format);
    }

    async audioToComputer(closeOnCancel = false): Promise<void> {
        const request = this.audioRequest;
        if (!request?.inspection || request.busy || !this.dependencies.isDesktop) return;
        const generation = this.audioGeneration;
        try {
            const destination = await selectLocalDirectoryExportDestination(
                request.inspection.defaultDirectoryName,
                request.selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'WAV' : 'SFZ',
            );
            if (!destination) {
                if (closeOnCancel) this.cancelAudio();
                return;
            }
            if (generation !== this.audioGeneration || !this.audioRequest) return;
            await this.runAudio(
                { kind: 'DOWNLOAD', directoryName: destination.directoryName },
                this.audioRequest.format,
                { candidateId: destination.candidateId },
            );
        } catch (error) {
            if (generation !== this.audioGeneration || !this.audioRequest) return;
            const message = userFacingMessage(error);
            this.audioRequest = { ...this.audioRequest, error: message };
            this.dependencies.setStatus(message);
        }
    }

    setAudioFormat(format: 'SFZ' | 'WAV'): void {
        if (this.audioRequest && !this.audioRequest.busy) {
            this.audioRequest = { ...this.audioRequest, format };
        }
    }

    cancelAudio(): void {
        const request = this.audioRequest;
        if (!request) return;
        if (request.busy) {
            this.audioSaves.cancel(this.audioGeneration);
            if (request.jobId === null) {
                ++this.audioGeneration;
                this.audioRequest = null;
                this.dependencies.setStatus('Cancelling audio export');
                return;
            }
            this.audioRequest = { ...request, progressLabel: 'Cancelling audio export' };
            void this.dependencies.jobs.cancel(request.jobId);
            return;
        }
        releaseExportRevealToken(request.completion?.revealToken);
        ++this.audioGeneration;
        this.audioRequest = null;
    }

    async revealAudio(): Promise<void> {
        await runRevealExport(this.audioRequest?.completion?.revealToken, (message) => {
            this.audioRequest = withRevealError(this.audioRequest, message);
        });
    }

    requestSequence(items: PackageExportSelection[]): void {
        if (items.length === 0 || items.some((item) => item.kind !== 'SEQU')) return;
        releaseExportRevealToken(this.sequenceRequest?.completion?.revealToken);
        ++this.sequenceGeneration;
        this.sequenceRequest = initialSequenceRequest(items);
    }

    async runSequence(
        destination: ImageSessionSequenceExportDestination,
        localDestination?: { candidateId: string },
    ): Promise<void> {
        const request = this.sequenceRequest;
        const sessionId = this.dependencies.sessionId();
        if (!request || sessionId === null || request.busy) return;
        const generation = this.sequenceGeneration;
        const label = sequenceSelectionLabel(request.items);
        this.sequenceRequest = {
            ...request,
            busy: true,
            jobId: null,
            progressLabel: 'Preparing MIDI export',
            progressPercent: null,
            completion: null,
            error: '',
        };
        this.dependencies.setStatus(`Exporting MIDI from ${label}`);
        let retained: ImageSessionSequenceExportResult['download'] = null;
        try {
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startImageSequenceExport(
                        sessionId,
                        request.items.map((item) => {
                            if (item.kind === 'VOLUME') throw new Error('MIDI export requires Sequence objects');
                            return item.objectId;
                        }),
                        destination,
                    ),
                (update) => {
                    if (generation === this.sequenceGeneration && this.sequenceRequest && update.progress) {
                        this.sequenceRequest = {
                            ...this.sequenceRequest,
                            progressLabel: update.progress.label || this.sequenceRequest.progressLabel,
                            progressPercent: jobProgressPercent(update.progress),
                        };
                    }
                },
                async (job) => {
                    if (generation !== this.sequenceGeneration || !this.sequenceRequest) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                        throw new Error('MIDI export was superseded');
                    }
                    this.sequenceRequest = { ...this.sequenceRequest, jobId: job.jobId };
                },
            );
            if (completed.status === 'cancelled' || this.sequenceSaves.isCancelled(generation)) {
                if (generation === this.sequenceGeneration) this.sequenceRequest = null;
                this.dependencies.setStatus('MIDI export cancelled');
                return;
            }
            if (completed.status !== 'completed') {
                throw new Error(completed.error ?? 'MIDI export did not complete');
            }
            const result = completed.result as ImageSessionSequenceExportResult;
            retained = result.download;
            let revealToken: string | null = null;
            if (localDestination) {
                if (!retained) throw new Error('MIDI export did not provide a retained download');
                if (generation === this.sequenceGeneration && this.sequenceRequest) {
                    this.sequenceRequest = {
                        ...this.sequenceRequest,
                        progressLabel: 'Saving MIDI files',
                        progressPercent: null,
                    };
                }
                revealToken = await this.sequenceSaves.save(localDestination.candidateId, generation, retained);
            }
            if (generation !== this.sequenceGeneration || this.sequenceSaves.isCancelled(generation)) {
                releaseExportRevealToken(revealToken);
                if (generation === this.sequenceGeneration && this.sequenceSaves.isCancelled(generation)) {
                    this.sequenceRequest = null;
                    this.dependencies.setStatus('MIDI export cancelled');
                }
                return;
            }
            this.sequenceRequest = markCompleted(request, buildSequenceCompletion(label, destination, revealToken));
            this.dependencies.setStatus(`Exported MIDI from ${label}`);
        } catch (error) {
            if (generation !== this.sequenceGeneration || !this.sequenceRequest) return;
            if (this.sequenceSaves.isCancelled(generation)) {
                this.sequenceRequest = null;
                this.dependencies.setStatus('MIDI export cancelled');
                return;
            }
            const message = userFacingMessage(error);
            this.sequenceRequest = clearBusyWithError(this.sequenceRequest, message);
            this.dependencies.setStatus(message);
        } finally {
            if (retained) await this.dependencies.transport.deleteRetainedPackage(retained).catch(() => undefined);
        }
    }

    async sequenceToWorkspace(): Promise<void> {
        const request = this.sequenceRequest;
        if (!request || request.busy) return;
        const generation = this.sequenceGeneration;
        const selection = await this.dependencies.picker.chooseLocation(
            'save-directory',
            'Export MIDI',
            [],
            sequenceDirectoryName(request.items),
            {
                parentDialog: 'sequence-export',
                initialDirectory: this.lastSequenceDirectory,
                ondirectorychange: (directory) => (this.lastSequenceDirectory = directory),
                requireWritableDirectory: true,
            },
        );
        if (selection?.kind !== 'server-directory' || generation !== this.sequenceGeneration || !this.sequenceRequest) {
            return;
        }
        await this.runSequence({ kind: 'WORKSPACE', output: selection.reference });
    }

    async sequenceToComputer(closeOnCancel = false): Promise<void> {
        const request = this.sequenceRequest;
        if (!request || request.busy || !this.dependencies.isDesktop) return;
        const generation = this.sequenceGeneration;
        try {
            const destination = await selectLocalDirectoryExportDestination(
                sequenceDirectoryName(request.items),
                'MIDI',
            );
            if (!destination) {
                if (closeOnCancel) this.cancelSequence();
                return;
            }
            if (generation !== this.sequenceGeneration || !this.sequenceRequest) return;
            await this.runSequence(
                { kind: 'DOWNLOAD', directoryName: destination.directoryName },
                { candidateId: destination.candidateId },
            );
        } catch (error) {
            if (generation !== this.sequenceGeneration || !this.sequenceRequest) return;
            const message = userFacingMessage(error);
            this.sequenceRequest = { ...this.sequenceRequest, error: message };
            this.dependencies.setStatus(message);
        }
    }

    cancelSequence(): void {
        const request = this.sequenceRequest;
        if (!request) return;
        if (request.busy) {
            this.sequenceSaves.cancel(this.sequenceGeneration);
            if (request.jobId === null) {
                ++this.sequenceGeneration;
                this.sequenceRequest = null;
                this.dependencies.setStatus('Cancelling MIDI export');
                return;
            }
            this.sequenceRequest = { ...request, progressLabel: 'Cancelling MIDI export' };
            void this.dependencies.jobs.cancel(request.jobId);
            return;
        }
        releaseExportRevealToken(request.completion?.revealToken);
        ++this.sequenceGeneration;
        this.sequenceRequest = null;
    }

    async revealSequence(): Promise<void> {
        await runRevealExport(this.sequenceRequest?.completion?.revealToken, (message) => {
            this.sequenceRequest = withRevealError(this.sequenceRequest, message);
        });
    }
}
