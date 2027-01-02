import type {
    ConvertWithMossExportDestination,
    ConvertWithMossExportResult,
    ConvertWithMossFormatDescriptor,
    ImageSessionConvertWithMossExportRoot,
} from '../../lib/convertWithMoss';
import { releaseExportRevealToken, runRevealExport, type ExportCompletionState } from '../../lib/exportCompletion';
import {
    cancelRetainedDirectoryExport,
    saveRetainedDirectoryExport,
    selectLocalDirectoryExportDestination,
} from '../../lib/nativeDirectoryExports';
import type { DirectoryLocation, DirectoryRef } from '../../lib/storageLocations';
import { mergeJobConsoleOutput, type JobOutputLine } from '../../lib/jobOutput';
import type { ImageTransport, OpenedImage } from '../../lib/transport';
import type { DiskTreeItem, PackageExportObject } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';

type ExportSourceSnapshot = Pick<OpenedImage, 'sessionId' | 'documentId' | 'revision'>;

export interface ConvertWithMossExportSession {
    format: ConvertWithMossFormatDescriptor;
    sourceLabel: string;
    suggestedName: string;
    roots: ImageSessionConvertWithMossExportRoot[];
    sourceSnapshot: ExportSourceSnapshot;
    phase: 'choosing-destination' | 'running' | 'completed' | 'error';
    lastDestination: ConvertWithMossExportDestination | null;
    jobId: number | null;
    cancelling: boolean;
    percent: number;
    phaseLabel: string;
    detailLabel: string;
    consoleLines: readonly JobOutputLine[];
    consoleTruncated: boolean;
    completion: ExportCompletionState | null;
    error: string;
}

interface Dependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    isDesktop: boolean;
    session: () => ExportSourceSnapshot | null;
    setStatus: (status: string) => void;
}

function sanitizeSuggestedName(raw: string, fallback: string): string {
    const cleaned = raw.trim().replace(/[\\/:*?"<>|]+/g, '_');
    return cleaned || fallback;
}

export class ConvertWithMossExportWorkflow {
    request = $state<ConvertWithMossExportSession | null>(null);
    private generation = 0;
    private lastDirectory = $state<DirectoryRef | null>(null);
    private nativeCandidateId: string | null = null;

    constructor(private readonly dependencies: Dependencies) {}

    private releaseNativeCandidate(): void {
        if (!this.nativeCandidateId) return;
        const id = this.nativeCandidateId;
        this.nativeCandidateId = null;
        void cancelRetainedDirectoryExport(id).catch(() => undefined);
    }

    async startForTreeItem(format: ConvertWithMossFormatDescriptor, item: DiskTreeItem): Promise<void> {
        if (item.kind !== 'partition' && item.kind !== 'volume') return;
        const root: ImageSessionConvertWithMossExportRoot =
            item.kind === 'partition'
                ? { kind: 'PARTITION', contentId: item.id }
                : { kind: 'VOLUME', contentId: item.id };
        await this.begin(format, item.name, sanitizeSuggestedName(item.name, 'Export'), [root]);
    }

    async startForObjects(format: ConvertWithMossFormatDescriptor, objects: PackageExportObject[]): Promise<void> {
        if (objects.length === 0) return;
        const roots: ImageSessionConvertWithMossExportRoot[] = objects.map((obj) => ({
            kind: obj.kind,
            objectId: obj.objectId,
        }));
        const label = objects.length === 1 ? objects[0]!.name : `${objects.length} selected objects`;
        const suggested = sanitizeSuggestedName(
            objects.length === 1 ? objects[0]!.name : `${objects[0]!.name} and others`,
            'Export',
        );
        await this.begin(format, label, suggested, roots);
    }

    private async begin(
        format: ConvertWithMossFormatDescriptor,
        sourceLabel: string,
        suggestedName: string,
        roots: ImageSessionConvertWithMossExportRoot[],
    ): Promise<void> {
        this.dispose();
        const snapshot = this.dependencies.session();
        if (!snapshot?.documentId) return;
        const generation = ++this.generation;
        this.request = {
            format,
            sourceLabel,
            suggestedName,
            roots,
            sourceSnapshot: { ...snapshot },
            phase: 'choosing-destination',
            lastDestination: null,
            jobId: null,
            cancelling: false,
            percent: 0,
            phaseLabel: '',
            detailLabel: '',
            consoleLines: [],
            consoleTruncated: false,
            completion: null,
            error: '',
        };

        if (this.dependencies.isDesktop && this.dependencies.transport.connectionMode === 'local') {
            await this.chooseLocalComputer(generation);
            return;
        }
        if (!this.dependencies.isDesktop) {
            await this.chooseWorkspace(generation);
        }
        // Desktop + remote remains on 'choosing-destination' so the user can pick Storage location vs This computer.
    }

    async chooseWorkspace(expectedGeneration = this.generation): Promise<void> {
        const request = this.request;
        if (!request || request.phase === 'running' || expectedGeneration !== this.generation) return;
        const selected = await this.dependencies.picker.chooseLocation(
            'save-directory',
            `Export to ${request.format.label}`,
            [],
            request.suggestedName,
            {
                parentDialog: 'convert-with-moss-export',
                requireWritableDirectory: true,
                initialDirectory: this.lastDirectory,
                ondirectorychange: (directory) => (this.lastDirectory = directory),
            },
        );
        if (expectedGeneration !== this.generation || !this.request) return;
        if (!selected || selected.kind !== 'server-directory') {
            if (!this.dependencies.isDesktop || this.dependencies.transport.connectionMode === 'local') {
                this.request = null;
            }
            return;
        }
        const destination: ConvertWithMossExportDestination = {
            kind: 'WORKSPACE',
            output: (selected as DirectoryLocation).reference,
            overwrite: false,
        };
        await this.execute(destination, null, expectedGeneration);
    }

    async chooseLocalComputer(expectedGeneration = this.generation): Promise<void> {
        const request = this.request;
        if (
            !request ||
            request.phase === 'running' ||
            !this.dependencies.isDesktop ||
            expectedGeneration !== this.generation
        )
            return;
        try {
            const picked = await selectLocalDirectoryExportDestination(request.suggestedName, 'ConvertWithMoss');
            if (expectedGeneration !== this.generation || !this.request) {
                if (picked) void cancelRetainedDirectoryExport(picked.candidateId).catch(() => undefined);
                return;
            }
            if (!picked) {
                if (this.dependencies.transport.connectionMode === 'local') this.request = null;
                return;
            }
            this.nativeCandidateId = picked.candidateId;
            await this.execute(
                { kind: 'DOWNLOAD', directoryName: picked.directoryName },
                picked.candidateId,
                expectedGeneration,
            );
        } catch (reason) {
            if (expectedGeneration !== this.generation || !this.request) return;
            const message = userFacingMessage(reason);
            this.request = { ...this.request, phase: 'error', error: message };
            this.dependencies.setStatus(message);
        }
    }

    async retry(): Promise<void> {
        const request = this.request;
        if (!request || request.phase === 'running') return;
        const generation = ++this.generation;
        if (request.lastDestination?.kind === 'WORKSPACE') {
            await this.execute(request.lastDestination, null, generation);
            return;
        }
        if (this.dependencies.isDesktop && this.dependencies.transport.connectionMode === 'local') {
            await this.chooseLocalComputer(generation);
            return;
        }
        if (!this.dependencies.isDesktop) {
            await this.chooseWorkspace(generation);
            return;
        }
        this.request = { ...request, phase: 'choosing-destination', error: '' };
    }

    private async execute(
        destination: ConvertWithMossExportDestination,
        localCandidateId: string | null,
        generation: number,
    ): Promise<void> {
        const request = this.request;
        if (!request || generation !== this.generation) return;
        const currentSession = this.dependencies.session();
        if (
            !currentSession ||
            currentSession.sessionId !== request.sourceSnapshot.sessionId ||
            currentSession.documentId !== request.sourceSnapshot.documentId ||
            currentSession.revision !== request.sourceSnapshot.revision
        ) {
            this.releaseNativeCandidate();
            this.request = null;
            this.dependencies.setStatus('The export source changed. Start the export again.');
            return;
        }
        this.request = {
            ...request,
            phase: 'running',
            lastDestination: destination,
            jobId: null,
            cancelling: false,
            percent: 0,
            phaseLabel: 'Building temporary A-Series image',
            detailLabel: request.sourceLabel,
            consoleLines: [],
            consoleTruncated: false,
            completion: null,
            error: '',
        };
        this.dependencies.setStatus(`Exporting ${request.sourceLabel} to ${request.format.label}…`);

        let retainedDownload: ConvertWithMossExportResult['download'] = null;
        try {
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startImageConvertWithMossExport(
                        currentSession.sessionId,
                        request.format.id,
                        request.roots,
                        destination,
                    ),
                (update) => {
                    if (generation !== this.generation || !this.request) return;
                    const consoleState = mergeJobConsoleOutput(
                        { lines: this.request.consoleLines, truncated: this.request.consoleTruncated },
                        update,
                    );
                    if (update.progress) {
                        const total = update.progress.total && update.progress.total > 0 ? update.progress.total : 100;
                        const pct = Math.max(0, Math.min(100, Math.round((update.progress.completed / total) * 100)));
                        this.request = {
                            ...this.request,
                            percent: pct,
                            phaseLabel:
                                pct < 20
                                    ? 'Building temporary A-Series image'
                                    : pct < 90
                                      ? `Exporting to ${request.format.label} with ConvertWithMoss`
                                      : 'Publishing exported files',
                            detailLabel: update.progress.label || this.request.detailLabel,
                            consoleLines: consoleState.lines,
                            consoleTruncated: consoleState.truncated,
                        };
                        if (update.progress.label) this.dependencies.setStatus(update.progress.label);
                    } else if (
                        consoleState.lines !== this.request.consoleLines ||
                        consoleState.truncated !== this.request.consoleTruncated
                    ) {
                        this.request = {
                            ...this.request,
                            consoleLines: consoleState.lines,
                            consoleTruncated: consoleState.truncated,
                        };
                    }
                },
                async (job) => {
                    if (generation !== this.generation || !this.request) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                        throw new Error('ConvertWithMoss export was superseded');
                    }
                    this.request = { ...this.request, jobId: job.jobId };
                    if (this.request.cancelling) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                    }
                },
            );
            const result =
                completed.status === 'completed'
                    ? (completed.result as ConvertWithMossExportResult | undefined)
                    : undefined;
            retainedDownload = result?.download ?? null;
            if (generation !== this.generation) return;
            if (this.request) {
                const finalConsole = mergeJobConsoleOutput(
                    { lines: this.request.consoleLines, truncated: this.request.consoleTruncated },
                    completed,
                );
                if (
                    finalConsole.lines !== this.request.consoleLines ||
                    finalConsole.truncated !== this.request.consoleTruncated
                ) {
                    this.request = {
                        ...this.request,
                        consoleLines: finalConsole.lines,
                        consoleTruncated: finalConsole.truncated,
                    };
                }
            }
            if (completed.status === 'cancelled') {
                this.releaseNativeCandidate();
                this.request = null;
                this.dependencies.setStatus('ConvertWithMoss export cancelled');
                return;
            }
            if (!result) {
                throw new Error(completed.error ?? 'ConvertWithMoss export did not complete.');
            }
            let revealToken: string | null = null;
            if (localCandidateId) {
                if (!retainedDownload) {
                    throw new Error('ConvertWithMoss export did not return a downloadable archive.');
                }
                if (this.request) {
                    this.request = {
                        ...this.request,
                        percent: 95,
                        phaseLabel: 'Saving exported files',
                    };
                }
                try {
                    const saved = await saveRetainedDirectoryExport(
                        localCandidateId,
                        retainedDownload.contentPath,
                        retainedDownload.sizeBytes,
                    );
                    revealToken = saved?.revealToken ?? null;
                } finally {
                    if (this.nativeCandidateId === localCandidateId) this.nativeCandidateId = null;
                }
                if (generation !== this.generation) {
                    releaseExportRevealToken(revealToken);
                    return;
                }
            }
            const fileNoun = result.fileCount === 1 ? 'file' : 'files';
            const destinationLabel =
                destination.kind === 'DOWNLOAD' ? destination.directoryName : destination.output.relativePath;
            if (this.request) {
                this.request = {
                    ...this.request,
                    phase: 'completed',
                    jobId: null,
                    cancelling: false,
                    percent: 100,
                    phaseLabel: 'Export complete',
                    error: '',
                    completion: {
                        headline: 'Export complete',
                        detail: `Exported ${result.fileCount} ${fileNoun} to ${request.format.label}.`,
                        rows: [
                            { label: 'Source', value: request.sourceLabel },
                            { label: 'Format', value: request.format.label },
                            { label: 'Destination', value: destinationLabel, mono: true },
                        ],
                        warnings: result.warnings ?? [],
                        revealToken,
                        revealKind: revealToken ? 'directory' : null,
                        revealError: '',
                    },
                };
            }
            this.dependencies.setStatus(`Exported ${result.fileCount} ${fileNoun} to ${request.format.label}`);
        } catch (reason) {
            this.releaseNativeCandidate();
            if (generation !== this.generation || !this.request) return;
            const message = userFacingMessage(reason);
            this.request = {
                ...this.request,
                phase: 'error',
                jobId: null,
                cancelling: false,
                error: message,
            };
            this.dependencies.setStatus(message);
        } finally {
            if (retainedDownload) {
                await this.dependencies.transport.deleteRetainedPackage(retainedDownload).catch(() => undefined);
            }
        }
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

    async cancel(): Promise<void> {
        const request = this.request;
        if (!request) return;
        if (request.phase === 'running') {
            if (request.cancelling) return;
            this.request = { ...request, cancelling: true, phaseLabel: 'Cancelling ConvertWithMoss…' };
            this.releaseNativeCandidate();
            if (request.jobId !== null) {
                await this.dependencies.jobs.cancel(request.jobId).catch(() => undefined);
            }
            return;
        }
        releaseExportRevealToken(request.completion?.revealToken);
        this.releaseNativeCandidate();
        ++this.generation;
        this.request = null;
    }

    dispose(): void {
        const activeJobId = this.request?.phase === 'running' ? this.request.jobId : null;
        releaseExportRevealToken(this.request?.completion?.revealToken);
        this.releaseNativeCandidate();
        ++this.generation;
        this.request = null;
        if (activeJobId !== null) {
            void this.dependencies.jobs.cancel(activeJobId).catch(() => undefined);
        }
    }
}
