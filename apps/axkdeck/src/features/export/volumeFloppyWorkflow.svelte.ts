import {
    jobProgressPercent,
    releaseExportRevealToken,
    runRevealExport,
    type ExportCompletionState,
} from '../../lib/exportCompletion';
import { selectLocalDirectoryExportDestination } from '../../lib/nativeDirectoryExports';
import type { DirectoryRef } from '../../lib/storageLocations';
import type {
    ImageSessionVolumeFloppyExportDestination,
    ImageSessionVolumeFloppyExportInspection,
    ImageSessionVolumeFloppyExportResult,
    ImageTransport,
} from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import { LocalDirectorySaveTracker } from './workflowHelpers';

export type VolumeFloppyExportDestinationFlow = 'CHOOSER' | 'DIRECT_COMPUTER';

export interface VolumeFloppyExportRequest {
    scope: DiskTreeItem;
    destinationFlow: VolumeFloppyExportDestinationFlow;
    inspection: ImageSessionVolumeFloppyExportInspection | null;
    loading: boolean;
    busy: boolean;
    jobId: number | null;
    progressLabel: string;
    progressPercent: number | null;
    completion: ExportCompletionState | null;
    error: string;
}

interface Dependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    isDesktop: boolean;
    sessionId: () => number | null;
    setStatus: (status: string) => void;
}

export class VolumeFloppyExportWorkflow {
    request = $state<VolumeFloppyExportRequest | null>(null);
    private generation = 0;
    private readonly localSaves = new LocalDirectorySaveTracker();
    private lastDirectory = $state<DirectoryRef | null>(null);

    constructor(private readonly dependencies: Dependencies) {}

    dispose(): void {
        this.localSaves.dispose();
        releaseExportRevealToken(this.request?.completion?.revealToken);
        ++this.generation;
        this.request = null;
    }

    async reveal(): Promise<void> {
        const token = this.request?.completion?.revealToken;
        await runRevealExport(token, (message) => {
            if (this.request?.completion) {
                this.request = {
                    ...this.request,
                    completion: { ...this.request.completion, revealError: message },
                };
            }
        });
    }

    async open(scope: DiskTreeItem, destinationFlow: VolumeFloppyExportDestinationFlow = 'CHOOSER'): Promise<void> {
        const sessionId = this.dependencies.sessionId();
        if (sessionId === null || scope.kind !== 'partition') return;
        releaseExportRevealToken(this.request?.completion?.revealToken);
        const generation = ++this.generation;
        this.request = {
            scope,
            destinationFlow,
            inspection: null,
            loading: true,
            busy: false,
            jobId: null,
            progressLabel: '',
            progressPercent: null,
            completion: null,
            error: '',
        };
        try {
            const inspection = await this.dependencies.transport.inspectImageVolumeFloppyExport(sessionId, scope.id);
            if (generation !== this.generation || this.dependencies.sessionId() !== sessionId || !this.request) return;
            this.request = { ...this.request, inspection, loading: false };
        } catch (error) {
            if (generation !== this.generation || !this.request) return;
            if (this.localSaves.isCancelled(generation)) {
                this.request = null;
                this.dependencies.setStatus('Volume floppy export cancelled');
                return;
            }
            const message = userFacingMessage(error);
            this.request = { ...this.request, loading: false, error: message };
            this.dependencies.setStatus(message);
        }
    }

    async run(
        destination: ImageSessionVolumeFloppyExportDestination,
        localDestination?: { candidateId: string },
    ): Promise<void> {
        const request = this.request;
        const sessionId = this.dependencies.sessionId();
        if (!request?.inspection || request.busy || request.inspection.exportableCount === 0 || sessionId === null) {
            return;
        }
        const generation = this.generation;
        this.request = {
            ...request,
            busy: true,
            jobId: null,
            progressLabel: 'Building floppy sets',
            progressPercent: null,
            completion: null,
            error: '',
        };
        this.dependencies.setStatus(`Exporting volumes from ${request.inspection.scopeName} to floppy sets`);
        let retained: ImageSessionVolumeFloppyExportResult['download'] = null;
        try {
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startImageVolumeFloppyExport(sessionId, request.scope.id, destination),
                (update) => {
                    if (generation === this.generation && this.request && update.progress) {
                        this.request = {
                            ...this.request,
                            progressLabel: update.progress.label || this.request.progressLabel,
                            progressPercent: jobProgressPercent(update.progress),
                        };
                    }
                },
                async (job) => {
                    if (generation !== this.generation || !this.request) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                        throw new Error('Volume floppy export was superseded');
                    }
                    this.request = { ...this.request, jobId: job.jobId };
                },
            );
            if (completed.status === 'cancelled' || this.localSaves.isCancelled(generation)) {
                if (generation === this.generation) this.request = null;
                this.dependencies.setStatus('Volume floppy export cancelled');
                return;
            }
            if (completed.status !== 'completed') {
                throw new Error(completed.error ?? 'Volume floppy export did not complete');
            }
            const result = completed.result as ImageSessionVolumeFloppyExportResult;
            retained = result.download;
            let revealToken: string | null = null;
            if (localDestination) {
                if (!retained) throw new Error('Volume floppy export did not provide a retained download');
                if (generation === this.generation && this.request) {
                    this.request = {
                        ...this.request,
                        progressLabel: 'Saving floppy sets',
                        progressPercent: null,
                    };
                }
                revealToken = await this.localSaves.save(localDestination.candidateId, generation, retained);
            }
            if (generation !== this.generation || this.localSaves.isCancelled(generation)) {
                releaseExportRevealToken(revealToken);
                if (generation === this.generation && this.localSaves.isCancelled(generation)) {
                    this.request = null;
                    this.dependencies.setStatus('Volume floppy export cancelled');
                }
                return;
            }
            const exceptions = result.failedCount + result.skippedCount + result.blockedCount;
            const volumeLabel = `${result.exportedCount} ${result.exportedCount === 1 ? 'volume' : 'volumes'}`;
            const diskLabel = `${result.floppyImageCount} floppy ${result.floppyImageCount === 1 ? 'image' : 'images'}`;
            const destinationLabel =
                destination.kind === 'DOWNLOAD' ? destination.directoryName : destination.output.relativePath;
            this.request = {
                ...request,
                busy: false,
                jobId: null,
                progressLabel: '',
                progressPercent: 100,
                error: '',
                completion: {
                    headline: 'Floppy sets exported',
                    detail: `Exported ${volumeLabel} to ${diskLabel} in ${destinationLabel}.`,
                    rows: [
                        { label: 'Scope', value: request.inspection.scopeName },
                        { label: 'Destination', value: destinationLabel, mono: true },
                    ],
                    warnings:
                        exceptions > 0
                            ? [
                                  `${exceptions} ${exceptions === 1 ? 'volume exception was' : 'volume exceptions were'} recorded in the export report.`,
                              ]
                            : [],
                    revealToken,
                    revealKind: revealToken ? 'directory' : null,
                    revealError: '',
                },
            };
            this.dependencies.setStatus(
                exceptions === 0
                    ? `Exported ${volumeLabel} to ${diskLabel}`
                    : `Exported ${volumeLabel} to ${diskLabel}; ${exceptions} recorded in the report`,
            );
        } catch (error) {
            if (generation !== this.generation || !this.request) return;
            if (this.localSaves.isCancelled(generation)) {
                this.request = null;
                this.dependencies.setStatus('Volume floppy export cancelled');
                return;
            }
            const message = userFacingMessage(error);
            this.request = {
                ...this.request,
                busy: false,
                jobId: null,
                progressLabel: '',
                progressPercent: null,
                error: message,
            };
            this.dependencies.setStatus(message);
        } finally {
            if (retained) await this.dependencies.transport.deleteRetainedPackage(retained).catch(() => undefined);
        }
    }

    async toWorkspace(): Promise<void> {
        const request = this.request;
        if (!request?.inspection || request.busy || request.inspection.exportableCount === 0) return;
        const generation = this.generation;
        const selection = await this.dependencies.picker.chooseLocation(
            'save-directory',
            'Export volumes to floppies',
            [],
            request.inspection.defaultDirectoryName,
            {
                parentDialog: 'volume-floppy-export',
                initialDirectory: this.lastDirectory,
                ondirectorychange: (directory) => (this.lastDirectory = directory),
                requireWritableDirectory: true,
            },
        );
        if (selection?.kind !== 'server-directory' || generation !== this.generation || !this.request) return;
        await this.run({ kind: 'WORKSPACE', output: selection.reference });
    }

    async toComputer(closeOnCancel = false): Promise<void> {
        const request = this.request;
        if (
            !request?.inspection ||
            request.busy ||
            request.inspection.exportableCount === 0 ||
            !this.dependencies.isDesktop
        ) {
            return;
        }
        const generation = this.generation;
        try {
            const destination = await selectLocalDirectoryExportDestination(
                request.inspection.defaultDirectoryName,
                'Floppies',
            );
            if (!destination) {
                if (closeOnCancel) this.cancel();
                return;
            }
            if (generation !== this.generation || !this.request) return;
            await this.run(
                { kind: 'DOWNLOAD', directoryName: destination.directoryName },
                { candidateId: destination.candidateId },
            );
        } catch (error) {
            if (generation !== this.generation || !this.request) return;
            if (this.localSaves.isCancelled(generation)) {
                this.request = null;
                this.dependencies.setStatus('Volume floppy export cancelled');
                return;
            }
            const message = userFacingMessage(error);
            this.request = { ...this.request, error: message };
            this.dependencies.setStatus(message);
        }
    }

    cancel(): void {
        const request = this.request;
        if (!request) return;
        if (request.busy && request.jobId !== null) {
            this.localSaves.cancel(this.generation);
            this.request = { ...request, progressLabel: 'Cancelling volume floppy export' };
            void this.dependencies.jobs.cancel(request.jobId);
            return;
        }
        releaseExportRevealToken(request.completion?.revealToken);
        ++this.generation;
        this.request = null;
    }
}
