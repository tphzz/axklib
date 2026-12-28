import type { components } from './generated/axklibApiV1';
import type { FileRef, UploadKind } from './storageLocations';

export interface AxklibApiConnection {
    baseUrl: string;
    bearerToken: string;
}

export type OperationCapability = components['schemas']['OperationCapability'];
export type ApiCapabilities = components['schemas']['Capabilities'];
export type ApiLimits = components['schemas']['ApiLimits'];
export type ApiJobSnapshot = components['schemas']['Job'];
export type ApiJobEvent = components['schemas']['JobEvent'];

export interface EntryMetadata extends FileRef {
    kind: 'FILE' | 'DIRECTORY';
    size: number | null;
    writable: boolean;
}

export interface UploadSnapshot {
    uploadId: string;
    filename: string;
    kind: UploadKind;
    mediaType: string;
    declaredSize: number;
    receivedSize: number;
    state: 'RECEIVING' | 'READY';
    expiresInSeconds: number;
}

export interface DownloadArchiveSnapshot {
    archiveId: string;
    filename: string;
    sizeBytes: number;
    entryCount: number;
    expiresInSeconds: number;
    contentPath: string;
}

export interface WorkspaceInfo {
    id: string;
    displayName: string;
    path: string;
    writable: boolean;
    effectiveWritable: boolean;
    status: 'AVAILABLE' | 'READ_ONLY' | 'MISSING' | 'NOT_DIRECTORY' | 'PERMISSION_DENIED';
    issue: string | null;
}

export interface WorkspaceSnapshot {
    state: 'READY' | 'NO_AVAILABLE_WORKSPACE' | 'CONFIGURATION_ERROR';
    revision: number;
    workspaces: WorkspaceInfo[];
    configurationIssue: string | null;
}

export interface HostDirectoryRoot {
    name: string;
    path: string;
}

export interface HostDirectoryListing {
    path: string;
    parentPath: string | null;
    entries: HostDirectoryRoot[];
    nextCursor: string | null;
}

export interface ApiEnvelope<T> {
    data: T;
    meta?: { requestId?: string };
}

export interface ApiErrorEnvelope {
    error?: {
        code?: string;
        message?: string;
        context?: unknown;
        requestId?: string;
        retryable?: boolean;
    };
}

export type JobEventListener = (event: ApiJobEvent) => void;

export interface EventConnection {
    opened: Promise<void>;
    close(): void;
}

function isJobProgress(value: unknown): boolean {
    if (typeof value !== 'object' || value === null || Array.isArray(value)) return false;
    const progress = value as Record<string, unknown>;
    return (
        Object.keys(progress).every((key) => ['phase', 'completed', 'total', 'message'].includes(key)) &&
        typeof progress.phase === 'string' &&
        Number.isSafeInteger(progress.completed) &&
        Number(progress.completed) >= 0 &&
        (progress.total === null || (Number.isSafeInteger(progress.total) && Number(progress.total) >= 0)) &&
        typeof progress.message === 'string'
    );
}

function isJobOutputLine(value: unknown): boolean {
    if (typeof value !== 'object' || value === null || Array.isArray(value)) return false;
    const line = value as Record<string, unknown>;
    return (
        Object.keys(line).every((key) => ['lineNumber', 'stream', 'text'].includes(key)) &&
        Number.isSafeInteger(line.lineNumber) &&
        Number(line.lineNumber) > 0 &&
        (line.stream === 'STDOUT' || line.stream === 'STDERR') &&
        typeof line.text === 'string'
    );
}

export function isJobEvent(value: unknown): value is ApiJobEvent {
    if (typeof value !== 'object' || value === null || Array.isArray(value)) return false;
    const event = value as Record<string, unknown>;
    return (
        Object.keys(event).every((key) =>
            [
                'schemaVersion',
                'eventId',
                'sequence',
                'jobId',
                'operationId',
                'type',
                'timestampUnixMs',
                'state',
                'progress',
                'outputLines',
                'jobUrl',
            ].includes(key),
        ) &&
        event.schemaVersion === '1' &&
        typeof event.eventId === 'string' &&
        typeof event.jobId === 'string' &&
        typeof event.jobUrl === 'string' &&
        typeof event.operationId === 'string' &&
        typeof event.type === 'string' &&
        Number.isSafeInteger(event.sequence) &&
        Number(event.sequence) > 0 &&
        Number.isSafeInteger(event.timestampUnixMs) &&
        Number(event.timestampUnixMs) >= 0 &&
        ['QUEUED', 'RUNNING', 'COMPLETED', 'FAILED', 'CANCELLED'].includes(String(event.state)) &&
        (event.progress === null || isJobProgress(event.progress)) &&
        Array.isArray(event.outputLines) &&
        event.outputLines.every(isJobOutputLine)
    );
}
