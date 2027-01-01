import { invoke } from '@tauri-apps/api/core';
import type { components } from './generated/axklibApiV1';

export interface LocalDeviceBackupDestinationCandidate {
    candidateId: string;
    displayPath: string;
    fileName: string;
}

export interface LocalDeviceWriteSourceCandidate {
    candidateId: string;
    displayPath: string;
    displayName: string;
    sizeBytes: number;
}

export interface StartLocalDeviceBackupInput {
    candidateId: string;
    sessionId: string;
    targetId: string;
    scope: 'LOGICAL_SFS' | 'FULL_RAW';
    computeSha256?: boolean;
    overwrite?: boolean;
    idempotencyKey: string;
}

export interface StartLocalDeviceBackupOutput {
    job: components['schemas']['Job'];
    revealToken: string;
}

export interface InspectLocalDeviceWriteInput {
    candidateId: string;
    sessionId: string;
    targetId: string;
}

export function selectLocalDeviceBackupDestination(
    suggestedName?: string | null,
    scope?: 'LOGICAL_SFS' | 'FULL_RAW' | null,
    initialPath?: string | null,
): Promise<LocalDeviceBackupDestinationCandidate | null> {
    return invoke('select_local_device_backup_destination', {
        suggestedName: suggestedName || null,
        scope: scope || null,
        initialPath: initialPath || null,
    });
}

export function selectLocalDeviceWriteSource(
    initialPath?: string | null,
): Promise<LocalDeviceWriteSourceCandidate | null> {
    return invoke('select_local_device_write_source', {
        initialPath: initialPath || null,
    });
}

export function startLocalDeviceBackup(input: StartLocalDeviceBackupInput): Promise<StartLocalDeviceBackupOutput> {
    return invoke('start_local_device_backup', { input });
}

export function inspectLocalDeviceWrite(input: InspectLocalDeviceWriteInput): Promise<components['schemas']['Job']> {
    return invoke('inspect_local_device_write', { input });
}

export function revealLocalDeviceBackupFile(revealToken: string): Promise<void> {
    return invoke('reveal_local_device_backup_file', { revealToken });
}
