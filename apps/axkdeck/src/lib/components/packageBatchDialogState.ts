import type { ImportCompletion } from '../../features/import/importCompletion.svelte';
import { maxCompiledStagedItemsPerImage } from '../../features/import/packageBatchPlanning';
import type {
    BatchPackageItem,
    PackageBatchDestinationStrategy,
    PackageBatchErrorStage,
} from '../../features/import/packageBatchTypes';
import { formatStoredSize } from '../formatBytes';
import { isImportSpaceConflict } from '../importCapacity';
import type { ImageSessionPackageImportPlan } from '../transport';

const renameConflictCodes = new Set([
    'SFS_NAME_CONFLICT',
    'SFS_TARGET_NAME_AMBIGUOUS',
    'FAT12_NAME_CONFLICT',
    'FAT12_TARGET_NAME_AMBIGUOUS',
    'ISO9660_NAME_CONFLICT',
    'ISO9660_TARGET_NAME_AMBIGUOUS',
]);

export function resolveDisplayPlan(input: {
    plan: ImageSessionPackageImportPlan | null;
    plannedSelectionKey: string | null;
    currentSelectionKey: string;
    plannedPackages: readonly BatchPackageItem[];
    selectedItems: readonly BatchPackageItem[];
}): ImageSessionPackageImportPlan | null {
    const { plan, plannedSelectionKey, currentSelectionKey, plannedPackages, selectedItems } = input;
    if (!plan) return null;
    if (plannedSelectionKey !== null) {
        if (plannedSelectionKey !== currentSelectionKey) return null;
        const expectedCount = plannedPackages.length > 0 ? plannedPackages.length : selectedItems.length;
        return plan.packages.length === expectedCount ? plan : null;
    }
    if (plan.packages.length !== selectedItems.length) return null;
    return plan.packages.every(
        (summary, packageIndex) =>
            summary.packageIndex === packageIndex &&
            summary.packageId === selectedItems[packageIndex]?.summary.packageId,
    )
        ? plan
        : null;
}

export function resolveBatchPlanConflicts(displayPlan: ImageSessionPackageImportPlan | null): {
    actionableRenameCount: number;
    visibleConflicts: ImageSessionPackageImportPlan['conflicts'];
} {
    if (!displayPlan) return { actionableRenameCount: 0, visibleConflicts: [] };
    const placementNodes = new Set(
        displayPlan.programSlotPlacements.flatMap((placement) =>
            placement.mappings.map((mapping) => `${mapping.packageIndex}:${mapping.nodeId}`),
        ),
    );
    const actionableRenameNodes = new Set(
        displayPlan.actions
            .filter((action) => action.actions.includes('CONFLICT'))
            .map((action) => `${action.packageIndex}:${action.nodeId}`),
    );
    const visibleConflicts = displayPlan.conflicts.filter(
        (conflict) =>
            !isImportSpaceConflict(conflict) &&
            conflict.code !== 'OPAQUE_SEQUENCE_DECISION_REQUIRED' &&
            conflict.code !== 'SFS_RECORD_CAPACITY_EXHAUSTED' &&
            !(
                renameConflictCodes.has(conflict.code) &&
                (placementNodes.has(`${conflict.packageIndex}:${conflict.nodeId}`) ||
                    actionableRenameNodes.has(`${conflict.packageIndex}:${conflict.nodeId}`))
            ),
    );
    return { actionableRenameCount: actionableRenameNodes.size, visibleConflicts };
}

export function formatBatchSummaryDetail(input: {
    compiledCwmShared: boolean;
    compiledBundleCount: number;
    destinationStrategy: PackageBatchDestinationStrategy;
    destinationVolumeName: string;
    selectedCount: number;
    itemNounPlural: string;
    hasDisplayPlan: boolean;
    totalObjects: number;
    totalPayload: number;
}): string {
    if (input.compiledCwmShared) {
        if (input.selectedCount === 0) {
            return `Select ${input.itemNounPlural} below to compile into one deduplicated package`;
        }
        const bundleNoun = input.compiledBundleCount === 1 ? 'package' : 'packages';
        const destSuffix = input.destinationVolumeName ? ` for ${input.destinationVolumeName}` : '';
        const estimateNote = input.hasDisplayPlan ? '' : ' (estimated before deduplication)';
        return `Compiled into ${input.compiledBundleCount} deduplicated ${bundleNoun}${destSuffix} · ${input.totalObjects} objects · ${formatStoredSize(input.totalPayload)}${estimateNote}`;
    }
    return `${
        input.destinationStrategy === 'separate'
            ? `${input.selectedCount} volume${input.selectedCount === 1 ? '' : 's'} will be created`
            : `${input.selectedCount} package${input.selectedCount === 1 ? '' : 's'} will be imported into one volume`
    } · ${input.totalObjects} objects · ${formatStoredSize(input.totalPayload)}`;
}

export type PackageBatchCalloutVariant =
    'choosing' | 'review' | 'apply' | 'unconfirmed' | 'checking' | 'refresh-failed' | 'refreshing';

export interface PackageBatchCalloutState {
    variant: PackageBatchCalloutVariant;
    message: string;
}

export interface PackageBatchFooterState {
    text: string;
    tone: 'danger' | 'warning' | 'default';
}

export function isBatchRecoveryPhase(
    phase: ImportCompletion['phase'],
): phase is 'unconfirmed' | 'checking' | 'refresh-failed' | 'refreshing' {
    return phase === 'unconfirmed' || phase === 'checking' || phase === 'refresh-failed' || phase === 'refreshing';
}

export function resolveBatchCalloutState(input: {
    completionPhase: ImportCompletion['phase'];
    completionMessage: string;
    error: string;
    errorStage: PackageBatchErrorStage | null;
    status: 'choosing' | 'loading' | 'planning' | 'ready' | 'applying';
    itemCount: number;
}): PackageBatchCalloutState | null {
    if (isBatchRecoveryPhase(input.completionPhase)) {
        const detail = input.completionMessage || input.error;
        return detail ? { variant: input.completionPhase, message: detail } : null;
    }
    if (!input.error) return null;
    const resolvedStage: PackageBatchErrorStage =
        input.errorStage ?? (input.itemCount === 0 && input.status === 'choosing' ? 'choosing' : 'review');
    return { variant: resolvedStage, message: input.error };
}

export function resolveBatchFooterState(input: {
    completionPhase: ImportCompletion['phase'];
    completionMessage: string;
    completionCapacityTarget: string;
    status: 'choosing' | 'loading' | 'planning' | 'ready' | 'applying';
    busy: boolean;
    calloutState: PackageBatchCalloutState | null;
    hasUnvalidatedChanges: boolean;
    selectedCount: number;
    compiledSelectionTooLarge: boolean;
    itemNounSingular: string;
    itemNounPlural: string;
    displayPlan: ImageSessionPackageImportPlan | null;
    plan: ImageSessionPackageImportPlan | null;
    visibleConflictCount: number;
    spaceConflictCount?: number;
    canImport: boolean;
}): PackageBatchFooterState {
    if (input.completionPhase === 'completed' || input.completionPhase === 'warnings') {
        return { text: input.completionMessage || 'Import complete', tone: 'default' };
    }
    const recovery = isBatchRecoveryPhase(input.completionPhase);
    const spaceConflictCount = input.spaceConflictCount ?? 0;
    const capacityTargetLabel = input.plan?.capacity.target === 'A3000' ? 'a3k' : 'a4k/a5k';
    let statusText: string;
    if (recovery && input.completionMessage) {
        statusText = input.completionMessage;
    } else if (input.status === 'loading') {
        statusText = 'Preparing packages…';
    } else if (input.status === 'planning') {
        statusText = 'Reviewing import';
    } else if (input.status === 'applying') {
        statusText = 'Importing packages…';
    } else if (input.calloutState) {
        if (input.calloutState.variant === 'apply') {
            statusText = 'Import failed — no changes were written';
        } else if (input.calloutState.variant === 'choosing') {
            statusText = 'Could not load packages — see error details above';
        } else if (input.calloutState.variant === 'review') {
            statusText = 'Review failed — see error details above';
        } else {
            statusText = input.completionMessage || input.calloutState.message;
        }
    } else if (input.hasUnvalidatedChanges) {
        if (input.selectedCount === 0) {
            statusText = `Select at least one ${input.itemNounSingular}`;
        } else if (input.compiledSelectionTooLarge) {
            statusText = `Select at most ${maxCompiledStagedItemsPerImage} ${input.itemNounPlural} per image, or switch to Volumes`;
        } else {
            statusText = input.displayPlan ? 'Review import issues' : 'Review changes before importing';
        }
    } else if (input.plan && input.plan.capacity.target !== input.completionCapacityTarget) {
        statusText =
            input.selectedCount === 0
                ? `Select at least one ${input.itemNounSingular}`
                : 'Review changes before importing';
    } else if (input.visibleConflictCount > 0) {
        statusText = `${input.visibleConflictCount} ${input.visibleConflictCount === 1 ? 'issue prevents' : 'issues prevent'} import`;
    } else if (spaceConflictCount > 0) {
        statusText =
            spaceConflictCount === 1
                ? 'Not enough space on destination partition'
                : `${spaceConflictCount} partitions lack space`;
    } else if (input.plan && !input.plan.capacity.allowed) {
        statusText = `Does not fit ${capacityTargetLabel} sampler load target`;
    } else if (input.canImport) {
        statusText = 'Ready to import';
    } else if (input.plan) {
        statusText = 'Review import issues';
    } else {
        statusText = 'Choose packages to import';
    }

    const text = recovery
        ? input.completionMessage || statusText
        : input.completionMessage && input.completionPhase !== 'idle'
          ? input.completionMessage
          : statusText;

    const postReviewBlocked =
        !input.busy &&
        !input.hasUnvalidatedChanges &&
        input.selectedCount > 0 &&
        Boolean(input.plan) &&
        input.plan?.capacity.target === input.completionCapacityTarget &&
        !input.canImport;

    const tone: 'danger' | 'warning' | 'default' = recovery
        ? 'warning'
        : !input.busy && input.calloutState
          ? 'danger'
          : postReviewBlocked
            ? 'danger'
            : 'default';

    return { text, tone };
}
