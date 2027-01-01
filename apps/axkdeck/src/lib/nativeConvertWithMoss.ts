import { invoke } from '@tauri-apps/api/core';
import type { ConvertWithMossMode, ConvertWithMossSampleOutput, ConvertWithMossSettings } from './convertWithMoss';

export interface LocalConvertWithMossPathCandidate {
    candidateId: string;
    displayPath: string;
}

export interface LocalConvertWithMossImportCandidate {
    candidateId: string;
    displayName: string;
    entryCount: number;
    isDirectory: boolean;
}

export interface LocalConvertWithMossSettingsCommit {
    mode: ConvertWithMossMode;
    revision: number;
    executableCandidateId?: string | null;
    executablePath?: string | null;
    clearExecutable?: boolean;
    stagingCandidateId?: string | null;
    stagingDirectory?: string | null;
    clearStaging?: boolean;
}

export interface LocalConvertWithMossImportStart {
    candidateId: string;
    sourceFormat: string;
    sampleOutput?: ConvertWithMossSampleOutput;
    libraryName?: string | null;
}

export interface LocalConvertWithMossImportJob {
    jobId: string;
}

export function selectLocalConvertWithMossExecutable(
    initialPath?: string | null,
): Promise<LocalConvertWithMossPathCandidate | null> {
    return invoke('select_local_convert_with_moss_executable', {
        initialPath: initialPath || null,
    });
}

export function selectLocalConvertWithMossStagingDirectory(
    initialPath?: string | null,
): Promise<LocalConvertWithMossPathCandidate | null> {
    return invoke('select_local_convert_with_moss_staging_directory', {
        initialPath: initialPath || null,
    });
}

export function commitLocalConvertWithMossSettings(
    input: LocalConvertWithMossSettingsCommit,
): Promise<ConvertWithMossSettings> {
    return invoke('commit_local_convert_with_moss_settings', { input });
}

export function selectLocalConvertWithMossImportFiles(
    formatLabel?: string | null,
): Promise<LocalConvertWithMossImportCandidate | null> {
    return invoke('select_local_convert_with_moss_import_files', {
        formatLabel: formatLabel || null,
    });
}

export function selectLocalConvertWithMossImportFolder(
    formatLabel?: string | null,
): Promise<LocalConvertWithMossImportCandidate | null> {
    return invoke('select_local_convert_with_moss_import_folder', {
        formatLabel: formatLabel || null,
    });
}

export function startLocalConvertWithMossImport(
    input: LocalConvertWithMossImportStart,
): Promise<LocalConvertWithMossImportJob> {
    return invoke('start_local_convert_with_moss_import', { input });
}

export function openConvertWithMossWebsite(): Promise<void> {
    return invoke('open_convert_with_moss_website');
}
