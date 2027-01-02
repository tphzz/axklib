import { tick } from 'svelte';
import type { ExportSummaryRow, TransferCompletionSummary } from '../../lib/exportCompletion';
import type { components } from '../../lib/generated/axklibApiV1';
import type { JobState } from '../../lib/transport';

type AlterationResult = components['schemas']['ImageSessionAlterationResult'];
type PackageImportResult = components['schemas']['ImageSessionPackageImportResult'];

export interface PackageObjectCounts {
    programs?: number;
    sampleBanks?: number;
    samples?: number;
    sequences?: number;
    waveData?: number;
}

function plural(count: number, singular: string, pluralForm = `${singular}s`): string {
    return `${count} ${count === 1 ? singular : pluralForm}`;
}

export function formatObjectCounts(counts?: PackageObjectCounts | null, fallbackTotal = 0): string {
    if (!counts) return plural(fallbackTotal, 'object');
    const parts: string[] = [];
    if ((counts.programs ?? 0) > 0) parts.push(plural(counts.programs!, 'program'));
    if ((counts.sampleBanks ?? 0) > 0) parts.push(plural(counts.sampleBanks!, 'sample bank'));
    if ((counts.samples ?? 0) > 0) parts.push(plural(counts.samples!, 'sample'));
    if ((counts.waveData ?? 0) > 0) parts.push(`${counts.waveData!} Wave Data`);
    if ((counts.sequences ?? 0) > 0) parts.push(plural(counts.sequences!, 'sequence'));
    return parts.length > 0 ? parts.join(' · ') : plural(fallbackTotal, 'object');
}

export function mergeObjectCounts(list: readonly (PackageObjectCounts | null | undefined)[]): PackageObjectCounts {
    const totals: Required<PackageObjectCounts> = {
        programs: 0,
        sampleBanks: 0,
        samples: 0,
        sequences: 0,
        waveData: 0,
    };
    for (const item of list) {
        if (!item) continue;
        totals.programs += item.programs ?? 0;
        totals.sampleBanks += item.sampleBanks ?? 0;
        totals.samples += item.samples ?? 0;
        totals.sequences += item.sequences ?? 0;
        totals.waveData += item.waveData ?? 0;
    }
    return totals;
}

export function focusDialogCompletionCta(dialogEl: HTMLElement | undefined): void {
    void tick().then(() => {
        if (!dialogEl) return;
        const target =
            dialogEl.querySelector<HTMLElement>('[data-dialog-initial-focus]:not(:disabled)') ??
            dialogEl.querySelector<HTMLElement>('button:not(:disabled)') ??
            dialogEl;
        target.focus({ preventScroll: true });
    });
}

export function buildBatchPlanCompletionSummary(
    plan: components['schemas']['ImageSessionPackageImportPlan'],
    selectedCount: number,
    fallbackDestination: string,
    stagedOrigin: { sourceFormatLabel: string; libraryName: string } | null | undefined,
    job: JobState,
    warnings: readonly string[],
): TransferCompletionSummary {
    const counts = mergeObjectCounts(plan.packages.map((pkg) => pkg.objectCounts));
    const volumeNames = [...new Set(plan.packages.map((pkg) => pkg.destinationVolumeName).filter(Boolean))];
    const destinationLabel =
        volumeNames.length === 1
            ? volumeNames[0]!
            : volumeNames.length > 1 && volumeNames.length <= 3
              ? volumeNames.join(', ')
              : volumeNames.length > 3
                ? `${volumeNames.length} volumes`
                : fallbackDestination || 'Destination volume';
    const sourceLabel = stagedOrigin ? `${stagedOrigin.sourceFormatLabel} · ${stagedOrigin.libraryName}` : undefined;
    return buildPackageBatchCompletionSummary({
        packageCount: plan.packages.length || selectedCount,
        destinationLabel,
        counts,
        sourceLabel,
        warnings,
        job,
    });
}

export function buildPackageBatchCompletionSummary(options: {
    packageCount: number;
    destinationLabel: string;
    counts?: PackageObjectCounts;
    sourceLabel?: string;
    warnings: readonly string[];
    job: JobState;
}): TransferCompletionSummary {
    const result = options.job.result as PackageImportResult | undefined;
    const totalObjects = result?.objectCount ?? 0;
    const contents = formatObjectCounts(options.counts, totalObjects);
    const rows: ExportSummaryRow[] = [];
    if (options.sourceLabel) rows.push({ label: 'Source', value: options.sourceLabel });
    rows.push({ label: 'Imported', value: contents });
    rows.push({ label: 'Destination', value: options.destinationLabel, mono: true });
    return {
        headline: options.packageCount === 1 ? 'Package imported' : 'Packages imported',
        detail: `Imported ${contents} from ${plural(options.packageCount, 'package')} into ${options.destinationLabel}.`,
        rows,
        warnings: [...options.warnings],
    };
}

export function buildSinglePackageCompletionSummary(options: {
    sourceName: string;
    destinationLabel: string;
    counts?: PackageObjectCounts;
    warnings: readonly string[];
    job: JobState;
}): TransferCompletionSummary {
    const result = options.job.result as PackageImportResult | undefined;
    const contents = formatObjectCounts(options.counts, result?.objectCount ?? 0);
    return {
        headline: 'Package imported',
        detail: `Imported ${contents} from ${options.sourceName} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Source', value: options.sourceName },
            { label: 'Imported', value: contents },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildAudioImportCompletionSummary(options: {
    itemCount: number;
    grouping: 'SAMPLES' | 'SAMPLE_BANK';
    sampleBankName?: string;
    destinationLabel: string;
    warnings: readonly string[];
    job: JobState;
}): TransferCompletionSummary {
    const result = options.job.result as AlterationResult | undefined;
    const ops = result?.operations ?? [];
    const sampleCount = ops.filter((op) => op.type === 'INSERT_SBNK').length || options.itemCount;
    const waveCount = ops.filter((op) => op.type === 'INSERT_WAVEFORM').length;
    const summaryParts = [plural(sampleCount, 'sample')];
    if (waveCount > 0) summaryParts.push(`${waveCount} Wave Data`);
    if (options.grouping === 'SAMPLE_BANK' && options.sampleBankName) {
        summaryParts.unshift(`1 sample bank (${options.sampleBankName})`);
    }
    const imported = summaryParts.join(' · ');
    return {
        headline: 'Audio imported',
        detail: `Imported ${imported} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Imported', value: imported },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildSequenceImportCompletionSummary(options: {
    itemCount: number;
    destinationLabel: string;
    warnings: readonly string[];
    job: JobState;
}): TransferCompletionSummary {
    const result = options.job.result as AlterationResult | undefined;
    const seqCount =
        (result?.operations ?? []).filter((op) => op.type === 'INSERT_SEQUENCE').length || options.itemCount;
    const imported = plural(seqCount, 'sequence');
    return {
        headline: 'MIDI imported',
        detail: `Imported ${imported} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Imported', value: imported },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildFloppyImportCompletionSummary(options: {
    sourceLabel: string;
    diskCount: number;
    destinationLabel: string;
    counts?: PackageObjectCounts;
    warnings: readonly string[];
    job: JobState;
}): TransferCompletionSummary {
    const result = options.job.result as PackageImportResult | undefined;
    const contents = formatObjectCounts(options.counts, result?.objectCount ?? 0);
    return {
        headline: 'Floppy imported',
        detail: `Imported ${contents} from ${options.sourceLabel} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Source', value: `${options.sourceLabel} (${plural(options.diskCount, 'disk')})` },
            { label: 'Imported', value: contents },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildTx16wImportCompletionSummary(options: {
    sourceLabel: string;
    formatLabel: string;
    destinationLabel: string;
    actionCount: number;
    warnings: readonly string[];
}): TransferCompletionSummary {
    const imported = plural(options.actionCount, 'converted item');
    return {
        headline: `${options.formatLabel} imported`,
        detail: `Imported ${imported} from ${options.sourceLabel} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Source', value: options.sourceLabel },
            { label: 'Imported', value: imported },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildSu700ImportCompletionSummary(options: {
    sourceName: string;
    destinationLabel: string;
    songCount: number;
    sampleCount: number;
    fileCount: number;
    warnings: readonly string[];
}): TransferCompletionSummary {
    const parts: string[] = [];
    if (options.songCount > 0) parts.push(plural(options.songCount, 'song'));
    if (options.sampleCount > 0) parts.push(plural(options.sampleCount, 'sample'));
    parts.push(plural(options.fileCount, 'file'));
    const imported = parts.join(' · ');
    return {
        headline: 'SU700 floppy imported',
        detail: `Imported ${imported} from ${options.sourceName} into ${options.destinationLabel}.`,
        rows: [
            { label: 'Source', value: options.sourceName },
            { label: 'Imported', value: imported },
            { label: 'Destination', value: options.destinationLabel, mono: true },
        ],
        warnings: [...options.warnings],
    };
}

export function buildFilesImportCompletionSummary(options: {
    destinationLabel: string;
    writtenCount: number;
    skippedCount: number;
    sourceLabel?: string;
    warnings: readonly string[];
}): TransferCompletionSummary {
    const imported =
        options.skippedCount > 0
            ? `${plural(options.writtenCount, 'item')} written · ${options.skippedCount} skipped`
            : plural(options.writtenCount, 'item');
    const rows: ExportSummaryRow[] = [];
    if (options.sourceLabel) rows.push({ label: 'Source', value: options.sourceLabel });
    rows.push({ label: 'Imported', value: imported });
    rows.push({ label: 'Destination', value: options.destinationLabel, mono: true });
    return {
        headline: 'Files imported',
        detail: `Imported ${plural(options.writtenCount, 'item')} into ${options.destinationLabel}.`,
        rows,
        warnings: [...options.warnings],
    };
}
