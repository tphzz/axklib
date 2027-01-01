import type { CatalogWorkflow } from '../catalog/workflow.svelte';
import type { AuditionWorkflow } from '../audition/workflow.svelte';
import type { JobController } from '../jobs/actions';
import type {
    ImageTransport,
    ObjectRenameMutation,
    PartitionMutation,
    PlacementRepairInspection,
    PlacementRepairScope,
    VolumeDeletionInspection,
    VolumeMutation,
} from '../../lib/transport';
import type {
    DiskTreeItem,
    ImageTreeAction,
    ObjectRenameTarget,
    SampleStructureItem,
    WorkspaceView,
} from '../../lib/types';
import type { ASeriesGeneration } from '../../lib/aSeriesPreferences.svelte';
import { userFacingMessage } from '../../lib/userFacingMessage';
import { VolumeActionExecution } from './volumeActionExecution.svelte';
import {
    SampleBankAssignmentWorkflow,
    type SampleBankAssignmentRequest,
    type SampleBankAssignmentTarget,
    type SampleBankCapacityCheck,
} from './sampleBankAssignmentWorkflow.svelte';

interface MutationWorkflowDependencies {
    confirmEditorLeave?: () => Promise<boolean>;
    preferredASeriesGeneration?: () => ASeriesGeneration;
    transport: ImageTransport;
    jobs: JobController;
    catalog: CatalogWorkflow;
    audition: AuditionWorkflow;
    sessionId: () => number | null;
    imageOpen: () => boolean;
    workspaceView: () => WorkspaceView;
    setWorkspaceView: (view: WorkspaceView) => void;
    clearSelection: () => void;
    refreshSession: (
        preferred?: { partitionIndex: number; volumeName?: string },
        mode?: 'reload' | 'editor',
    ) => Promise<void>;
    setStatus: (status: string) => void;
    reportTiming: (operation: string, started: number, itemCount: number) => void;
}

interface ObjectSelectionSnapshot {
    view: WorkspaceView;
    programId: string;
    sequenceId: string;
    bankId: string;
    bankMemberId: string;
    sampleId: string;
    bankWaveDataId: string;
    sampleWaveDataId: string;
    waveDataId: string;
    inspectorId: string;
    editorIds: Record<WorkspaceView, string>;
}

export class MutationWorkflow {
    private volumeActionGeneration = 0;
    private placementRepairGeneration = 0;
    private readonly sampleBankAssignment: SampleBankAssignmentWorkflow;
    private readonly volumeExecution: VolumeActionExecution;
    private readonly objectExecution: VolumeActionExecution;
    volumeAvailable = $state(false);
    partitionAvailable = $state(false);
    objectRenameAvailable = $state(false);
    volumeAction = $state<{ items: DiskTreeItem[]; action: ImageTreeAction } | null>(null);
    private volumeInspectionBusy = $state(false);
    private volumeInspectionError = $state('');
    volumeDeletionInspection = $state<VolumeDeletionInspection | null>(null);
    placementRepairRequest = $state<{
        item: DiskTreeItem;
        scope: PlacementRepairScope;
        inspection: PlacementRepairInspection | null;
        busy: boolean;
        phase: 'inspecting' | 'idle' | 'repairing';
        error: string;
        message: string;
    } | null>(null);
    objectRenameRequest = $state<{ target: ObjectRenameTarget } | null>(null);
    constructor(private readonly dependencies: MutationWorkflowDependencies) {
        this.volumeExecution = new VolumeActionExecution(dependencies.transport, dependencies.jobs);
        this.objectExecution = new VolumeActionExecution(dependencies.transport, dependencies.jobs);
        this.sampleBankAssignment = new SampleBankAssignmentWorkflow({
            ...dependencies,
            available: () => this.objectRenameAvailable,
        });
    }

    get volumeActionBusy(): boolean {
        return this.volumeInspectionBusy || this.volumeExecution.busy;
    }
    get volumeActionLocked(): boolean {
        return this.volumeInspectionBusy || this.volumeExecution.locked;
    }
    get volumeActionCanDismiss(): boolean {
        return !this.volumeInspectionBusy && this.volumeExecution.canDismiss;
    }
    get volumeActionPhase() {
        return this.volumeInspectionBusy ? ('checking' as const) : this.volumeExecution.phase;
    }
    get volumeActionError(): string {
        return this.volumeInspectionError || this.volumeExecution.error;
    }
    get volumeActionRecovery() {
        return this.volumeExecution.recovery;
    }
    async recoverVolumeAction(): Promise<void> {
        await this.volumeExecution.recover();
        if (this.volumeActionError) this.dependencies.setStatus(this.volumeActionError);
    }

    get objectRenameBusy(): boolean {
        return this.objectExecution.busy;
    }
    get objectRenameCanDismiss(): boolean {
        return this.objectExecution.canDismiss;
    }
    get objectRenamePhase() {
        return this.objectExecution.phase;
    }
    get objectRenameError(): string {
        return this.objectExecution.error;
    }
    get objectRenameRecovery() {
        return this.objectExecution.recovery;
    }
    async recoverObjectRename(): Promise<void> {
        await this.objectExecution.recover();
        if (this.objectRenameError) this.dependencies.setStatus(this.objectRenameError);
    }

    get sampleBankAssignmentRequest(): SampleBankAssignmentRequest | null {
        return this.sampleBankAssignment.request;
    }

    setCapabilities(capabilities: {
        volumeMutationsAvailable: boolean;
        partitionMutationsAvailable: boolean;
        objectRenameAvailable: boolean;
    }): void {
        this.volumeAvailable = capabilities.volumeMutationsAvailable;
        this.partitionAvailable = capabilities.partitionMutationsAvailable;
        this.objectRenameAvailable = capabilities.objectRenameAvailable;
    }

    async requestVolumeAction(item: DiskTreeItem, action: ImageTreeAction): Promise<boolean> {
        if (!this.volumeActionCanDismiss) return false;
        const session = this.dependencies.sessionId();
        if (this.dependencies.confirmEditorLeave && !(await this.dependencies.confirmEditorLeave())) return false;
        if (session !== this.dependencies.sessionId() || !this.volumeActionCanDismiss) return false;
        if (action === 'repair-placement') return this.requestPlacementRepair(item);
        const partitionAction = action === 'rename-partition';
        if (partitionAction && (!this.partitionAvailable || item.kind !== 'partition')) return false;
        if (!partitionAction && !this.volumeAvailable) return false;
        if (action === 'add-volume' && item.kind !== 'partition') return false;
        if ((action === 'rename-volume' || action === 'delete-volume') && item.kind !== 'volume') return false;
        this.volumeExecution.reset();
        this.volumeInspectionError = '';
        this.volumeDeletionInspection = null;
        const request = { items: [item], action };
        const generation = ++this.volumeActionGeneration;
        this.volumeAction = request;
        if (action === 'delete-volume') void this.inspectVolumeDeletion(request, generation);
        return true;
    }

    async requestVolumeDeletion(items: DiskTreeItem[]): Promise<boolean> {
        if (!this.volumeActionCanDismiss) return false;
        if (!this.volumeAvailable || items.length === 0) return false;
        const uniqueItems = new Map<string, DiskTreeItem>();
        for (const item of items) {
            if (item.kind !== 'volume' || item.partitionIndex === undefined) return false;
            uniqueItems.set(`${item.partitionIndex}\0${item.name}`, item);
        }
        if (uniqueItems.size !== items.length) return false;
        const session = this.dependencies.sessionId();
        if (this.dependencies.confirmEditorLeave && !(await this.dependencies.confirmEditorLeave())) return false;
        if (session !== this.dependencies.sessionId() || !this.volumeActionCanDismiss) return false;
        this.volumeExecution.reset();
        this.volumeInspectionError = '';
        this.volumeDeletionInspection = null;
        const request = { items: [...items], action: 'delete-volume' as const };
        const generation = ++this.volumeActionGeneration;
        this.volumeAction = request;
        void this.inspectVolumeDeletion(request, generation);
        return true;
    }

    async requestObjectRename(target: ObjectRenameTarget): Promise<void> {
        if (!this.objectRenameAvailable || this.dependencies.sessionId() === null || !this.objectRenameCanDismiss)
            return;
        const session = this.dependencies.sessionId();
        if (this.dependencies.confirmEditorLeave && !(await this.dependencies.confirmEditorLeave())) return;
        if (session !== this.dependencies.sessionId() || !this.objectRenameCanDismiss) return;
        this.objectExecution.reset();
        this.objectRenameRequest = { target };
    }

    requestSampleBankAssignment(samples: SampleStructureItem[]): void {
        this.sampleBankAssignment.open(samples);
    }

    cancelSampleBankAssignment(): void {
        this.sampleBankAssignment.cancel();
    }

    submitSampleBankAssignment(target: SampleBankAssignmentTarget): Promise<void> {
        return this.sampleBankAssignment.submit(target);
    }

    inspectSampleBankAssignmentCapacity(
        check: SampleBankCapacityCheck,
        target?: ASeriesGeneration,
        options?: { force?: boolean },
    ): Promise<void> {
        return this.sampleBankAssignment.inspectCapacity(check, target, options).then(() => undefined);
    }

    cancelVolumeAction(): void {
        if (this.volumeActionCanDismiss) {
            ++this.volumeActionGeneration;
            this.volumeAction = null;
            this.volumeDeletionInspection = null;
            this.volumeExecution.reset();
        }
    }

    cancelPlacementRepair(): void {
        if (!this.placementRepairRequest?.busy) {
            ++this.placementRepairGeneration;
            this.placementRepairRequest = null;
        }
    }

    async submitPlacementRepair(recoveryVolumeName?: string): Promise<void> {
        const request = this.placementRepairRequest;
        const sessionId = this.dependencies.sessionId();
        if (!request?.inspection?.canRepair || request.busy || sessionId === null) return;
        const generation = this.placementRepairGeneration;
        const repairCount = request.inspection.repairObjectCount;
        const partitionIndex = request.scope.partitionIndex;
        const preferredVolumeName =
            request.scope.kind === 'VOLUME' ? request.scope.volumeName : recoveryVolumeName?.trim();
        const started = performance.now();
        request.busy = true;
        request.phase = 'repairing';
        request.error = '';
        request.message = '';
        this.dependencies.setStatus('Repairing object placement');
        try {
            await this.dependencies.audition.invalidateSession(sessionId);
            const completed = await this.dependencies.jobs.run(
                () =>
                    this.dependencies.transport.startPlacementRepair(
                        sessionId,
                        request.scope,
                        request.scope.kind === 'PARTITION' ? preferredVolumeName : undefined,
                    ),
                (update) => {
                    if (update.progress?.label) this.dependencies.setStatus(update.progress.label);
                },
            );
            if (completed.status !== 'completed') {
                throw new Error(completed.error ?? 'Object placement repair did not complete');
            }
            await this.dependencies.refreshSession({ partitionIndex, volumeName: preferredVolumeName });
            if (!this.isCurrentPlacementRepair(generation)) return;
            const refreshedSessionId = this.dependencies.sessionId();
            if (refreshedSessionId === null) throw new Error('Image session is no longer available');
            request.inspection = await this.dependencies.transport.inspectPlacement(refreshedSessionId, request.scope);
            const repairedObjects = `${repairCount} ${repairCount === 1 ? 'object' : 'objects'}`;
            const blockedCount = request.inspection.blockedObjectCount;
            request.message =
                blockedCount > 0
                    ? `Repaired ${repairedObjects}. ${blockedCount} ambiguous ${blockedCount === 1 ? 'object remains' : 'objects remain'} unchanged.`
                    : `Repaired placement for ${repairedObjects}.`;
            this.dependencies.setStatus(request.message);
            this.dependencies.reportTiming('repair-object-placement', started, repairCount);
        } catch (error) {
            if (this.isCurrentPlacementRepair(generation)) {
                request.error = userFacingMessage(error);
                this.dependencies.setStatus(request.error);
            }
            if (this.dependencies.sessionId() !== null) {
                await this.dependencies
                    .refreshSession({ partitionIndex, volumeName: preferredVolumeName })
                    .catch(() => undefined);
            }
        } finally {
            if (this.isCurrentPlacementRepair(generation)) {
                request.busy = false;
                request.phase = 'idle';
            }
        }
    }

    cancelObjectRename(): void {
        if (this.objectRenameCanDismiss) {
            this.objectRenameRequest = null;
            this.objectExecution.reset();
        }
    }

    reset(): void {
        ++this.volumeActionGeneration;
        this.volumeAvailable = false;
        this.partitionAvailable = false;
        this.objectRenameAvailable = false;
        this.volumeAction = null;
        this.volumeInspectionBusy = false;
        this.volumeExecution.reset();
        this.volumeInspectionError = '';
        this.volumeDeletionInspection = null;
        ++this.placementRepairGeneration;
        this.placementRepairRequest = null;
        this.objectRenameRequest = null;
        this.objectExecution.reset();
        this.sampleBankAssignment.reset();
    }

    async submitVolumeAction(name: string): Promise<void> {
        if (!this.volumeAction || this.volumeActionLocked || !this.dependencies.imageOpen()) return;
        const requested = this.volumeAction;
        if (requested.action === 'delete-volume' && !this.volumeDeletionInspection?.canDelete) return;
        const primaryItem = requested.items[0];
        if (!primaryItem) return;
        const partitionIndex = primaryItem.partitionIndex;
        if (partitionIndex === undefined) return;
        const volumeMutations: VolumeMutation[] =
            requested.action === 'add-volume'
                ? [{ kind: 'add', partitionIndex, volumeName: name }]
                : requested.action === 'rename-volume'
                  ? [
                        {
                            kind: 'rename',
                            partitionIndex,
                            volumeName: primaryItem.name,
                            newVolumeName: name,
                        },
                    ]
                  : requested.action === 'delete-volume'
                    ? requested.items.map((item) => ({
                          kind: 'delete' as const,
                          partitionIndex: item.partitionIndex!,
                          volumeName: item.name,
                      }))
                    : [];
        const partitionMutation: PartitionMutation | null =
            requested.action === 'rename-partition'
                ? {
                      kind: 'rename',
                      partitionIndex,
                      partitionName: primaryItem.name,
                      newPartitionName: name,
                  }
                : null;
        const preferredVolumeName =
            requested.action === 'add-volume' || requested.action === 'rename-volume' ? name : undefined;
        const preserveEditor =
            requested.action === 'rename-volume' && primaryItem.id === this.dependencies.catalog.activeVolumeId;

        this.volumeInspectionError = '';
        const writingStatus =
            requested.action === 'add-volume'
                ? 'Adding volume'
                : requested.action === 'delete-volume'
                  ? `Deleting ${requested.items.length} ${requested.items.length === 1 ? 'volume' : 'volumes'}`
                  : requested.action === 'rename-partition'
                    ? 'Renaming partition'
                    : 'Renaming volume';
        this.dependencies.setStatus('Checking image change');
        const sessionId = this.dependencies.sessionId();
        if (sessionId === null) {
            this.volumeInspectionError = 'Image session is no longer available';
            return;
        }
        const started = performance.now();
        const generation = this.volumeActionGeneration;
        await this.volumeExecution.run(
            async () => {
                await this.dependencies.audition.invalidateSession(sessionId);
                return partitionMutation
                    ? this.dependencies.transport.startPartitionMutation(sessionId, partitionMutation)
                    : this.dependencies.transport.startVolumeMutations(sessionId, volumeMutations);
            },
            async () => {
                if (!this.isCurrentVolumeAction(generation)) return;
                const preferred = { partitionIndex, volumeName: preferredVolumeName };
                if (preserveEditor) await this.dependencies.refreshSession(preferred, 'editor');
                else await this.dependencies.refreshSession(preferred);
                if (!this.isCurrentVolumeAction(generation)) return;
                ++this.volumeActionGeneration;
                this.volumeAction = null;
                this.dependencies.reportTiming(requested.action, started, requested.items.length);
            },
            (update) => {
                if (this.isCurrentVolumeAction(generation) && update.progress?.label)
                    this.dependencies.setStatus(update.progress.label);
            },
            () => this.dependencies.setStatus(writingStatus),
        );
        if (this.isCurrentVolumeAction(generation) && this.volumeActionError)
            this.dependencies.setStatus(this.volumeActionError);
    }

    private async inspectVolumeDeletion(
        requested: { items: DiskTreeItem[]; action: ImageTreeAction },
        generation: number,
    ): Promise<void> {
        const sessionId = this.dependencies.sessionId();
        if (sessionId === null) {
            if (this.isCurrentVolumeAction(generation)) {
                this.volumeInspectionError = 'Image session is no longer available';
            }
            return;
        }
        this.volumeInspectionBusy = true;
        this.dependencies.setStatus('Checking volume relationships');
        try {
            const inspection = await this.dependencies.transport.inspectVolumeDeletion(
                sessionId,
                requested.items.map((item) => ({
                    partitionIndex: item.partitionIndex!,
                    volumeName: item.name,
                })),
            );
            if (this.isCurrentVolumeAction(generation)) this.volumeDeletionInspection = inspection;
        } catch (error) {
            if (this.isCurrentVolumeAction(generation)) {
                this.volumeInspectionError = userFacingMessage(error);
                this.dependencies.setStatus(this.volumeActionError);
            }
        } finally {
            if (this.isCurrentVolumeAction(generation)) {
                this.volumeInspectionBusy = false;
            }
        }
    }

    private requestPlacementRepair(item: DiskTreeItem): boolean {
        if (item.partitionIndex === undefined || this.dependencies.sessionId() === null) return false;
        if (item.kind === 'partition' && !this.partitionAvailable) return false;
        if (item.kind === 'volume' && !this.volumeAvailable) return false;
        if (item.kind !== 'partition' && item.kind !== 'volume') return false;
        const scope: PlacementRepairScope =
            item.kind === 'volume'
                ? { kind: 'VOLUME', partitionIndex: item.partitionIndex, volumeName: item.name }
                : { kind: 'PARTITION', partitionIndex: item.partitionIndex };
        const request = {
            item,
            scope,
            inspection: null,
            busy: true,
            phase: 'inspecting' as const,
            error: '',
            message: '',
        };
        const generation = ++this.placementRepairGeneration;
        this.placementRepairRequest = request;
        void this.inspectPlacementRepair(scope, generation);
        return true;
    }

    private async inspectPlacementRepair(scope: PlacementRepairScope, generation: number): Promise<void> {
        const sessionId = this.dependencies.sessionId();
        if (sessionId === null) return;
        this.dependencies.setStatus('Inspecting object placement');
        try {
            const inspection = await this.dependencies.transport.inspectPlacement(sessionId, scope);
            if (this.isCurrentPlacementRepair(generation)) this.placementRepairRequest!.inspection = inspection;
        } catch (error) {
            if (this.isCurrentPlacementRepair(generation)) {
                this.placementRepairRequest!.error = userFacingMessage(error);
                this.dependencies.setStatus(this.placementRepairRequest!.error);
            }
        } finally {
            if (this.isCurrentPlacementRepair(generation)) {
                this.placementRepairRequest!.busy = false;
                this.placementRepairRequest!.phase = 'idle';
            }
        }
    }

    private isCurrentPlacementRepair(generation: number): boolean {
        return this.placementRepairRequest !== null && this.placementRepairGeneration === generation;
    }

    private isCurrentVolumeAction(generation: number): boolean {
        return this.volumeAction !== null && this.volumeActionGeneration === generation;
    }

    async submitObjectRename(name: string): Promise<void> {
        const request = this.objectRenameRequest;
        const sessionId = this.dependencies.sessionId();
        if (!request || this.objectExecution.locked || sessionId === null) return;
        const target = request.target;
        const selection = this.captureObjectSelection();
        const preferred = {
            partitionIndex: target.object.partitionIndex,
            volumeName: target.object.volumeName,
        };
        const started = performance.now();
        const current = () => this.objectRenameRequest === request && this.dependencies.sessionId() === sessionId;
        this.dependencies.setStatus(`Renaming ${target.name}`);
        await this.objectExecution.run(
            async () => {
                await this.dependencies.audition.invalidateSession(sessionId);
                return this.dependencies.transport.startObjectRename(
                    sessionId,
                    this.objectRenameMutation(target, name),
                );
            },
            async () => {
                if (!current()) return;
                await this.dependencies.refreshSession(preferred, 'editor');
                if (!current()) return;
                this.restoreObjectSelection(selection, target.object.key);
                this.objectRenameRequest = null;
                this.dependencies.setStatus(`Renamed ${target.name} to ${name}`);
                this.dependencies.reportTiming('rename-object', started, 1);
            },
            (update) => {
                if (current() && update.progress?.label) this.dependencies.setStatus(update.progress.label);
            },
            () => {
                if (current()) this.dependencies.setStatus(`Renaming ${target.name}`);
            },
        );
        if (current() && this.objectRenameError) this.dependencies.setStatus(this.objectRenameError);
    }

    private captureObjectSelection(): ObjectSelectionSnapshot {
        const catalog = this.dependencies.catalog;
        return {
            view: this.dependencies.workspaceView(),
            programId: catalog.selectedProgramId,
            sequenceId: catalog.selectedSequenceId,
            bankId: catalog.selectedBankId,
            bankMemberId: catalog.selectedBankMemberId,
            sampleId: catalog.selectedSampleId,
            bankWaveDataId: catalog.selectedBankWaveDataId,
            sampleWaveDataId: catalog.selectedSampleWaveDataId,
            waveDataId: catalog.selectedWaveDataId,
            inspectorId: catalog.inspectorObjectId,
            editorIds: { ...catalog.editorObjectIds },
        };
    }

    private restoreObjectSelection(snapshot: ObjectSelectionSnapshot, renamedObjectId: string): void {
        const catalog = this.dependencies.catalog;
        const exists = (objectId: string): boolean => Boolean(objectId && catalog.objectsById.has(objectId));
        this.dependencies.setWorkspaceView(snapshot.view);
        catalog.selectedProgramId = exists(snapshot.programId) ? snapshot.programId : '';
        catalog.selectedSequenceId = exists(snapshot.sequenceId) ? snapshot.sequenceId : '';
        catalog.selectedBankId = exists(snapshot.bankId) ? snapshot.bankId : '';
        catalog.selectedBankMemberId = exists(snapshot.bankMemberId) ? snapshot.bankMemberId : '';
        catalog.selectedSampleId = exists(snapshot.sampleId) ? snapshot.sampleId : '';
        catalog.selectedBankWaveDataId = exists(snapshot.bankWaveDataId) ? snapshot.bankWaveDataId : '';
        catalog.selectedSampleWaveDataId = exists(snapshot.sampleWaveDataId) ? snapshot.sampleWaveDataId : '';
        catalog.selectedWaveDataId = exists(snapshot.waveDataId) ? snapshot.waveDataId : '';
        catalog.inspectorObjectId = exists(renamedObjectId)
            ? renamedObjectId
            : exists(snapshot.inspectorId)
              ? snapshot.inspectorId
              : '';
        catalog.editorObjectIds = {
            programs: exists(snapshot.editorIds.programs) ? snapshot.editorIds.programs : '',
            sequences: exists(snapshot.editorIds.sequences) ? snapshot.editorIds.sequences : '',
            'sample-banks': exists(snapshot.editorIds['sample-banks']) ? snapshot.editorIds['sample-banks'] : '',
            samples: exists(snapshot.editorIds.samples) ? snapshot.editorIds.samples : '',
            'wave-data': exists(snapshot.editorIds['wave-data']) ? snapshot.editorIds['wave-data'] : '',
        };
    }

    private objectRenameMutation(target: ObjectRenameTarget, name: string): ObjectRenameMutation {
        const common = {
            partitionIndex: target.object.partitionIndex,
            volumeName: target.object.volumeName,
        };
        if (target.kind === 'program') {
            return {
                ...common,
                kind: 'program',
                programNumber: target.programNumber,
                newProgramName: name,
            };
        }
        if (target.kind === 'sample-bank') {
            return {
                ...common,
                kind: 'sample-bank',
                sampleBankName: target.name,
                newSampleBankName: name,
            };
        }
        if (target.kind === 'sample') {
            return {
                ...common,
                kind: 'sample',
                sampleName: target.name,
                newSampleName: name,
            };
        }
        if (target.kind === 'sequence') {
            return {
                ...common,
                kind: 'sequence',
                sequenceName: target.name,
                newSequenceName: name,
            };
        }
        return {
            ...common,
            kind: 'wave-data',
            waveformName: target.name,
            newWaveformName: name,
        };
    }
}
