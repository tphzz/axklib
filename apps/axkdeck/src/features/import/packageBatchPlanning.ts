import { stagedConvertWithMossPackageLocation } from '../../lib/storageLocations';
import type {
    ImageSessionPackageImportDestination,
    ImageSessionPackageImportPlan,
    PackageOpaqueSequenceDecision,
    PackageProgramSlotAssignment,
    PackageRename,
} from '../../lib/transport';
import type {
    BatchPackageItem,
    PackageBatchDestinationStrategy,
    PackageBatchImportRequest,
    StagedConvertWithMossOrigin,
} from './packageBatchTypes';
import { importDestination, type ImportDestinations } from './packageDestinations';

export interface BatchPlanArguments {
    destination: ImageSessionPackageImportDestination;
    renames: PackageRename[];
    programSlotAssignments: PackageProgramSlotAssignment[];
    opaqueSequenceDecisions: PackageOpaqueSequenceDecision[];
}

export function batchDecisionKey(itemId: string, nodeId: string): string {
    return `${itemId}:${nodeId}`;
}

export function separateVolumesAvailable(items: readonly BatchPackageItem[]): boolean {
    if (items.length === 0) return false;
    for (const item of items) {
        if (item.summary.packageKind !== 'VOLUME' || item.summary.rootKind !== 'VOLUME') return false;
    }
    return true;
}

export function selectedSeparateVolumesAvailable(items: readonly BatchPackageItem[]): boolean {
    let hasSelected = false;
    for (const item of items) {
        if (!item.selected) continue;
        hasSelected = true;
        if (item.summary.packageKind !== 'VOLUME' || item.summary.rootKind !== 'VOLUME') return false;
    }
    return hasSelected ? true : separateVolumesAvailable(items);
}

export function suggestedSharedVolumeName(items: readonly BatchPackageItem[]): string {
    const selected = items.filter((item) => item.selected);
    if (selected.length !== 1) return '';
    const first = selected[0]!;
    if (first.summary.stagedItemId !== null) {
        return (first.summary.rootDisplayName || first.summary.sourceVolumeName).trim().slice(0, 16);
    }
    const extension = first.sourceName.split('.').pop()?.toLowerCase() ?? '';
    if (extension !== 'a3k' && extension !== 'axkvol') return '';
    return first.summary.rootDisplayName.trim().slice(0, 16);
}

export function isCompiledConvertWithMossSelection(
    origin: StagedConvertWithMossOrigin | null | undefined,
    strategy: PackageBatchDestinationStrategy,
): boolean {
    return Boolean(origin && strategy === 'shared');
}

export function batchSelectionPlanKey(
    origin: StagedConvertWithMossOrigin | null | undefined,
    strategy: PackageBatchDestinationStrategy,
    selectedItems: readonly BatchPackageItem[],
): string {
    if (origin && strategy === 'shared') {
        return `cwm-shared:${origin.stagedImportId}:${origin.granularity}:${selectedItems
            .map((item) => item.summary.stagedItemId ?? item.id)
            .join(',')}`;
    }
    return `direct:${strategy}:${selectedItems.map((item) => item.id).join(',')}`;
}

export const maxCompiledStagedItemsPerImage = 1024;

export function compiledSelectionExceedsLimit(
    origin: StagedConvertWithMossOrigin | null | undefined,
    strategy: PackageBatchDestinationStrategy,
    selectedItems: readonly BatchPackageItem[],
): boolean {
    if (!isCompiledConvertWithMossSelection(origin, strategy)) return false;
    const counts = new Map<number, number>();
    for (const item of selectedItems) {
        const imageIndex = item.summary.sourceImageIndex ?? 0;
        const next = (counts.get(imageIndex) ?? 0) + 1;
        if (next > maxCompiledStagedItemsPerImage) return true;
        counts.set(imageIndex, next);
    }
    return false;
}

export function buildPlannedBatchTargets(
    origin: StagedConvertWithMossOrigin | null | undefined,
    strategy: PackageBatchDestinationStrategy,
    selectedItems: readonly BatchPackageItem[],
): BatchPackageItem[] {
    if (!origin || strategy !== 'shared') {
        return [...selectedItems];
    }
    const groups = new Map<number, BatchPackageItem[]>();
    for (const item of selectedItems) {
        const imageIndex = item.summary.sourceImageIndex ?? 0;
        let list = groups.get(imageIndex);
        if (!list) {
            list = [];
            groups.set(imageIndex, list);
        }
        list.push(item);
    }
    const itemsArePrograms = origin.items.some((entry) => entry.rootKind === 'PROG');
    const noun = origin.granularity === 'volumes' ? 'volumes' : itemsArePrograms ? 'programs' : 'items';
    return Array.from(groups.entries()).map(([imageIndex, groupItems]) => {
        const stagedItemIds = groupItems
            .map((item) => item.summary.stagedItemId)
            .filter((id): id is string => Boolean(id));
        const bundleId = `cwm-bundle-${imageIndex}`;
        const label =
            groupItems.length === 1
                ? groupItems[0]!.sourceName
                : `${origin.libraryName || groupItems[0]!.summary.sourceVolumeName || 'Library'} (${groupItems.length} ${noun})`;
        return {
            id: bundleId,
            selected: true,
            source: stagedConvertWithMossPackageLocation(origin.stagedImportId, stagedItemIds, label),
            sourceName: label,
            summary: {
                packageId: bundleId,
                packageKind: 'BUNDLE',
                rootKind: null,
                rootDisplayName: label,
                objectCount: groupItems.reduce((total, item) => total + item.summary.objectCount, 0),
                objectCounts: null,
                totalPayloadBytes: groupItems.reduce((total, item) => total + item.summary.totalPayloadBytes, 0),
                sourceVolumeName: groupItems[0]!.summary.sourceVolumeName,
                sourceImageIndex: imageIndex,
                stagedItemId: null,
                valid: groupItems.every((item) => item.summary.valid),
            },
            upload: null,
            localPath: null,
        };
    });
}

const batchSearchHaystackCache = new WeakMap<BatchPackageItem, string>();

function batchItemSearchHaystack(item: BatchPackageItem): string {
    let cached = batchSearchHaystackCache.get(item);
    if (cached === undefined) {
        cached = `${item.sourceName}\0${item.summary.rootDisplayName}\0${item.summary.sourceVolumeName}`.toLowerCase();
        batchSearchHaystackCache.set(item, cached);
    }
    return cached;
}

export function filterBatchItems(items: readonly BatchPackageItem[], query: string): readonly BatchPackageItem[] {
    const needle = query.trim().toLowerCase();
    if (!needle) return items;
    const filtered: BatchPackageItem[] = [];
    for (const item of items) {
        if (batchItemSearchHaystack(item).includes(needle)) filtered.push(item);
    }
    return filtered;
}

export function batchDestinationName(request: PackageBatchImportRequest, itemId: string): string {
    const item = request.items.find((candidate) => candidate.id === itemId);
    if (!item) return '';
    const packageIndex = request.items
        .filter((candidate) => candidate.selected)
        .findIndex((entry) => entry.id === itemId);
    return (
        request.volumeNames[itemId] ??
        (!request.hasUnvalidatedChanges && packageIndex >= 0
            ? request.plan?.packages.find((candidate) => candidate.packageIndex === packageIndex)?.destinationVolumeName
            : undefined) ??
        item.summary.rootDisplayName ??
        ''
    );
}

export function normalizedBatchDestination(
    request: PackageBatchImportRequest,
    items: BatchPackageItem[],
    destinations: ImportDestinations,
): Partial<PackageBatchImportRequest> {
    if (request.destinationStrategy === 'separate' && separateVolumesAvailable(items)) return {};
    const selectedVolume = destinations.volumes.find(
        (volume) =>
            volume.partitionIndex === request.destinationPartitionIndex &&
            volume.volumeName === request.destinationVolumeName,
    );
    const mode = selectedVolume ? 'existing' : request.item?.kind === 'partition' ? 'create' : 'existing';
    const partitionIndex = request.destinationPartitionIndex ?? destinations.partitions[0]?.partitionIndex ?? null;
    return {
        destinationStrategy: 'shared',
        destinationMode: mode,
        destinationPartitionIndex: selectedVolume?.partitionIndex ?? partitionIndex,
        destinationVolumeName:
            mode === 'existing' ? (selectedVolume?.volumeName ?? '') : suggestedSharedVolumeName(items),
    };
}

export function batchPlanArguments(
    request: PackageBatchImportRequest,
    planTargets: BatchPackageItem[],
): BatchPlanArguments | null {
    const sharedDestination = importDestination(
        request.destinationMode,
        request.destinationPartitionIndex,
        request.destinationVolumeName,
    );
    if (
        request.destinationPartitionIndex === null ||
        (request.destinationStrategy === 'shared' && !sharedDestination) ||
        (request.destinationStrategy === 'separate' && !separateVolumesAvailable(planTargets))
    ) {
        return null;
    }
    const packageEntries = new Map(planTargets.map((item, packageIndex) => [item.id, packageIndex]));
    const decisions = <T, R>(
        values: Record<string, T>,
        convert: (packageIndex: number, nodeId: string, value: T) => R,
    ): R[] =>
        Object.entries(values).flatMap(([key, value]) => {
            const separator = key.indexOf(':');
            const packageIndex = packageEntries.get(key.slice(0, separator));
            return separator < 0 || packageIndex === undefined
                ? []
                : [convert(packageIndex, key.slice(separator + 1), value)];
        });
    const volumeNameOverrides = planTargets
        .map((item, packageIndex) => ({
            packageIndex,
            volumeName: request.volumeNames[item.id]?.trim() ?? '',
        }))
        .filter((item) => item.volumeName.length > 0);
    return {
        destination:
            request.destinationStrategy === 'separate'
                ? {
                      kind: 'CREATE_VOLUMES_FROM_HINTS',
                      partitionIndex: request.destinationPartitionIndex,
                      volumeNameOverrides,
                  }
                : sharedDestination!,
        renames: decisions(request.renames, (packageIndex, nodeId, destinationName) => ({
            packageIndex,
            nodeId,
            destinationName: destinationName.trim(),
        })).filter((rename) => rename.destinationName.length > 0),
        programSlotAssignments: decisions(request.programSlots, (packageIndex, nodeId, destinationSlot) => ({
            packageIndex,
            nodeId,
            destinationSlot,
        })).sort(
            (left, right) =>
                left.destinationSlot - right.destinationSlot ||
                left.packageIndex - right.packageIndex ||
                left.nodeId.localeCompare(right.nodeId),
        ),
        opaqueSequenceDecisions: decisions(request.opaqueSequenceActions, (packageIndex, nodeId, action) => ({
            packageIndex,
            nodeId,
            action,
        })),
    };
}

export function mergeBatchPlanSuggestions(
    request: PackageBatchImportRequest,
    planTargets: BatchPackageItem[],
    plan: ImageSessionPackageImportPlan,
): Pick<PackageBatchImportRequest, 'volumeNames' | 'renames' | 'programSlots'> & { suggestedSlotsAdded: boolean } {
    const volumeNames = { ...request.volumeNames };
    for (const summary of plan.packages) {
        const item = planTargets[summary.packageIndex];
        if (item) volumeNames[item.id] ??= summary.destinationVolumeName;
    }
    const placementKeys = new Set(
        plan.programSlotPlacements.flatMap((placement) =>
            placement.mappings.flatMap((mapping) => {
                const item = planTargets[mapping.packageIndex];
                return item ? [batchDecisionKey(item.id, mapping.nodeId)] : [];
            }),
        ),
    );
    const renames = Object.fromEntries(Object.entries(request.renames).filter(([key]) => !placementKeys.has(key)));
    for (const action of plan.actions) {
        const item = planTargets[action.packageIndex];
        if (!item) continue;
        const key = batchDecisionKey(item.id, action.nodeId);
        if (
            !placementKeys.has(key) &&
            plan.conflicts.some(
                (conflict) => conflict.packageIndex === action.packageIndex && conflict.nodeId === action.nodeId,
            ) &&
            !renames[key]
        ) {
            renames[key] = action.destinationName;
        }
    }
    const programSlots = { ...request.programSlots };
    let suggestedSlotsAdded = false;
    for (const placement of plan.programSlotPlacements) {
        for (const mapping of placement.mappings) {
            const item = planTargets[mapping.packageIndex];
            if (!item) continue;
            const key = batchDecisionKey(item.id, mapping.nodeId);
            if (programSlots[key] === undefined) {
                programSlots[key] = mapping.destinationSlot;
                suggestedSlotsAdded = true;
            }
        }
    }
    return { volumeNames, renames, programSlots, suggestedSlotsAdded };
}

export function applySelectionToRequest(
    request: PackageBatchImportRequest,
    items: BatchPackageItem[],
): PackageBatchImportRequest {
    const nextStrategy =
        request.destinationStrategy === 'separate' && !selectedSeparateVolumesAvailable(items)
            ? 'shared'
            : request.destinationStrategy;
    const resetCompiledDecisions = isCompiledConvertWithMossSelection(
        request.stagedConvertWithMossOrigin,
        nextStrategy,
    );
    return {
        ...request,
        items,
        destinationStrategy: nextStrategy,
        ...(resetCompiledDecisions
            ? {
                  renames: {},
                  programSlots: {},
                  opaqueSequenceActions: {},
              }
            : {}),
        hasUnvalidatedChanges: true,
        error: '',
        errorStage: null,
    };
}

export function applyProgramStartToRequest(
    request: PackageBatchImportRequest,
    placementId: string,
    start: number,
): PackageBatchImportRequest | null {
    if (request.status !== 'ready' || !Number.isInteger(start)) return null;
    const placement = request.plan?.programSlotPlacements.find((candidate) => candidate.placementId === placementId);
    if (!placement || placement.mode !== 'CONTIGUOUS' || start < 1 || start + placement.requiredSlotCount - 1 > 128) {
        return null;
    }
    const planTargets =
        request.plannedPackages.length > 0 ? request.plannedPackages : request.items.filter((item) => item.selected);
    const programSlots = { ...request.programSlots };
    for (const [offset, mapping] of placement.mappings.entries()) {
        const item = planTargets[mapping.packageIndex];
        if (item) programSlots[batchDecisionKey(item.id, mapping.nodeId)] = start + offset;
    }
    return { ...request, programSlots, hasUnvalidatedChanges: true, error: '', errorStage: null };
}

export function withInlineBatchDecision(
    request: PackageBatchImportRequest,
    patch: Partial<
        Pick<PackageBatchImportRequest, 'volumeNames' | 'renames' | 'programSlots' | 'opaqueSequenceActions'>
    >,
): PackageBatchImportRequest {
    return { ...request, ...patch, hasUnvalidatedChanges: true, error: '', errorStage: null };
}

export function applyDestinationUpdateToRequest(
    request: PackageBatchImportRequest,
    update: Partial<
        Pick<
            PackageBatchImportRequest,
            'destinationStrategy' | 'destinationMode' | 'destinationPartitionIndex' | 'destinationVolumeName'
        >
    >,
): PackageBatchImportRequest {
    return {
        ...request,
        ...update,
        plan: null,
        plannedPackages: [],
        plannedSelectionKey: null,
        renames: {},
        programSlots: {},
        hasUnvalidatedChanges: true,
        status: request.items.length > 0 ? ('ready' as const) : request.status,
        error: '',
        errorStage: null,
    };
}

export function resetStaleBatchPlanRequest(request: PackageBatchImportRequest): PackageBatchImportRequest {
    return {
        ...request,
        plan: null,
        plannedPackages: [],
        plannedSelectionKey: null,
        hasUnvalidatedChanges: true,
        status: 'planning',
        error: '',
        errorStage: null,
    };
}

export function applyBatchPlanResult(
    request: PackageBatchImportRequest,
    planTargets: BatchPackageItem[],
    selectionKey: string,
    plan: ImageSessionPackageImportPlan,
    allowAutomaticProgramSlotCheck: boolean,
): { request: PackageBatchImportRequest; automaticPlanToken: string | null } {
    const merged = mergeBatchPlanSuggestions(request, planTargets, plan);
    const checkSuggestedProgramSlots =
        allowAutomaticProgramSlotCheck &&
        merged.suggestedSlotsAdded &&
        plan.programSlotPlacements.some(
            (placement) => !placement.applied && placement.mode !== 'UNAVAILABLE' && placement.mappings.length > 0,
        );
    return {
        request: {
            ...request,
            plan,
            plannedPackages: planTargets,
            plannedSelectionKey: selectionKey,
            volumeNames: merged.volumeNames,
            renames: merged.renames,
            programSlots: merged.programSlots,
            hasUnvalidatedChanges: merged.suggestedSlotsAdded,
            status: checkSuggestedProgramSlots ? 'planning' : 'ready',
            error: '',
            errorStage: null,
        },
        automaticPlanToken: checkSuggestedProgramSlots ? plan.planToken : null,
    };
}
