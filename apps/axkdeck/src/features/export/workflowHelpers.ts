import type { ExportCompletionState } from '../../lib/exportCompletion';
import { cancelRetainedDirectoryExport, saveRetainedDirectoryExport } from '../../lib/nativeDirectoryExports';
import type {
    ImageSessionAudioExportDestination,
    ImageSessionAudioExportInspection,
    ImageSessionAudioExportResult,
    ImageSessionAudioExportSelectionMode,
    ImageSessionPackageExportResult,
    ImageSessionSequenceExportDestination,
} from '../../lib/transport';
import type { PackageExportSelection } from '../../lib/types';

export interface PackageExportRequest {
    items: PackageExportSelection[];
    busy: boolean;
    progressLabel: string;
    progressPercent: number | null;
    completion: ExportCompletionState | null;
    error: string;
}

export interface AudioExportRequest {
    items: PackageExportSelection[];
    inspection: ImageSessionAudioExportInspection | null;
    format: 'SFZ' | 'WAV';
    selectionMode: ImageSessionAudioExportSelectionMode;
    destinationFlow: AudioExportDestinationFlow;
    loading: boolean;
    busy: boolean;
    jobId: number | null;
    progressLabel: string;
    progressPercent: number | null;
    completion: ExportCompletionState | null;
    error: string;
}

export type AudioExportDestinationFlow = 'CHOOSER' | 'DIRECT_COMPUTER';

export function audioInspectionHasFatalIssues(inspection: ImageSessionAudioExportInspection | null): boolean {
    return inspection?.issues.some((issue) => issue.fatal === true) ?? false;
}

export interface SequenceExportRequest {
    items: PackageExportSelection[];
    busy: boolean;
    jobId: number | null;
    progressLabel: string;
    progressPercent: number | null;
    completion: ExportCompletionState | null;
    error: string;
}

export type PackageExportDestination =
    | { kind: 'WORKSPACE'; output: { rootId: string; relativePath: string }; overwrite: boolean }
    | { kind: 'DOWNLOAD'; filename: string };

export type ExportCompanionRetry =
    | {
          kind: 'package-export';
          destination: PackageExportDestination;
          localDestination?: { candidateId: string };
      }
    | {
          kind: 'audio-export';
          destination: ImageSessionAudioExportDestination;
          format: 'SFZ' | 'WAV';
          localDestination?: { candidateId: string };
      };

export function buildPackageCompletion(
    exportLabel: string,
    destination: PackageExportDestination,
    result: ImageSessionPackageExportResult,
    revealToken: string | null,
): { completion: ExportCompletionState; statusMessage: string } {
    const warnings = result.issues.filter((issue) => issue.fatal !== true);
    const destinationLabel = destination.kind === 'DOWNLOAD' ? destination.filename : destination.output.relativePath;
    const statusMessage =
        warnings.length === 1
            ? `Exported ${exportLabel}; warning: ${warnings[0].message}`
            : warnings.length > 1
              ? `Exported ${exportLabel}; ${warnings.length} warnings: ${warnings.map((issue) => issue.message).join('; ')}`
              : `Exported ${exportLabel}`;
    return {
        statusMessage,
        completion: {
            headline: 'Package exported',
            detail: `Exported ${exportLabel} to ${destinationLabel}.`,
            rows: [
                { label: 'Source', value: exportLabel },
                { label: 'Destination', value: destinationLabel, mono: true },
            ],
            warnings: warnings.map((issue) => issue.message),
            revealToken,
            revealKind: revealToken ? 'file' : null,
            revealError: '',
        },
    };
}

export interface DisplayAudioInspectionIssue {
    key: string;
    message: string;
    fatal: boolean;
}

export function summarizeAudioInspectionIssues(
    inspection: ImageSessionAudioExportInspection | null,
): DisplayAudioInspectionIssue[] {
    const groups = new Map<string, DisplayAudioInspectionIssue & { count: number }>();
    for (const issue of inspection?.issues ?? []) {
        const fatal = issue.fatal === true;
        const programAssignment =
            issue.code === 'unconfirmed_relationship_excluded' &&
            'relationshipType' in issue &&
            issue.relationshipType.startsWith('PROG_ASSIGNMENT_TO_');
        const key = programAssignment
            ? `program-assignment:${fatal}`
            : JSON.stringify([fatal, issue.code, issue.message]);
        const existing = groups.get(key);
        if (existing) {
            existing.count += 1;
        } else {
            groups.set(key, { key, message: issue.message, fatal, count: 1 });
        }
    }
    return [...groups.values()].map(({ count, ...issue }) => {
        if (issue.key.startsWith('program-assignment:')) {
            issue.message =
                count === 1
                    ? '1 unconfirmed Program assignment was excluded from SFZ export.'
                    : `${count} unconfirmed Program assignments were excluded from SFZ export.`;
        } else if (count > 1) {
            issue.message = `${issue.message} (${count} occurrences)`;
        }
        return issue;
    });
}

export function isValidWavSelection(items: readonly PackageExportSelection[]): boolean {
    return (
        items.length > 0 &&
        items.every((item) => item.kind === items[0]!.kind) &&
        (items[0]!.kind === 'SBNK' || items[0]!.kind === 'SMPL')
    );
}

export class LocalDirectorySaveTracker {
    private candidate: { id: string; generation: number } | null = null;
    private cancelledGeneration = -1;

    track(candidateId: string, generation: number): void {
        this.candidate = { id: candidateId, generation };
    }

    clear(generation: number): void {
        if (this.candidate?.generation === generation) this.candidate = null;
    }

    cancel(generation: number): void {
        this.cancelledGeneration = generation;
        if (this.candidate?.generation === generation) {
            const id = this.candidate.id;
            this.candidate = null;
            void cancelRetainedDirectoryExport(id).catch(() => undefined);
        }
    }

    dispose(): void {
        if (this.candidate) {
            const id = this.candidate.id;
            this.candidate = null;
            void cancelRetainedDirectoryExport(id).catch(() => undefined);
        }
    }

    async save(
        candidateId: string,
        generation: number,
        download: { contentPath: string; sizeBytes: number },
    ): Promise<string | null> {
        this.track(candidateId, generation);
        try {
            const saved = await saveRetainedDirectoryExport(candidateId, download.contentPath, download.sizeBytes);
            return saved?.revealToken ?? null;
        } finally {
            this.clear(generation);
        }
    }

    isCancelled(generation: number): boolean {
        return this.cancelledGeneration === generation;
    }
}

export function buildAudioCompletion(
    label: string,
    format: 'SFZ' | 'WAV',
    destination: ImageSessionAudioExportDestination,
    result: ImageSessionAudioExportResult,
    inspection: ImageSessionAudioExportInspection | null,
    revealToken: string | null,
): ExportCompletionState {
    const destinationLabel =
        destination.kind === 'DOWNLOAD' ? destination.directoryName : destination.output.relativePath;
    const warnings = summarizeAudioInspectionIssues(inspection)
        .filter((issue) => !issue.fatal)
        .map((issue) => issue.message);
    return {
        headline: format === 'WAV' ? 'WAV export saved' : 'SFZ export saved',
        detail: `Exported ${result.fileCount} ${format} ${result.fileCount === 1 ? 'file' : 'files'} from ${label} to ${destinationLabel}.`,
        rows: [
            { label: 'Source', value: label },
            { label: 'Format', value: format },
            { label: 'Files', value: `${result.fileCount}` },
            { label: 'Destination', value: destinationLabel, mono: true },
        ],
        warnings,
        revealToken,
        revealKind: revealToken ? 'directory' : null,
        revealError: '',
    };
}

export function buildSequenceCompletion(
    label: string,
    destination: ImageSessionSequenceExportDestination,
    revealToken: string | null,
): ExportCompletionState {
    const destinationLabel =
        destination.kind === 'DOWNLOAD' ? destination.directoryName : destination.output.relativePath;
    return {
        headline: 'MIDI export saved',
        detail: `Exported MIDI from ${label} to ${destinationLabel}.`,
        rows: [
            { label: 'Source', value: label },
            { label: 'Destination', value: destinationLabel, mono: true },
        ],
        warnings: [],
        revealToken,
        revealKind: revealToken ? 'directory' : null,
        revealError: '',
    };
}

export function sequenceSelectionLabel(items: readonly PackageExportSelection[]): string {
    return items.length === 1 ? `Sequence “${items[0]!.name}”` : `${items.length} Sequences`;
}

export function sequenceDirectoryName(items: readonly PackageExportSelection[]): string {
    const source = items.length === 1 ? items[0]!.name : `${items[0]?.name ?? 'Sequences'} and others`;
    return (
        source
            .replace(/[<>:"/\\|?*\u0000-\u001f]/g, '_')
            .replace(/[ .]+$/g, '')
            .trim() || 'Sequences'
    );
}

export function withRevealError<T extends { completion: ExportCompletionState | null }>(
    request: T | null,
    message: string,
): T | null {
    if (!request?.completion) return request;
    return { ...request, completion: { ...request.completion, revealError: message } };
}

export function initialPackageRequest(items: PackageExportSelection[]): PackageExportRequest {
    return { items: [...items], busy: false, progressLabel: '', progressPercent: null, completion: null, error: '' };
}

export function initialAudioRequest(
    items: PackageExportSelection[],
    selectionMode: ImageSessionAudioExportSelectionMode,
    destinationFlow: AudioExportDestinationFlow,
): AudioExportRequest {
    return {
        items: [...items],
        inspection: null,
        format: selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'WAV' : 'SFZ',
        selectionMode,
        destinationFlow,
        loading: true,
        busy: false,
        jobId: null,
        progressLabel: '',
        progressPercent: null,
        completion: null,
        error: '',
    };
}

export function initialSequenceRequest(items: PackageExportSelection[]): SequenceExportRequest {
    return {
        items: [...items],
        busy: false,
        jobId: null,
        progressLabel: '',
        progressPercent: null,
        completion: null,
        error: '',
    };
}

export function markCompleted<
    T extends {
        busy: boolean;
        jobId?: number | null;
        progressLabel: string;
        progressPercent: number | null;
        error: string;
        completion: ExportCompletionState | null;
    },
>(request: T, completion: ExportCompletionState): T {
    return {
        ...request,
        busy: false,
        ...('jobId' in request ? { jobId: null } : {}),
        progressLabel: '',
        progressPercent: 100,
        error: '',
        completion,
    };
}

export function clearBusyWithError<
    T extends {
        busy: boolean;
        jobId?: number | null;
        progressLabel: string;
        progressPercent: number | null;
        error: string;
    },
>(request: T, message: string): T {
    return {
        ...request,
        busy: false,
        ...('jobId' in request ? { jobId: null } : {}),
        progressLabel: '',
        progressPercent: null,
        error: message,
    };
}
