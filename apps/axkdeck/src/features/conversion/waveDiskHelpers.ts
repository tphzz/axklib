import type { ConversionPlan, ConversionProfile } from '../../lib/conversions';

export const FLOPPY_DATA_CLUSTERS = 713;

export interface PlannedDiskAllocation {
    filename: string;
    waveCount: number;
    clusters: number;
    capacityClusters: number;
}

export function isDiskSetProfile(profile?: ConversionProfile): boolean {
    return profile?.outputKind === 'NEW_IMAGE_SET';
}

export function filenameError(filename: string): string {
    return !filename.trim() || !/^[^/\\:*?"<>|\x00-\x1f]+\.img$/i.test(filename) || filename.startsWith('.')
        ? 'Enter an .img filename without a directory.'
        : '';
}

export function folderNameError(folderName: string): string {
    const trimmed = folderName.trim();
    return !trimmed ||
        trimmed === '.' ||
        trimmed === '..' ||
        trimmed.startsWith('.') ||
        /[/\\:*?"<>|\x00-\x1f]/.test(trimmed)
        ? 'Enter a folder name without path separators.'
        : '';
}

export function deriveFolderName(filename: string): string {
    const trimmed = filename.trim();
    if (!trimmed) return 'TX16W Waves';
    const base = trimmed.replace(/\.img$/i, '').trim();
    if (!base || base.toLowerCase() === 'waves' || folderNameError(base)) return 'TX16W Waves';
    return base;
}

export function hasDiskSpaceOverflow(plan: ConversionPlan | null | undefined): boolean {
    return Boolean(
        plan?.report?.issues.some(
            (issue) => issue.impact === 'BLOCKER' && issue.code === 'tx16w.disk-space' && !issue.sourceObject,
        ),
    );
}

export function extractBlockedReasons(plan: ConversionPlan | null | undefined): Map<string, string> {
    const blocked = new Map<string, string>();
    for (const issue of plan?.report?.issues ?? []) {
        if (issue.impact !== 'BLOCKER' || !issue.sourceObject) continue;
        if (!blocked.has(issue.sourceObject)) blocked.set(issue.sourceObject, issue.message);
    }
    return blocked;
}

function detailValue(details: readonly { label: string; value: string }[], label: string): string | undefined {
    return details.find((entry) => entry.label === label)?.value;
}

export function extractPlannedDisks(plan: ConversionPlan | null | undefined): PlannedDiskAllocation[] {
    const report = plan?.report;
    if (!report) return [];
    const byDisk = new Map<string, PlannedDiskAllocation>();
    for (const action of report.actions) {
        const disk = detailValue(action.details, 'Disk');
        if (!disk) continue;
        const clusters = Number.parseInt(detailValue(action.details, 'Data clusters') ?? '0', 10) || 0;
        const entry = byDisk.get(disk) ?? {
            filename: disk,
            waveCount: 0,
            clusters: 0,
            capacityClusters: FLOPPY_DATA_CLUSTERS,
        };
        entry.waveCount += 1;
        entry.clusters += clusters;
        byDisk.set(disk, entry);
    }
    return [...byDisk.values()];
}

export function extractTotalClusters(plan: ConversionPlan | null | undefined): number {
    let total = 0;
    for (const action of plan?.report?.actions ?? []) {
        const clusters = Number.parseInt(detailValue(action.details, 'Data clusters') ?? '0', 10);
        if (Number.isFinite(clusters) && clusters > 0) total += clusters;
    }
    return total;
}

export function formatWaveSummary(sampleRate: number, storedSizeBytes: number): string {
    const parts: string[] = [];
    if (sampleRate > 0) parts.push(`${(sampleRate / 1000).toFixed(1)} kHz`);
    if (storedSizeBytes > 0) {
        if (storedSizeBytes >= 1024 * 1024) parts.push(`${(storedSizeBytes / (1024 * 1024)).toFixed(1)} MiB`);
        else if (storedSizeBytes >= 1024) parts.push(`${Math.max(1, Math.round(storedSizeBytes / 1024))} KiB`);
        else parts.push(`${storedSizeBytes} B`);
    }
    return parts.join(' · ');
}

export function formatPlannedWaveDetail(
    action: NonNullable<ConversionPlan['report']>['actions'][number],
    sourceNameFallback?: string,
    blockedReason?: string,
): string {
    const sourceName = detailValue(action.details, 'Source name') ?? sourceNameFallback;
    if (blockedReason) return [sourceName, blockedReason].filter(Boolean).join(' · ');
    const parts: string[] = [];
    if (sourceName) parts.push(sourceName);
    const rawRate = Number.parseInt(detailValue(action.details, 'Sample rate') ?? '', 10);
    if (Number.isFinite(rawRate) && rawRate > 0) parts.push(`${(rawRate / 1000).toFixed(1)} kHz`);
    const clusters = Number.parseInt(detailValue(action.details, 'Data clusters') ?? '', 10);
    if (Number.isFinite(clusters) && clusters > 0) parts.push(`${clusters} ${clusters === 1 ? 'cluster' : 'clusters'}`);
    const trimmed = Number.parseInt(detailValue(action.details, 'Trimmed post-loop frames') ?? '', 10);
    if (Number.isFinite(trimmed) && trimmed > 0) parts.push(`${trimmed} tail trimmed`);
    const unroll = detailValue(action.details, 'Loop unroll');
    if (unroll) parts.push(unroll);
    return parts.join(' · ') || action.action;
}
