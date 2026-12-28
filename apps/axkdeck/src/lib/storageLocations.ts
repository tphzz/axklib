export interface FileRef {
    rootId: string;
    relativePath: string;
}

export type DirectoryRef = FileRef;

export interface ServerFileLocation {
    kind: 'server-file';
    reference: FileRef;
    displayName: string;
}

export interface ServerDirectoryLocation {
    kind: 'server-directory';
    reference: DirectoryRef;
    displayName: string;
}

export interface DeviceLocation {
    kind: 'device';
    reference: { sessionId: string; targetId: string };
    displayName: string;
}

export interface UploadRef {
    uploadId: string;
}

export type UploadKind = 'AUDIO' | 'MIDI' | 'PACKAGE' | 'MANIFEST' | 'DISK_IMAGE' | 'FILE';

export interface ClientUploadLocation {
    kind: 'client-upload';
    reference: UploadRef;
    uploadKind: UploadKind;
    displayName: string;
}

export interface StagedConvertWithMossPackageLocation {
    kind: 'staged-convert-with-moss';
    reference: { stagedImportId: string; stagedItemIds: string[] };
    displayName: string;
}

export type FileLocation = ServerFileLocation;
export type DirectoryLocation = ServerDirectoryLocation;
export type ImageLocation = FileLocation | ServerDirectoryLocation | DeviceLocation;
export type InputFileLocation = FileLocation | ClientUploadLocation;
export type PackageImportSourceLocation = InputFileLocation | StagedConvertWithMossPackageLocation;

export interface SandboxRoot {
    id: string;
    displayName: string;
    writable: boolean;
}

export type SandboxEntry = components['schemas']['DirectoryListResponse']['data']['entries'][number];

export interface DirectoryListing {
    directory: DirectoryRef;
    entries: SandboxEntry[];
    truncated: boolean;
    nextCursor: string | null;
}

export function serverFileLocation(reference: FileRef, displayName?: string): ServerFileLocation {
    return {
        kind: 'server-file',
        reference,
        displayName: displayName ?? (reference.relativePath || reference.rootId),
    };
}

export function serverDirectoryLocation(reference: DirectoryRef, displayName?: string): ServerDirectoryLocation {
    return {
        kind: 'server-directory',
        reference,
        displayName: displayName ?? (reference.relativePath || reference.rootId),
    };
}

export function clientUploadLocation(
    reference: UploadRef,
    uploadKind: UploadKind,
    displayName: string,
): ClientUploadLocation {
    return { kind: 'client-upload', reference, uploadKind, displayName };
}

export function stagedConvertWithMossPackageLocation(
    stagedImportId: string,
    stagedItemIds: readonly string[],
    displayName: string,
): StagedConvertWithMossPackageLocation {
    return {
        kind: 'staged-convert-with-moss',
        reference: { stagedImportId, stagedItemIds: [...stagedItemIds] },
        displayName,
    };
}

export function locationKey(location: ImageLocation | DirectoryLocation): string {
    if (location.kind === 'device')
        return JSON.stringify(['device', location.reference.sessionId, location.reference.targetId]);
    return JSON.stringify([location.reference.rootId, location.reference.relativePath]);
}

export function inputLocationKey(location: InputFileLocation | DirectoryLocation): string {
    return location.kind === 'client-upload'
        ? JSON.stringify(['upload', location.reference.uploadId])
        : locationKey(location);
}
import type { components } from './generated/axklibApiV1';
