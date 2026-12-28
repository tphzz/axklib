import { selectLocalPackages } from '../../lib/nativePackages';
import type { ClientUploadSource } from '../../lib/clientUploadSource';
import { packageImportExtensions } from '../../lib/packageImportMedia';
import type { ClientUploadLocation } from '../../lib/storageLocations';
import type { StagedConvertWithMossItem } from '../../lib/convertWithMoss';
import type { ImageSessionPackageImportPlan, PackageOpaqueSequenceDecision } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { reportError } from '../../lib/diagnostics';
import { userFacingMessage } from '../../lib/userFacingMessage';
import {
    collectImportDestinations,
    type ImportDestinationMode,
    type ImportPartitionOption,
    type ImportVolumeOption,
} from './packageDestinations';
import {
    applyDestinationUpdateToRequest,
    applyProgramStartToRequest,
    applySelectionToRequest,
    batchDecisionKey,
    batchDestinationName,
    batchPlanArguments,
    batchSelectionPlanKey,
    buildPlannedBatchTargets,
    mergeBatchPlanSuggestions,
    normalizedBatchDestination,
    separateVolumesAvailable,
    suggestedSharedVolumeName,
} from './packageBatchPlanning';
import {
    buildGranularitySwitchedRequest,
    buildStagedConvertWithMossRequest,
    createInitialPackageBatchRequest,
    packageSummaryFromInspection,
    uploadDroppedPackageSources,
    uploadLocalPackageSources,
    type BatchPackageSource,
} from './packageBatchSources';
import type {
    BatchPackageItem,
    ConvertWithMossReviewGranularity,
    PackageBatchImportDependencies,
    PackageBatchDestinationStrategy,
    PackageBatchImportRequest,
} from './packageBatchTypes';
import { ImportCompletion } from './importCompletion.svelte';

const maximumBatchPackages = 256;

export class PackageBatchImportWorkflow {
    request = $state<PackageBatchImportRequest | null>(null);
    readonly completion: ImportCompletion;
    private generation = 0;
    private abortController: AbortController | null = null;
    private plannedSelectionKey: string | null = null;

    constructor(private readonly dependencies: PackageBatchImportDependencies) {
        this.completion = new ImportCompletion(dependencies.transport, dependencies.jobs);
    }

    dropAvailable(): boolean {
        return this.dependencies.mutationsAvailable?.() ?? false;
    }

    partitionOptions(): ImportPartitionOption[] {
        return this.destinations().partitions;
    }

    volumeOptions(): ImportVolumeOption[] {
        return this.destinations().volumes;
    }

    canUseSeparateVolumes(): boolean {
        return this.request ? separateVolumesAvailable(this.request.items.filter((item) => item.selected)) : false;
    }

    open(item: DiskTreeItem | null): void {
        if (this.request?.status === 'applying') return;
        const previousStagedId = this.request?.stagedConvertWithMossOrigin?.stagedImportId ?? null;
        this.completion.reset();
        ++this.generation;
        this.abortController?.abort();
        this.abortController = null;
        this.plannedSelectionKey = null;
        if (previousStagedId) void this.releaseStagedImport(previousStagedId);
        this.request = createInitialPackageBatchRequest(item, this.destinations());
    }

    openStagedConvertWithMoss(input: {
        stagedImportId: string;
        sourceFormatLabel: string;
        libraryName: string;
        volumes: readonly StagedConvertWithMossItem[];
        items: readonly StagedConvertWithMossItem[];
        warnings: string[];
        target: DiskTreeItem | null;
    }): void {
        if (this.request?.status === 'applying') {
            void this.releaseStagedImport(input.stagedImportId);
            return;
        }
        this.open(input.target);
        if (!this.request) {
            void this.releaseStagedImport(input.stagedImportId);
            return;
        }
        const built = buildStagedConvertWithMossRequest(this.request, this.generation, this.destinations(), input);
        this.request = built.request;
        if (built.autoSelect) void this.replan();
    }

    setConvertWithMossGranularity(granularity: ConvertWithMossReviewGranularity): void {
        const request = this.request;
        const origin = request?.stagedConvertWithMossOrigin;
        if (!request || !origin || request.status === 'applying' || origin.granularity === granularity) return;
        const generation = ++this.generation;
        const built = buildGranularitySwitchedRequest(request, origin, granularity, generation, this.destinations());
        if (!built) return;
        const previousPlan = request.plan;
        this.plannedSelectionKey = null;
        this.request = built.request;
        void this.releasePlan(previousPlan);
        if (built.autoSelect) void this.replan();
    }

    setFilterQuery(query: string): void {
        if (!this.request || this.request.status === 'applying') return;
        this.request = { ...this.request, filterQuery: query };
    }

    setItemsSelected(itemIds: readonly string[], selected: boolean): void {
        if (!this.request || this.request.status !== 'ready' || itemIds.length === 0) return;
        const idSet = new Set(itemIds);
        let changed = false;
        const items = this.request.items.map((item) => {
            if (!idSet.has(item.id) || item.selected === selected) return item;
            changed = true;
            return { ...item, selected };
        });
        if (changed) this.request = applySelectionToRequest(this.request, items);
    }

    setDestinationStrategy(strategy: PackageBatchDestinationStrategy): void {
        const request = this.request;
        if (!request || request.status === 'applying' || request.destinationStrategy === strategy) return;
        if (strategy === 'separate' && !separateVolumesAvailable(request.items.filter((item) => item.selected))) return;
        this.updateDestination({ destinationStrategy: strategy });
    }

    setDestinationMode(mode: ImportDestinationMode): void {
        const request = this.request;
        if (!request || request.status === 'applying' || request.destinationMode === mode) return;
        const destinations = this.destinations();
        this.updateDestination({
            destinationStrategy: 'shared',
            destinationMode: mode,
            destinationPartitionIndex:
                request.destinationPartitionIndex ?? destinations.partitions[0]?.partitionIndex ?? null,
            destinationVolumeName: mode === 'existing' ? '' : suggestedSharedVolumeName(request.items),
        });
    }

    setExistingVolume(partitionIndex: number | null, volumeName: string): void {
        const request = this.request;
        if (!request || request.status === 'applying') return;
        this.updateDestination({
            destinationStrategy: 'shared',
            destinationMode: 'existing',
            destinationPartitionIndex: partitionIndex,
            destinationVolumeName: volumeName,
        });
    }

    setDestinationPartition(partitionIndex: number): void {
        const request = this.request;
        if (!request || request.status === 'applying') return;
        this.updateDestination({
            destinationPartitionIndex: partitionIndex,
            ...(request.destinationStrategy === 'shared' && request.destinationMode === 'existing'
                ? { destinationVolumeName: '' }
                : {}),
        });
    }

    setDestinationVolumeName(volumeName: string): void {
        const request = this.request;
        if (!request || request.status === 'applying') return;
        this.updateDestination({ destinationVolumeName: volumeName.slice(0, 16) });
    }

    renameVolume(itemId: string, name: string): void {
        if (!this.request || this.request.status !== 'ready') return;
        const current = this.destinationName(itemId);
        if (current === name) return;
        this.request = {
            ...this.request,
            volumeNames: { ...this.request.volumeNames, [itemId]: name },
            hasUnvalidatedChanges: true,
        };
    }

    rename(itemId: string, nodeId: string, name: string): void {
        if (!this.request || this.request.status !== 'ready') return;
        const key = batchDecisionKey(itemId, nodeId);
        if (this.request.renames[key] === name) return;
        this.request = {
            ...this.request,
            renames: { ...this.request.renames, [key]: name },
            hasUnvalidatedChanges: true,
        };
    }

    programSlot(itemId: string, nodeId: string, slot: number): void {
        if (!this.request || this.request.status !== 'ready' || !Number.isInteger(slot) || slot < 1 || slot > 128) {
            return;
        }
        const key = batchDecisionKey(itemId, nodeId);
        if (this.request.programSlots[key] === slot) return;
        this.request = {
            ...this.request,
            programSlots: { ...this.request.programSlots, [key]: slot },
            hasUnvalidatedChanges: true,
        };
    }

    programStart(placementId: string, start: number): void {
        if (!this.request) return;
        const updated = applyProgramStartToRequest(this.request, placementId, start);
        if (updated) this.request = updated;
    }

    setSelected(itemId: string, selected: boolean): void {
        if (!this.request || this.request.status !== 'ready') return;
        const item = this.request.items.find((candidate) => candidate.id === itemId);
        if (!item || item.selected === selected) return;
        const items = this.request.items.map((c) => (c.id === itemId ? { ...c, selected } : c));
        this.request = applySelectionToRequest(this.request, items);
    }

    setAllSelected(selected: boolean): void {
        if (!this.request || this.request.status !== 'ready') return;
        if (this.request.items.every((item) => item.selected === selected)) return;
        this.request = applySelectionToRequest(
            this.request,
            this.request.items.map((item) => ({ ...item, selected })),
        );
    }

    opaqueSequenceAction(itemId: string, nodeId: string, action: PackageOpaqueSequenceDecision['action']): void {
        if (!this.request || this.request.status !== 'ready') return;
        const key = batchDecisionKey(itemId, nodeId);
        if (this.request.opaqueSequenceActions[key] === action) return;
        this.request = {
            ...this.request,
            opaqueSequenceActions: { ...this.request.opaqueSequenceActions, [key]: action },
            hasUnvalidatedChanges: true,
        };
    }

    destinationName(itemId: string): string {
        return this.request ? batchDestinationName(this.request, itemId) : '';
    }

    async chooseWorkspace(): Promise<void> {
        if (!this.request) return;
        const selections = await this.dependencies.picker.chooseFiles(
            'Choose axklib packages',
            [...packageImportExtensions],
            {
                parentDialog: 'package-import',
                initialDirectory: this.dependencies.pickerHistory.lastDirectory,
                initialFile: this.dependencies.pickerHistory.lastImportedWorkspaceFile,
                ondirectorychange: (directory) => (this.dependencies.pickerHistory.lastDirectory = directory),
            },
        );
        if (!selections?.length || !this.request) return;
        if (selections.length > maximumBatchPackages) {
            this.request = {
                ...this.request,
                error: `Select at most ${maximumBatchPackages} packages at once`,
            };
            return;
        }
        await this.loadSources(
            selections.map((source) => ({ source, sourceName: source.displayName, upload: null, localPath: null })),
        );
    }

    async chooseLocal(closeOnCancel = false): Promise<void> {
        if (!this.request || !this.dependencies.isDesktop) return;
        try {
            const paths = await selectLocalPackages(this.dependencies.pickerHistory.lastImportedLocalPath);
            if (!paths.length) {
                if (closeOnCancel) await this.close();
                return;
            }
            if (!this.request) return;
            if (paths.length > maximumBatchPackages) {
                this.request = {
                    ...this.request,
                    error: `Select at most ${maximumBatchPackages} packages at once`,
                };
                return;
            }
            await this.stageSources(paths.length, (signal, progress) =>
                uploadLocalPackageSources(this.dependencies.transport, paths, signal, { progress }),
            );
        } catch (error) {
            if (!this.request) return;
            reportError('Import local packages failed', error);
            this.request = { ...this.request, status: 'choosing', error: userFacingMessage(error) };
        }
    }

    async requestDroppedFiles(files: ClientUploadSource[], item: DiskTreeItem | null): Promise<void> {
        if (!this.dropAvailable() || files.length === 0) return;
        this.open(item);
        if (files.length > maximumBatchPackages) {
            this.request = {
                ...this.request!,
                canChangeSources: false,
                error: `Drop at most ${maximumBatchPackages} packages at once`,
            };
            return;
        }
        this.request = {
            ...this.request!,
            canChangeSources: false,
        };
        try {
            await this.stageSources(files.length, (signal, progress) =>
                uploadDroppedPackageSources(this.dependencies.transport, files, signal, { progress }),
            );
        } catch (error) {
            if (this.request) {
                this.request = { ...this.request, status: 'choosing', error: userFacingMessage(error) };
            }
        }
    }

    private async stageSources(
        totalFiles: number,
        load: (
            signal: AbortSignal,
            progress: (completedFiles: number, currentProgress: number) => void,
        ) => Promise<BatchPackageSource[]>,
    ): Promise<void> {
        if (!this.request) return;
        const controller = new AbortController();
        this.abortController?.abort();
        this.abortController = controller;
        const generation = ++this.generation;
        let staged: BatchPackageSource[] = [];
        this.request = {
            ...this.request,
            status: 'loading',
            totalFiles,
            completedFiles: 0,
            progress: 0,
            error: '',
        };
        try {
            staged = await load(controller.signal, (completedFiles, currentProgress) => {
                if (generation !== this.generation || !this.request) return;
                this.request = { ...this.request, completedFiles, progress: completedFiles + currentProgress };
            });
            if (this.abortController === controller) this.abortController = null;
            if (generation !== this.generation || !this.request) {
                await Promise.all(staged.map((source) => this.releaseUpload(source.upload)));
                return;
            }
            await this.loadSources(staged, generation);
        } catch (error) {
            await Promise.all(staged.map((source) => this.releaseUpload(source.upload)));
            if (this.abortController === controller) this.abortController = null;
            throw error;
        }
    }

    async replan(): Promise<void> {
        const request = this.request;
        const selectedItems = request?.items.filter((item) => item.selected) ?? [];
        if (!request || selectedItems.length === 0 || request.status === 'applying') return;
        const selectionKey = batchSelectionPlanKey(
            request.stagedConvertWithMossOrigin,
            request.destinationStrategy,
            selectedItems,
        );
        const canReplacePlan = request.plan !== null && selectionKey === this.plannedSelectionKey;
        const generation = ++this.generation;
        if (!canReplacePlan && request.plan) {
            this.request = { ...request, status: 'planning', error: '' };
            await this.releasePlan(request.plan);
            if (generation !== this.generation || !this.request) return;
            this.request = { ...this.request, plan: null, plannedPackages: [], plannedSelectionKey: null };
            this.plannedSelectionKey = null;
        }
        await this.plan(generation, canReplacePlan ? request.plan?.planToken : undefined);
    }

    async apply(): Promise<void> {
        const request = this.request;
        const selectedItems = request?.items.filter((item) => item.selected) ?? [];
        const sessionId = this.dependencies.sessionId();
        if (
            !request?.plan?.valid ||
            request.status !== 'ready' ||
            request.hasUnvalidatedChanges ||
            selectedItems.length === 0 ||
            sessionId === null ||
            request.destinationPartitionIndex === null
        ) {
            return;
        }
        const generation = ++this.generation;
        let resourcesReleased = false;
        this.request = { ...request, status: 'applying', error: '' };
        this.dependencies.setStatus(`Importing ${selectedItems.length} packages`);
        try {
            const capacityPolicy = await this.completion.capacity.review(async () => request.plan!.capacity);
            if (!capacityPolicy) {
                this.request = { ...request, status: 'ready' };
                return;
            }
            await this.dependencies.invalidateSession(sessionId);
            await this.completion.run(
                () => this.dependencies.transport.startImagePackageImport(request.plan!.planToken),
                async () => {
                    if (generation !== this.generation) return;
                    const last = selectedItems.at(-1);
                    if (last?.source.kind === 'server-file') {
                        this.dependencies.pickerHistory.lastImportedWorkspaceFile = last.source.reference;
                    } else if (last?.localPath) {
                        this.dependencies.pickerHistory.lastImportedLocalPath = last.localPath;
                    }
                    if (!resourcesReleased) {
                        for (const item of request.items) await this.releaseUpload(item.upload);
                        await this.releasePlan(request.plan);
                        await this.releaseStagedImport(request.stagedConvertWithMossOrigin?.stagedImportId ?? null);
                        resourcesReleased = true;
                    }
                    await this.dependencies.refreshSession({
                        partitionIndex: request.destinationPartitionIndex!,
                        volumeName: request.plan!.packages[0]?.destinationVolumeName,
                    });
                    if (generation !== this.generation) return;
                    this.request = null;
                    this.dependencies.setStatus(`Imported ${selectedItems.length} packages`);
                },
                (update) => update.progress?.label && this.dependencies.setStatus(update.progress.label),
            );
            if (generation === this.generation) await this.syncCompletion();
        } catch (error) {
            const message = userFacingMessage(error);
            this.dependencies.setStatus(message);
            if (generation === this.generation && this.request) {
                this.request = { ...this.request, status: 'ready', error: message };
            }
        }
    }

    private isStalePlanError(errorCode: string | undefined): boolean {
        return errorCode === 'image_revision_stale' || errorCode === 'package_plan_stale';
    }

    private async recoverStalePlan(request: PackageBatchImportRequest, generation: number): Promise<void> {
        if (generation !== this.generation || !this.request) return;
        this.request = {
            ...request,
            plan: null,
            plannedPackages: [],
            plannedSelectionKey: null,
            hasUnvalidatedChanges: true,
            status: 'planning',
            error: '',
        };
        this.plannedSelectionKey = null;
        await this.releasePlan(request.plan);
        try {
            await this.dependencies.refreshSession({ partitionIndex: request.destinationPartitionIndex! });
            if (generation !== this.generation || !this.request) return;
            this.request = { ...this.request, status: 'ready' };
            this.dependencies.setStatus('Image changed; review the import again');
        } catch (error) {
            if (generation !== this.generation || !this.request) return;
            const message = userFacingMessage(error);
            this.request = { ...this.request, status: 'ready', error: message };
            this.dependencies.setStatus(message);
        }
    }

    async recoverCompletion(): Promise<void> {
        const generation = this.generation;
        await this.completion.recover();
        if (generation === this.generation) await this.syncCompletion();
    }

    private async syncCompletion(): Promise<void> {
        if (!this.request) return;
        if (this.completion.phase === 'idle' && this.isStalePlanError(this.completion.failure?.errorCode)) {
            this.completion.reset();
            await this.recoverStalePlan(this.request, this.generation);
            return;
        }
        const error = this.completion.message;
        if (this.completion.phase === 'idle') this.completion.reset();
        this.request = { ...this.request, status: this.completion.phase === 'idle' ? 'ready' : 'applying', error };
        this.dependencies.setStatus(error);
    }

    async close(): Promise<void> {
        if (this.request?.status === 'applying' && this.completion.phase !== 'refresh-failed') return;
        const request = this.request;
        this.request = null;
        ++this.generation;
        this.abortController?.abort();
        this.abortController = null;
        if (!request) return;
        this.plannedSelectionKey = null;
        await this.releasePlan(request.plan);
        await Promise.all(request.items.map((item) => this.releaseUpload(item.upload)));
        await this.releaseStagedImport(request.stagedConvertWithMossOrigin?.stagedImportId ?? null);
    }

    private async loadSources(sources: BatchPackageSource[], existingGeneration?: number): Promise<void> {
        if (!this.request) return;
        const previous = this.request;
        await this.releasePlan(previous.plan);
        await Promise.all(previous.items.map((item) => this.releaseUpload(item.upload)));
        this.plannedSelectionKey = null;
        const generation = existingGeneration ?? ++this.generation;
        this.request = {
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
            totalFiles: sources.length,
            progress: 0,
            error: '',
        };
        const items: BatchPackageItem[] = [];
        try {
            for (const [index, source] of sources.entries()) {
                const inspection = await this.dependencies.transport.inspectPackage(source.source, false);
                if (!inspection.valid) {
                    throw new Error(`${source.sourceName} is not a valid portable package or A3K archive`);
                }
                items.push({
                    ...source,
                    id: `batch-${generation}-${index}`,
                    selected: true,
                    summary: packageSummaryFromInspection(inspection),
                });
                if (generation !== this.generation || !this.request) {
                    await Promise.all(sources.map((item) => this.releaseUpload(item.upload)));
                    return;
                }
                this.request = { ...this.request, items: [...items], completedFiles: index + 1 };
            }
            const destination = normalizedBatchDestination(this.request, items, this.destinations());
            this.request = {
                ...this.request,
                ...destination,
                status: 'ready',
                hasUnvalidatedChanges: true,
            };
        } catch (error) {
            await Promise.all(sources.map((item) => this.releaseUpload(item.upload)));
            if (generation !== this.generation || !this.request) return;
            reportError('Inspect package batch failed', error);
            this.request = { ...this.request, items: [], status: 'choosing', error: userFacingMessage(error) };
        }
    }

    private async plan(generation: number, replacePlanToken?: string): Promise<void> {
        try {
            const automaticPlanToken = await this.planOnce(generation, replacePlanToken, true);
            if (automaticPlanToken) await this.planOnce(generation, automaticPlanToken, false);
        } catch (error) {
            if (generation === this.generation && this.request) {
                this.request = { ...this.request, status: 'ready', error: userFacingMessage(error) };
            }
        }
    }

    private async planOnce(
        generation: number,
        replacePlanToken: string | undefined,
        allowAutomaticProgramSlotCheck: boolean,
    ): Promise<string | null> {
        const request = this.request;
        const sessionId = this.dependencies.sessionId();
        const selectedItems = request?.items.filter((item) => item.selected) ?? [];
        const planTargets = request
            ? buildPlannedBatchTargets(request.stagedConvertWithMossOrigin, request.destinationStrategy, selectedItems)
            : [];
        const arguments_ = request ? batchPlanArguments(request, planTargets) : null;
        if (!request || planTargets.length === 0 || sessionId === null || !arguments_) {
            if (request && generation === this.generation) {
                this.request = { ...request, status: 'ready', hasUnvalidatedChanges: true };
            }
            return null;
        }
        if (generation !== this.generation) return null;
        const selectionKey = batchSelectionPlanKey(
            request.stagedConvertWithMossOrigin,
            request.destinationStrategy,
            selectedItems,
        );
        this.request = { ...request, status: 'planning', error: '' };
        const plan = await this.dependencies.transport.planImagePackageImport(
            sessionId,
            planTargets.map((item) => item.source),
            arguments_.destination,
            arguments_.renames,
            arguments_.programSlotAssignments,
            replacePlanToken,
            arguments_.opaqueSequenceDecisions,
            this.completion.capacity.policy(),
        );
        if (generation !== this.generation || !this.request) {
            await this.releasePlan(plan);
            return null;
        }
        const merged = mergeBatchPlanSuggestions(request, planTargets, plan);
        const checkSuggestedProgramSlots =
            allowAutomaticProgramSlotCheck &&
            merged.suggestedSlotsAdded &&
            plan.programSlotPlacements.some(
                (placement) => !placement.applied && placement.mode !== 'UNAVAILABLE' && placement.mappings.length > 0,
            );
        this.request = {
            ...this.request,
            plan,
            plannedPackages: planTargets,
            plannedSelectionKey: selectionKey,
            volumeNames: merged.volumeNames,
            renames: merged.renames,
            programSlots: merged.programSlots,
            hasUnvalidatedChanges: merged.suggestedSlotsAdded,
            status: checkSuggestedProgramSlots ? 'planning' : 'ready',
            error: '',
        };
        this.plannedSelectionKey = selectionKey;
        return checkSuggestedProgramSlots ? plan.planToken : null;
    }

    private updateDestination(
        update: Partial<
            Pick<
                PackageBatchImportRequest,
                'destinationStrategy' | 'destinationMode' | 'destinationPartitionIndex' | 'destinationVolumeName'
            >
        >,
    ): void {
        const request = this.request;
        if (!request || request.status === 'applying') return;
        const previousPlan = request.plan;
        ++this.generation;
        this.plannedSelectionKey = null;
        this.request = applyDestinationUpdateToRequest(request, update);
        void this.releasePlan(previousPlan);
    }

    private destinations() {
        return collectImportDestinations(this.dependencies.sourceItems?.() ?? []);
    }

    private async releasePlan(plan: ImageSessionPackageImportPlan | null): Promise<void> {
        if (plan)
            await this.dependencies.transport.releaseImagePackageImportPlan(plan.planToken).catch(() => undefined);
    }

    private async releaseUpload(upload: ClientUploadLocation | null): Promise<void> {
        if (upload) await this.dependencies.transport.releaseClientUpload(upload).catch(() => undefined);
    }

    private async releaseStagedImport(stagedImportId: string | null): Promise<void> {
        if (stagedImportId) {
            await this.dependencies.transport.releaseConvertWithMossStagedImport(stagedImportId).catch(() => undefined);
        }
    }
}
