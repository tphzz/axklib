import type { ExportRevealKind } from './nativeExportReveal';
import { releaseLocalExportReveal, revealLocalExport } from './nativeExportReveal';
import { userFacingMessage } from './userFacingMessage';

export interface ExportSummaryRow {
    label: string;
    value: string;
    mono?: boolean;
}

export interface TransferCompletionSummary {
    headline: string;
    detail: string;
    rows: ExportSummaryRow[];
    warnings: string[];
}

export interface ExportCompletionState extends TransferCompletionSummary {
    revealToken: string | null;
    revealKind: ExportRevealKind | null;
    revealError: string;
}

export function jobProgressPercent(progress?: { completed: number; total?: number | null } | null): number | null {
    if (
        !progress ||
        progress.total === null ||
        progress.total === undefined ||
        !Number.isFinite(progress.completed) ||
        !Number.isFinite(progress.total) ||
        progress.total <= 0
    ) {
        return null;
    }
    return Math.max(0, Math.min(100, Math.round((progress.completed / progress.total) * 100)));
}

export function revealActionLabel(kind: ExportRevealKind | null | undefined): string {
    return kind === 'file' ? 'Show in folder' : 'Open folder';
}

export function releaseExportRevealToken(token: string | null | undefined): void {
    if (!token) return;
    void releaseLocalExportReveal(token).catch(() => undefined);
}

export async function runRevealExport(
    token: string | null | undefined,
    onError: (message: string) => void,
): Promise<void> {
    if (!token) return;
    onError('');
    try {
        await revealLocalExport(token);
    } catch (error) {
        onError(userFacingMessage(error));
    }
}
