import type { ClientUploadSource } from '../../lib/clientUploadSource';
import type { StagedConvertWithMossItem } from '../../lib/convertWithMoss';
import { nativeFileSource } from '../../lib/nativeFileSource';
import { packageImportExtensionSetCopy, packageImportUploadKind } from '../../lib/packageImportMedia';
import {
    stagedConvertWithMossPackageLocation,
    type ClientUploadLocation,
    type InputFileLocation,
} from '../../lib/storageLocations';
import type { ImageTransport, PackageInspection } from '../../lib/transport';
import type {
    BatchPackageItem,
    BatchPackageSummary,
    ConvertWithMossReviewGranularity,
    PackageBatchDestinationStrategy,
    PackageBatchImportRequest,
    StagedConvertWithMossOrigin,
} from './packageBatchTypes';
import type { DiskTreeItem } from '../../lib/types';
import { normalizedBatchDestination, separateVolumesAvailable } from './packageBatchPlanning';
import { initialImportDestination, type ImportDestinations } from './packageDestinations';

export const largeStagedLibraryAutoSelectLimit = 32;

export interface BatchPackageSource {
    source: InputFileLocation;
    sourceName: string;
    upload: ClientUploadLocation | null;
    localPath: string | null;
}

export function packageSummaryFromInspection(inspection: PackageInspection): BatchPackageSummary {
    const primaryRoot = inspection.roots.length === 1 ? inspection.roots[0] : null;
    return {
        packageId: inspection.packageId,
        packageKind: inspection.packageKind,
        rootKind: (primaryRoot?.kind as BatchPackageSummary['rootKind']) ?? null,
        rootDisplayName: inspection.roots[0]?.displayName ?? '',
        objectCount: inspection.objects.length,
        objectCounts: null,
        totalPayloadBytes: inspection.totalPayloadBytes,
        sourceVolumeName: inspection.roots[0]?.displayName ?? '',
        sourceImageIndex: null,
        stagedItemId: null,
        valid: inspection.valid,
    };
}

export function packageSummaryFromStagedItem(item: StagedConvertWithMossItem): BatchPackageSummary {
    return {
        packageId: item.stagedItemId,
        packageKind: item.packageKind,
        rootKind: item.rootKind,
        rootDisplayName: item.displayName,
        objectCount: item.objectCount,
        objectCounts: item.objectCounts,
        totalPayloadBytes: item.totalPayloadBytes,
        sourceVolumeName: item.sourceVolumeName,
        sourceImageIndex: item.sourceImageIndex,
        stagedItemId: item.stagedItemId,
        valid: item.valid,
    };
}

export function createInitialPackageBatchRequest(
    item: DiskTreeItem | null,
    destinations: ImportDestinations,
): PackageBatchImportRequest {
    const destination = initialImportDestination(item) ?? {
        mode: 'existing' as const,
        partitionIndex: destinations.partitions[0]?.partitionIndex ?? null,
        volumeName: '',
    };
    return {
        item,
        canChangeSources: true,
        stagedConvertWithMossOrigin: null,
        items: [],
        filterQuery: '',
        plannedPackages: [],
        plannedSelectionKey: null,
        plan: null,
        destinationStrategy: item?.kind === 'partition' ? 'separate' : 'shared',
        destinationMode: destination.mode,
        destinationPartitionIndex: destination.partitionIndex,
        destinationVolumeName: destination.volumeName,
        volumeNames: {},
        renames: {},
        programSlots: {},
        opaqueSequenceActions: {},
        hasUnvalidatedChanges: false,
        status: 'choosing',
        completedFiles: 0,
        totalFiles: 0,
        progress: 0,
        error: '',
        errorStage: null,
    };
}

export function createLoadingBatchRequest(
    previous: PackageBatchImportRequest,
    totalFiles: number,
): PackageBatchImportRequest {
    return {
        ...previous,
        items: [],
        filterQuery: '',
        plannedPackages: [],
        plannedSelectionKey: null,
        plan: null,
        volumeNames: {},
        renames: {},
        programSlots: {},
        opaqueSequenceActions: {},
        hasUnvalidatedChanges: false,
        status: 'loading',
        completedFiles: 0,
        totalFiles,
        progress: 0,
        error: '',
        errorStage: null,
    };
}

export function defaultConvertWithMossGranularity(
    target: DiskTreeItem | null,
    volumes: readonly StagedConvertWithMossItem[],
    items: readonly StagedConvertWithMossItem[],
): ConvertWithMossReviewGranularity {
    if (target?.kind === 'volume' && items.length > 0) return 'programs';
    if (volumes.length > 0) return 'volumes';
    return 'programs';
}

export function shouldAutoSelectStagedItems(
    granularity: ConvertWithMossReviewGranularity,
    itemCount: number,
    totalLibraryItemCount = itemCount,
): boolean {
    if (itemCount === 0) return false;
    if (granularity === 'programs') return itemCount <= largeStagedLibraryAutoSelectLimit;
    return (
        itemCount === 1 ||
        (itemCount <= largeStagedLibraryAutoSelectLimit && totalLibraryItemCount <= largeStagedLibraryAutoSelectLimit)
    );
}

export function buildStagedConvertWithMossItems(
    generation: number,
    stagedImportId: string,
    stagedItems: readonly StagedConvertWithMossItem[],
    selectedByDefault: boolean,
): BatchPackageItem[] {
    return stagedItems.map((entry, index) => ({
        id: `cwm-${generation}-${entry.stagedItemId}-${index}`,
        selected: selectedByDefault,
        source: stagedConvertWithMossPackageLocation(stagedImportId, [entry.stagedItemId], entry.displayName),
        sourceName: entry.displayName,
        summary: packageSummaryFromStagedItem(entry),
        upload: null,
        localPath: null,
    }));
}

export function buildStagedConvertWithMossRequest(
    baseRequest: PackageBatchImportRequest,
    generation: number,
    destinations: ImportDestinations,
    input: {
        stagedImportId: string;
        sourceFormatLabel: string;
        libraryName: string;
        volumes: readonly StagedConvertWithMossItem[];
        items: readonly StagedConvertWithMossItem[];
        warnings: string[];
        target: DiskTreeItem | null;
    },
): PackageBatchImportRequest {
    const granularity = defaultConvertWithMossGranularity(input.target, input.volumes, input.items);
    const sourceList = granularity === 'volumes' ? input.volumes : input.items;
    const autoSelect = shouldAutoSelectStagedItems(granularity, sourceList.length, input.items.length);
    const items = buildStagedConvertWithMossItems(generation, input.stagedImportId, sourceList, autoSelect);
    const preferredStrategy: PackageBatchDestinationStrategy =
        granularity === 'volumes' && separateVolumesAvailable(items) && input.target?.kind !== 'volume'
            ? 'separate'
            : 'shared';
    const nextBase: PackageBatchImportRequest = { ...baseRequest, destinationStrategy: preferredStrategy };
    const destination = normalizedBatchDestination(nextBase, items, destinations);
    return {
        ...nextBase,
        canChangeSources: false,
        stagedConvertWithMossOrigin: {
            stagedImportId: input.stagedImportId,
            sourceFormatLabel: input.sourceFormatLabel,
            libraryName: input.libraryName,
            volumes: input.volumes,
            items: input.items,
            granularity,
            warnings: input.warnings,
        },
        items,
        filterQuery: '',
        ...destination,
        status: 'ready',
        hasUnvalidatedChanges: true,
    };
}

export function buildGranularitySwitchedRequest(
    current: PackageBatchImportRequest,
    origin: StagedConvertWithMossOrigin,
    granularity: ConvertWithMossReviewGranularity,
    generation: number,
    destinations: ImportDestinations,
): PackageBatchImportRequest | null {
    const sourceList = granularity === 'volumes' ? origin.volumes : origin.items;
    if (sourceList.length === 0) return null;
    const autoSelect = shouldAutoSelectStagedItems(granularity, sourceList.length, origin.items.length);
    const items = buildStagedConvertWithMossItems(generation, origin.stagedImportId, sourceList, autoSelect);
    const nextStrategy: PackageBatchDestinationStrategy =
        granularity === 'volumes' && separateVolumesAvailable(items) ? 'separate' : 'shared';
    const base: PackageBatchImportRequest = {
        ...current,
        stagedConvertWithMossOrigin: { ...origin, granularity },
        items,
        filterQuery: '',
        plannedPackages: [],
        plannedSelectionKey: null,
        plan: null,
        destinationStrategy: nextStrategy,
        volumeNames: {},
        renames: {},
        programSlots: {},
        opaqueSequenceActions: {},
        hasUnvalidatedChanges: true,
        status: 'ready',
        error: '',
        errorStage: null,
    };
    const destination = normalizedBatchDestination(base, items, destinations);
    return { ...base, ...destination };
}

interface UploadCallbacks {
    progress: (completedFiles: number, currentProgress: number) => void;
}

export async function uploadLocalPackageSources(
    transport: ImageTransport,
    paths: readonly string[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    const extensions = packageImportExtensionSetCopy();
    const files = await Promise.all(
        paths.map(async (path) => ({
            file: await nativeFileSource(path, extensions, 'application/octet-stream'),
            localPath: path,
        })),
    );
    return uploadPackageSources(transport, files, signal, callbacks);
}

export async function uploadDroppedPackageSources(
    transport: ImageTransport,
    files: readonly ClientUploadSource[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    return uploadPackageSources(
        transport,
        files.map((file) => ({ file, localPath: null })),
        signal,
        callbacks,
    );
}

async function uploadPackageSources(
    transport: ImageTransport,
    files: readonly { file: ClientUploadSource; localPath: string | null }[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    const staged: BatchPackageSource[] = [];
    try {
        for (const [index, item] of files.entries()) {
            const uploadKind = packageImportUploadKind(item.file.name);
            if (!uploadKind) throw new Error(`${item.file.name} is not a supported package or A3K archive`);
            const upload = await transport.uploadClientFile(
                item.file,
                uploadKind,
                (sent, total) => callbacks.progress(index, total === 0 ? 0 : sent / total),
                signal,
            );
            staged.push({
                source: upload,
                sourceName: item.file.name,
                upload,
                localPath: item.localPath,
            });
            callbacks.progress(index + 1, 0);
        }
        return staged;
    } catch (error) {
        await Promise.all(staged.map((item) => transport.releaseClientUpload(item.upload!).catch(() => undefined)));
        throw error;
    }
}

export function recordBatchPickerHistory(
    pickerHistory: { lastImportedWorkspaceFile?: unknown; lastImportedLocalPath?: string | null },
    selectedItems: readonly { source: { kind: string; reference?: unknown }; localPath: string | null }[],
): void {
    const last = selectedItems.at(-1);
    if (last?.source.kind === 'server-file') {
        pickerHistory.lastImportedWorkspaceFile = last.source.reference;
    } else if (last?.localPath) {
        pickerHistory.lastImportedLocalPath = last.localPath;
    }
}

export async function releaseBatchUploads(
    transport: Pick<ImageTransport, 'releaseClientUpload'>,
    items: readonly { upload: ClientUploadLocation | null }[],
): Promise<void> {
    await Promise.all(
        items.map((item) =>
            item.upload ? transport.releaseClientUpload(item.upload).catch(() => undefined) : Promise.resolve(),
        ),
    );
}

export async function releaseBatchResources(
    transport: Pick<
        ImageTransport,
        'releaseClientUpload' | 'releaseImagePackageImportPlan' | 'releaseConvertWithMossStagedImport'
    >,
    request: Pick<PackageBatchImportRequest, 'plan' | 'items' | 'stagedConvertWithMossOrigin'>,
): Promise<void> {
    if (request.plan) await transport.releaseImagePackageImportPlan(request.plan.planToken).catch(() => undefined);
    await releaseBatchUploads(transport, request.items);
    const stagedId = request.stagedConvertWithMossOrigin?.stagedImportId ?? null;
    if (stagedId) await transport.releaseConvertWithMossStagedImport(stagedId).catch(() => undefined);
}

export function detachBatchUploads(request: PackageBatchImportRequest): PackageBatchImportRequest {
    return {
        ...request,
        items: request.items.map((item) => ({ ...item, upload: null })),
    };
}
