import {
    deriveConvertWithMossLibraryName,
    type ConvertWithMossFormatDescriptor,
    type ConvertWithMossImportResult,
    type ConvertWithMossImportSource,
    type ConvertWithMossSampleOutput,
} from '../../lib/convertWithMoss';
import { mergeJobConsoleOutput, type JobOutputLine } from '../../lib/jobOutput';
import {
    selectLocalConvertWithMossImportFiles,
    selectLocalConvertWithMossImportFolder,
    startLocalConvertWithMossImport,
    type LocalConvertWithMossImportCandidate,
} from '../../lib/nativeConvertWithMoss';
import type { DirectoryLocation, FileLocation } from '../../lib/storageLocations';
import type { ImageTransport, JobState } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import type { PackageBatchImportWorkflow } from './packageBatchWorkflow.svelte';

export interface ConvertWithMossImportSession {
    format: ConvertWithMossFormatDescriptor;
    target: DiskTreeItem | null;
    targetLabel: string;
    phase: 'prompt' | 'running' | 'error';
    localCandidate: LocalConvertWithMossImportCandidate | null;
    workspaceFile: FileLocation | null;
    workspaceDirectory: DirectoryLocation | null;
    sampleOutput: ConvertWithMossSampleOutput;
    libraryName: string;
    libraryNameAutoFilled: boolean;
    jobId: number | null;
    cancelling: boolean;
    percent: number;
    phaseLabel: string;
    detailLabel: string;
    consoleLines: readonly JobOutputLine[];
    consoleTruncated: boolean;
    stagingCleanedUp: boolean;
    error: string;
}

interface Dependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    packageBatchImport: PackageBatchImportWorkflow;
    isDesktop: boolean;
    setStatus: (status: string) => void;
}

export class ConvertWithMossImportWorkflow {
    request = $state<ConvertWithMossImportSession | null>(null);
    private generation = 0;

    constructor(private readonly dependencies: Dependencies) {}

    private get useNativeLocalPicker(): boolean {
        return this.dependencies.isDesktop && this.dependencies.transport.connectionMode === 'local';
    }

    selectedSourceLabel(): string {
        const request = this.request;
        if (!request) return '';
        if (request.localCandidate) {
            return request.localCandidate.isDirectory
                ? `${request.localCandidate.displayName} (folder)`
                : request.localCandidate.entryCount > 1
                  ? `${request.localCandidate.displayName} (${request.localCandidate.entryCount} files)`
                  : request.localCandidate.displayName;
        }
        if (request.workspaceDirectory) return `${request.workspaceDirectory.displayName} (folder)`;
        if (request.workspaceFile) return request.workspaceFile.displayName;
        return '';
    }

    hasSource(): boolean {
        const request = this.request;
        return Boolean(request && (request.localCandidate || request.workspaceFile || request.workspaceDirectory));
    }

    open(format: ConvertWithMossFormatDescriptor, target: DiskTreeItem | null, targetLabel: string): void {
        this.dispose();
        this.request = {
            format,
            target,
            targetLabel,
            phase: 'prompt',
            localCandidate: null,
            workspaceFile: null,
            workspaceDirectory: null,
            sampleOutput: 'STEREO',
            libraryName: '',
            libraryNameAutoFilled: false,
            jobId: null,
            cancelling: false,
            percent: 0,
            phaseLabel: '',
            detailLabel: '',
            consoleLines: [],
            consoleTruncated: false,
            stagingCleanedUp: true,
            error: '',
        };
    }

    setSampleOutput(value: ConvertWithMossSampleOutput): void {
        if (!this.request || this.request.phase === 'running') return;
        this.request = { ...this.request, sampleOutput: value, error: '' };
    }

    setLibraryName(value: string): void {
        if (!this.request || this.request.phase === 'running') return;
        this.request = {
            ...this.request,
            libraryName: value.slice(0, 64),
            libraryNameAutoFilled: false,
            error: '',
        };
    }

    private applyDerivedLibraryName(
        current: ConvertWithMossImportSession,
        sourceName: string,
        isDirectory: boolean,
    ): Pick<ConvertWithMossImportSession, 'libraryName' | 'libraryNameAutoFilled'> {
        if (current.libraryName.trim().length > 0 && !current.libraryNameAutoFilled) {
            return { libraryName: current.libraryName, libraryNameAutoFilled: false };
        }
        const derived = deriveConvertWithMossLibraryName(sourceName, isDirectory);
        return { libraryName: derived, libraryNameAutoFilled: derived.length > 0 };
    }

    async chooseFiles(): Promise<void> {
        const request = this.request;
        if (!request || request.phase === 'running') return;
        const generation = this.generation;
        try {
            if (this.useNativeLocalPicker) {
                const candidate = await selectLocalConvertWithMossImportFiles(request.format.label);
                if (!candidate || generation !== this.generation || !this.request) return;
                this.request = {
                    ...this.request,
                    ...this.applyDerivedLibraryName(this.request, candidate.displayName, candidate.isDirectory),
                    phase: 'prompt',
                    localCandidate: candidate,
                    workspaceFile: null,
                    workspaceDirectory: null,
                    error: '',
                };
                return;
            }
            const selected = await this.dependencies.picker.chooseLocation(
                'file',
                `Choose ${request.format.label} source file`,
                [],
                '',
                { parentDialog: 'convert-with-moss-import' },
            );
            if (!selected || selected.kind !== 'server-file' || generation !== this.generation || !this.request) return;
            this.request = {
                ...this.request,
                ...this.applyDerivedLibraryName(this.request, selected.displayName, false),
                phase: 'prompt',
                localCandidate: null,
                workspaceFile: selected,
                workspaceDirectory: null,
                error: '',
            };
        } catch (reason) {
            if (generation !== this.generation || !this.request) return;
            this.request = { ...this.request, error: userFacingMessage(reason) };
        }
    }

    async chooseFolder(): Promise<void> {
        const request = this.request;
        if (!request || request.phase === 'running') return;
        const generation = this.generation;
        try {
            if (this.useNativeLocalPicker) {
                const candidate = await selectLocalConvertWithMossImportFolder(request.format.label);
                if (!candidate || generation !== this.generation || !this.request) return;
                this.request = {
                    ...this.request,
                    ...this.applyDerivedLibraryName(this.request, candidate.displayName, candidate.isDirectory),
                    phase: 'prompt',
                    localCandidate: candidate,
                    workspaceFile: null,
                    workspaceDirectory: null,
                    error: '',
                };
                return;
            }
            const selected = await this.dependencies.picker.chooseLocation(
                'directory',
                `Choose ${request.format.label} source folder`,
                [],
                '',
                { parentDialog: 'convert-with-moss-import' },
            );
            if (!selected || selected.kind !== 'server-directory' || generation !== this.generation || !this.request)
                return;
            this.request = {
                ...this.request,
                ...this.applyDerivedLibraryName(this.request, selected.displayName, true),
                phase: 'prompt',
                localCandidate: null,
                workspaceFile: null,
                workspaceDirectory: selected,
                error: '',
            };
        } catch (reason) {
            if (generation !== this.generation || !this.request) return;
            this.request = { ...this.request, error: userFacingMessage(reason) };
        }
    }

    async start(): Promise<void> {
        const request = this.request;
        if (!request || request.phase === 'running' || !this.hasSource()) return;
        const generation = ++this.generation;
        const trimmedLibrary = request.libraryName.trim() || null;
        this.request = {
            ...request,
            phase: 'running',
            jobId: null,
            cancelling: false,
            percent: 0,
            phaseLabel: 'Preparing source for ConvertWithMoss',
            detailLabel: this.selectedSourceLabel(),
            consoleLines: [],
            consoleTruncated: false,
            stagingCleanedUp: true,
            error: '',
        };
        this.dependencies.setStatus(`Converting ${request.format.label} with ConvertWithMoss…`);

        let serverConfirmedCleanup = false;
        let pendingStagedImportId: string | null = null;
        try {
            const completed = await this.dependencies.jobs.run(
                async (): Promise<JobState> => {
                    if (request.localCandidate) {
                        const started = await startLocalConvertWithMossImport({
                            candidateId: request.localCandidate.candidateId,
                            sourceFormat: request.format.id,
                            sampleOutput: request.sampleOutput,
                            libraryName: trimmedLibrary,
                        });
                        return this.dependencies.transport.adoptServerJob(started.jobId, 'convert_with_moss.import');
                    }
                    const source: ConvertWithMossImportSource = request.workspaceDirectory
                        ? { kind: 'WORKSPACE_DIRECTORY', directoryRef: request.workspaceDirectory.reference }
                        : { kind: 'WORKSPACE_FILE', fileRef: request.workspaceFile!.reference };
                    return this.dependencies.transport.startConvertWithMossImport({
                        sourceFormat: request.format.id,
                        source,
                        sampleOutput: request.sampleOutput,
                        ...(trimmedLibrary ? { libraryName: trimmedLibrary } : {}),
                    });
                },
                (update) => {
                    if (generation !== this.generation || !this.request) return;
                    const consoleState = mergeJobConsoleOutput(
                        { lines: this.request.consoleLines, truncated: this.request.consoleTruncated },
                        update,
                    );
                    const progress = update.progress;
                    if (progress) {
                        const total = progress.total && progress.total > 0 ? progress.total : 100;
                        const pct = Math.max(0, Math.min(100, Math.round((progress.completed / total) * 100)));
                        this.request = {
                            ...this.request,
                            percent: pct,
                            phaseLabel:
                                pct >= 85 ? 'Inspecting converted A-Series volumes' : 'Converting with ConvertWithMoss',
                            detailLabel: progress.label || this.request.detailLabel,
                            consoleLines: consoleState.lines,
                            consoleTruncated: consoleState.truncated,
                        };
                        if (progress.label) this.dependencies.setStatus(progress.label);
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
                        throw new Error('ConvertWithMoss import was superseded');
                    }
                    this.request = { ...this.request, jobId: job.jobId };
                    if (this.request.cancelling) {
                        await this.dependencies.jobs.cancel(job.jobId).catch(() => undefined);
                    }
                },
            );
            if (generation !== this.generation) {
                const stale =
                    completed.status === 'completed'
                        ? (completed.result as ConvertWithMossImportResult | undefined)
                        : undefined;
                if (stale?.stagedImportId) {
                    void this.dependencies.transport
                        .releaseConvertWithMossStagedImport(stale.stagedImportId)
                        .catch(() => undefined);
                }
                return;
            }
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
                this.request = null;
                this.dependencies.setStatus('ConvertWithMoss import cancelled');
                return;
            }
            const result =
                completed.status === 'completed'
                    ? (completed.result as ConvertWithMossImportResult | undefined)
                    : undefined;
            if (!result) {
                serverConfirmedCleanup = completed.status === 'failed';
                throw new Error(completed.error ?? 'ConvertWithMoss conversion did not complete.');
            }
            pendingStagedImportId = result.stagedImportId;
            const itemCount = result.items.length;
            const volumeCount = result.volumes.length;
            this.dependencies.packageBatchImport.openStagedConvertWithMoss({
                stagedImportId: result.stagedImportId,
                sourceFormatLabel: request.format.label,
                libraryName: result.libraryName,
                volumes: result.volumes,
                items: result.items,
                warnings: result.warnings ?? [],
                target: request.target,
            });
            pendingStagedImportId = null;
            this.request = null;
            this.dependencies.setStatus(
                volumeCount > 0 && itemCount > 0
                    ? `Converted ${itemCount} ${itemCount === 1 ? 'item' : 'items'} across ${volumeCount} ${volumeCount === 1 ? 'volume' : 'volumes'} from ${request.format.label}`
                    : `Converted ${volumeCount || itemCount} ${(volumeCount || itemCount) === 1 ? 'item' : 'items'} from ${request.format.label}`,
            );
        } catch (reason) {
            let cleanedUp = serverConfirmedCleanup;
            if (pendingStagedImportId) {
                const stagedId = pendingStagedImportId;
                pendingStagedImportId = null;
                cleanedUp = await this.dependencies.transport
                    .releaseConvertWithMossStagedImport(stagedId)
                    .then(() => true)
                    .catch(() => false);
            }
            if (generation !== this.generation || !this.request) return;
            const message = userFacingMessage(reason);
            this.request = {
                ...this.request,
                phase: 'error',
                jobId: null,
                cancelling: false,
                stagingCleanedUp: cleanedUp,
                error: message,
            };
            this.dependencies.setStatus(message);
        }
    }

    backToPrompt(): void {
        if (!this.request || this.request.phase === 'running') return;
        this.request = { ...this.request, phase: 'prompt', error: '' };
    }

    async cancel(): Promise<void> {
        const request = this.request;
        if (!request) return;
        if (request.phase === 'running') {
            if (request.cancelling) return;
            this.request = { ...request, cancelling: true, phaseLabel: 'Cancelling ConvertWithMoss…' };
            if (request.jobId !== null) {
                await this.dependencies.jobs.cancel(request.jobId).catch(() => undefined);
            }
            return;
        }
        ++this.generation;
        this.request = null;
    }

    dispose(): void {
        const activeJobId = this.request?.phase === 'running' ? this.request.jobId : null;
        ++this.generation;
        this.request = null;
        if (activeJobId !== null) {
            void this.dependencies.jobs.cancel(activeJobId).catch(() => undefined);
        }
    }
}
