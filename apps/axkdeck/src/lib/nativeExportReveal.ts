import { invoke } from '@tauri-apps/api/core';

export interface SavedLocalExport {
    revealToken: string;
}

export type ExportRevealKind = 'directory' | 'file';

export function revealLocalExport(revealToken: string): Promise<void> {
    return invoke('reveal_local_export', { revealToken });
}

export function releaseLocalExportReveal(revealToken: string): Promise<void> {
    return invoke('release_local_export_reveal', { revealToken });
}
