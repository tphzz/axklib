import type { AuditionWorkflow } from '../audition/workflow.svelte';
import type { CatalogWorkflow } from '../catalog/workflow.svelte';
import type { JobController } from '../jobs/actions';
import { validSamplerName } from '../../lib/audioImport';
import { compareNamedItems } from '../../lib/naturalSort';
import { isEffectiveProgramAssignment } from '../../lib/relationshipResolution';
import type { ImageTransport } from '../../lib/transport';
import type {
    SampleBankAssignmentBlocker,
    SampleBankAssignmentOption,
    SampleStructureItem,
    WorkspaceView,
} from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import {
    initialBankSampleFormat,
    type KnownSampleFormat,
    type ASeriesGeneration,
} from '../../lib/aSeriesPreferences.svelte';
import type { CapacityAdmission, CapacityImport, CapacityPolicy } from '../../lib/importCapacity';

interface SampleBankAssignmentDependencies {
    preferredASeriesGeneration?: () => ASeriesGeneration;
    transport: ImageTransport;
    jobs: JobController;
    catalog: CatalogWorkflow;
    audition: AuditionWorkflow;
    available: () => boolean;
    sessionId: () => number | null;
    setWorkspaceView: (view: WorkspaceView) => void;
    clearSelection: () => void;
    refreshSession: (preferred?: { partitionIndex: number; volumeName?: string }) => Promise<void>;
    setStatus: (status: string) => void;
    reportTiming: (operation: string, started: number, itemCount: number) => void;
}

export type SampleBankAssignmentTarget =
    { mode: 'new'; name: string; sampleFormat: KnownSampleFormat } | { mode: 'existing'; bankObjectId: string };

export type SampleBankCapacityCheck =
    { mode: 'new'; sampleFormat: KnownSampleFormat } | { mode: 'existing'; bankObjectId: string };

export type SampleBankCapacityStatus = 'idle' | 'checking' | 'ready' | 'error';

export interface SampleBankAssignmentRequest {
    initialSampleFormat: KnownSampleFormat;
    samples: SampleStructureItem[];
    options: SampleBankAssignmentOption[];
    blockers: SampleBankAssignmentBlocker[];
    assignedSampleCount: number;
    partitionIndex: number;
    volumeName: string;
    busy: boolean;
    error: string;
    capacityAvailable: boolean;
    capacityTarget: ASeriesGeneration;
    capacityStatus: SampleBankCapacityStatus;
    capacityAdmission: CapacityAdmission | null;
    capacityError: string;
    capacityKey: string;
}

function nonCollidingBankName(options: SampleBankAssignmentOption[]): string {
    const taken = new Set(options.map((option) => option.name.toLocaleLowerCase()));
    for (let index = 0; index < 10000; index++) {
        const candidate = `__axk_cap_${index}`;
        if (!taken.has(candidate)) return candidate;
    }
    return '__axk_cap_check';
}

export function sampleBankCapacityKey(check: SampleBankCapacityCheck, target: ASeriesGeneration): string {
    return check.mode === 'new' ? `new:${check.sampleFormat}:${target}` : `existing:${check.bankObjectId}:${target}`;
}

export class SampleBankAssignmentWorkflow {
    request = $state<SampleBankAssignmentRequest | null>(null);
    private inspectionGeneration = 0;
    private capacityCache = new Map<string, CapacityAdmission>();
    private inFlightInspection: { key: string; promise: Promise<CapacityAdmission | null> } | null = null;
    private activeSubmission: SampleBankAssignmentRequest | null = null;

    constructor(private readonly dependencies: SampleBankAssignmentDependencies) {}

    open(samples: SampleStructureItem[]): void {
        if (!this.dependencies.available() || this.dependencies.sessionId() === null || samples.length === 0) return;
        const first = samples[0]!.object;
        const valid =
            samples.length <= 127 &&
            samples.every(
                (sample) =>
                    sample.objectType === 'SBNK' &&
                    sample.object.partitionIndex === first.partitionIndex &&
                    sample.object.volumeName === first.volumeName,
            );
        if (!valid) return;
        const banks = this.dependencies.catalog.sampleBanks
            .filter(
                (bank) =>
                    bank.object.partitionIndex === first.partitionIndex && bank.object.volumeName === first.volumeName,
            )
            .toSorted(compareNamedItems);
        const selectedIds = new Set(samples.map((sample) => sample.objectId));
        const options = banks.map((bank): SampleBankAssignmentOption => {
            const memberIds = new Set(
                this.dependencies.catalog.membersForBank(bank.objectId).map((member) => member.objectId),
            );
            const selectedMemberCount = samples.filter((sample) => memberIds.has(sample.objectId)).length;
            const movedSampleCount = samples.length - selectedMemberCount;
            const reassignedSampleCount = samples.filter(
                (sample) => !memberIds.has(sample.objectId) && (sample.sampleBankObjectIds?.length ?? 0) > 0,
            ).length;
            return {
                objectId: bank.objectId,
                name: bank.name,
                sampleFormat: bank.object.sampleFormat,
                memberCount: memberIds.size,
                selectedMemberCount,
                movedSampleCount,
                reassignedSampleCount,
                finalMemberCount: memberIds.size + movedSampleCount,
            };
        });
        const preferredGeneration = this.dependencies.preferredASeriesGeneration?.() ?? 'A3000';
        const initialSampleFormat = initialBankSampleFormat(
            samples.map((sample) => sample.object.sampleFormat?.format),
            preferredGeneration,
        );
        const blockers = this.directProgramBlockers(samples, selectedIds);
        const capacityAvailable = typeof this.dependencies.transport.inspectImportCapacity === 'function';
        ++this.inspectionGeneration;
        this.capacityCache.clear();
        this.inFlightInspection = null;
        this.request = {
            initialSampleFormat,
            samples: [...samples],
            options,
            blockers,
            assignedSampleCount: samples.filter((sample) => (sample.sampleBankObjectIds?.length ?? 0) > 0).length,
            partitionIndex: first.partitionIndex,
            volumeName: first.volumeName,
            busy: false,
            error: '',
            capacityAvailable,
            capacityTarget: preferredGeneration,
            capacityStatus: 'idle',
            capacityAdmission: null,
            capacityError: '',
            capacityKey: '',
        };
        if (capacityAvailable && blockers.length === 0) {
            void this.inspectCapacity({ mode: 'new', sampleFormat: initialSampleFormat });
        }
    }

    cancel(): void {
        if (!this.request?.busy && this.activeSubmission !== this.request) {
            ++this.inspectionGeneration;
            this.capacityCache.clear();
            this.inFlightInspection = null;
            this.request = null;
        }
    }

    reset(): void {
        ++this.inspectionGeneration;
        this.capacityCache.clear();
        this.inFlightInspection = null;
        this.activeSubmission = null;
        this.request = null;
    }

    async inspectCapacity(
        check: SampleBankCapacityCheck,
        target?: ASeriesGeneration,
        options?: { force?: boolean },
    ): Promise<CapacityAdmission | null> {
        const request = this.request;
        const sessionId = this.dependencies.sessionId();
        if (!request || request.busy || sessionId === null || request.blockers.length > 0) return null;
        if (target) request.capacityTarget = target;
        const activeTarget = request.capacityTarget;
        const inspect = this.dependencies.transport.inspectImportCapacity;
        if (!inspect) {
            request.capacityAvailable = false;
            request.capacityStatus = 'idle';
            request.capacityAdmission = null;
            request.capacityError = '';
            request.capacityKey = '';
            return null;
        }
        const capacityImport = this.buildCapacityImport(request, check);
        if (!capacityImport) {
            ++this.inspectionGeneration;
            this.inFlightInspection = null;
            request.capacityStatus = 'idle';
            request.capacityAdmission = null;
            request.capacityError = '';
            request.capacityKey = '';
            return null;
        }
        const key = sampleBankCapacityKey(check, activeTarget);
        if (!options?.force) {
            const cached = this.capacityCache.get(key);
            if (cached) {
                ++this.inspectionGeneration;
                this.inFlightInspection = null;
                request.capacityStatus = 'ready';
                request.capacityAdmission = cached;
                request.capacityError = '';
                request.capacityKey = key;
                return cached;
            }
            if (this.inFlightInspection?.key === key) {
                return this.inFlightInspection.promise;
            }
            if (request.capacityStatus === 'error' && request.capacityKey === key) {
                return null;
            }
        }
        const generation = ++this.inspectionGeneration;
        request.capacityStatus = 'checking';
        request.capacityAdmission = null;
        request.capacityError = '';
        request.capacityKey = key;
        const policy: CapacityPolicy = { target: activeTarget };
        const promise = inspect
            .call(this.dependencies.transport, sessionId, capacityImport, policy)
            .then((admission) => {
                if (
                    this.request !== request ||
                    this.inspectionGeneration !== generation ||
                    this.dependencies.sessionId() !== sessionId
                ) {
                    return null;
                }
                if (admission.target !== activeTarget) {
                    request.capacityStatus = 'error';
                    request.capacityAdmission = null;
                    request.capacityError = 'Sampler load target did not match; retry capacity check.';
                    return null;
                }
                this.capacityCache.set(key, admission);
                request.capacityStatus = 'ready';
                request.capacityAdmission = admission;
                request.capacityError = '';
                request.capacityKey = key;
                return admission;
            })
            .catch((error) => {
                if (
                    this.request === request &&
                    this.inspectionGeneration === generation &&
                    this.dependencies.sessionId() === sessionId
                ) {
                    request.capacityStatus = 'error';
                    request.capacityAdmission = null;
                    request.capacityError = userFacingMessage(error);
                }
                return null;
            })
            .finally(() => {
                if (this.inFlightInspection?.key === key && this.inFlightInspection.promise === promise) {
                    this.inFlightInspection = null;
                }
            });
        this.inFlightInspection = { key, promise };
        return promise;
    }

    private buildCapacityImport(
        request: SampleBankAssignmentRequest,
        check: SampleBankCapacityCheck,
    ): CapacityImport | null {
        const sampleNames = request.samples.map((sample) => sample.name);
        if (check.mode === 'new') {
            return {
                kind: 'SAMPLE_BANK_CREATE',
                creation: {
                    partitionIndex: request.partitionIndex,
                    volumeName: request.volumeName,
                    sampleBankName: nonCollidingBankName(request.options),
                    sampleFormat: check.sampleFormat,
                    sampleNames,
                },
            };
        }
        const existing = request.options.find((option) => option.objectId === check.bankObjectId);
        if (!existing || existing.movedSampleCount === 0 || existing.finalMemberCount > 127) return null;
        return {
            kind: 'SAMPLE_BANK_ASSIGN',
            assignment: {
                partitionIndex: request.partitionIndex,
                volumeName: request.volumeName,
                sampleBankName: existing.name,
                sampleNames,
            },
        };
    }

    async submit(target: SampleBankAssignmentTarget): Promise<void> {
        const request = this.request;
        const sessionId = this.dependencies.sessionId();
        if (
            !request ||
            request.busy ||
            this.activeSubmission === request ||
            sessionId === null ||
            request.blockers.length > 0
        )
            return;

        const existing =
            target.mode === 'existing'
                ? request.options.find((option) => option.objectId === target.bankObjectId)
                : undefined;
        const name = target.mode === 'new' ? target.name.trim() : existing?.name;
        const duplicate =
            target.mode === 'new' &&
            request.options.some((option) => option.name.toLocaleLowerCase() === name?.toLocaleLowerCase());
        if (
            !name ||
            (target.mode === 'new' && (!validSamplerName(name) || duplicate)) ||
            (target.mode === 'existing' &&
                (!existing || existing.movedSampleCount === 0 || existing.finalMemberCount > 127))
        )
            return;

        this.activeSubmission = request;
        try {
            let capacityPolicy: CapacityPolicy | undefined;
            if (request.capacityAvailable && typeof this.dependencies.transport.inspectImportCapacity === 'function') {
                const activeTarget = request.capacityTarget;
                const check: SampleBankCapacityCheck =
                    target.mode === 'new'
                        ? { mode: 'new', sampleFormat: target.sampleFormat }
                        : { mode: 'existing', bankObjectId: target.bankObjectId };
                const expectedKey = sampleBankCapacityKey(check, activeTarget);
                const admission =
                    request.capacityStatus === 'ready' &&
                    request.capacityKey === expectedKey &&
                    request.capacityAdmission?.target === activeTarget
                        ? request.capacityAdmission
                        : await this.inspectCapacity(check, activeTarget);
                if (
                    this.request !== request ||
                    request.busy ||
                    this.dependencies.sessionId() !== sessionId ||
                    request.capacityTarget !== activeTarget
                )
                    return;
                if (!admission || !admission.allowed || admission.target !== activeTarget) return;
                capacityPolicy = { target: admission.target };
            }

            const preferred = { partitionIndex: request.partitionIndex, volumeName: request.volumeName };
            const started = performance.now();
            ++this.inspectionGeneration;
            this.inFlightInspection = null;
            request.busy = true;
            request.error = '';
            this.dependencies.setStatus(
                target.mode === 'new' ? `Creating Sample Bank ${name}` : `Assigning Samples to ${name}`,
            );
            try {
                await this.dependencies.audition.invalidateSession(sessionId);
                const completed = await this.dependencies.jobs.run(
                    () =>
                        target.mode === 'new'
                            ? capacityPolicy
                                ? this.dependencies.transport.startSampleBankCreation(
                                      sessionId,
                                      {
                                          ...preferred,
                                          sampleBankName: name,
                                          sampleFormat: target.sampleFormat,
                                          sampleNames: request.samples.map((sample) => sample.name),
                                      },
                                      capacityPolicy,
                                  )
                                : this.dependencies.transport.startSampleBankCreation(sessionId, {
                                      ...preferred,
                                      sampleBankName: name,
                                      sampleFormat: target.sampleFormat,
                                      sampleNames: request.samples.map((sample) => sample.name),
                                  })
                            : capacityPolicy
                              ? this.dependencies.transport.startSampleBankAssignment(
                                    sessionId,
                                    {
                                        ...preferred,
                                        sampleBankName: name,
                                        sampleNames: request.samples.map((sample) => sample.name),
                                    },
                                    capacityPolicy,
                                )
                              : this.dependencies.transport.startSampleBankAssignment(sessionId, {
                                    ...preferred,
                                    sampleBankName: name,
                                    sampleNames: request.samples.map((sample) => sample.name),
                                }),
                    (update) => {
                        if (update.progress?.label) this.dependencies.setStatus(update.progress.label);
                    },
                );
                if (completed.status !== 'completed') {
                    throw new Error(
                        completed.error ??
                            (target.mode === 'new'
                                ? 'Sample Bank creation did not complete'
                                : 'Sample Bank assignment did not complete'),
                    );
                }
                await this.dependencies.refreshSession(preferred);
                if (this.request === request) {
                    this.selectTarget(target.mode === 'existing' ? existing?.objectId : undefined, name, request);
                    this.dependencies.clearSelection();
                    this.capacityCache.clear();
                    this.inFlightInspection = null;
                    this.request = null;
                }
                this.dependencies.setStatus(
                    target.mode === 'new' ? `Created Sample Bank ${name}` : `Assigned Samples to ${name}`,
                );
                this.dependencies.reportTiming(
                    target.mode === 'new' ? 'create-sample-bank' : 'assign-sample-bank',
                    started,
                    request.samples.length,
                );
            } catch (error) {
                const message = userFacingMessage(error);
                if (this.request === request) {
                    ++this.inspectionGeneration;
                    this.capacityCache.clear();
                    this.inFlightInspection = null;
                }
                if (this.dependencies.sessionId() !== null)
                    await this.dependencies.refreshSession(preferred).catch(() => undefined);
                if (this.request === request) {
                    request.capacityStatus = 'idle';
                    request.capacityAdmission = null;
                    request.capacityError = '';
                    request.capacityKey = '';
                    request.busy = false;
                    request.error = message;
                }
                this.dependencies.setStatus(message);
            }
        } finally {
            if (this.activeSubmission === request) this.activeSubmission = null;
        }
    }

    private directProgramBlockers(
        samples: SampleStructureItem[],
        selectedIds: ReadonlySet<string>,
    ): SampleBankAssignmentBlocker[] {
        return this.dependencies.catalog.relationships
            .filter(
                (relationship) =>
                    isEffectiveProgramAssignment(relationship) &&
                    relationship.relationshipType === 'PROG_ASSIGNMENT_TO_SBNK' &&
                    Boolean(relationship.targetObjectId && selectedIds.has(relationship.targetObjectId)),
            )
            .map((relationship): SampleBankAssignmentBlocker => {
                const sample = samples.find((item) => item.objectId === relationship.targetObjectId)!;
                const program = this.dependencies.catalog.programs.find(
                    (item) => item.objectId === relationship.sourceObjectId,
                );
                return {
                    sampleName: sample.name,
                    programName: program ? `${program.slot}: ${program.name}` : '(unresolved)',
                };
            })
            .filter(
                (blocker, index, all) =>
                    all.findIndex(
                        (candidate) =>
                            candidate.sampleName === blocker.sampleName &&
                            candidate.programName === blocker.programName,
                    ) === index,
            );
    }

    private selectTarget(objectId: string | undefined, name: string, request: SampleBankAssignmentRequest): void {
        this.dependencies.setWorkspaceView('sample-banks');
        const refreshedTarget =
            this.dependencies.catalog.sampleBanks.find((bank) => bank.objectId === objectId) ??
            this.dependencies.catalog.sampleBanks.find(
                (bank) =>
                    bank.object.partitionIndex === request.partitionIndex &&
                    bank.object.volumeName === request.volumeName &&
                    bank.name === name,
            );
        if (!refreshedTarget) return;
        this.dependencies.catalog.selectedBankId = refreshedTarget.objectId;
        this.dependencies.catalog.inspectorObjectId = refreshedTarget.objectId;
        this.dependencies.catalog.editorObjectIds['sample-banks'] = refreshedTarget.objectId;
    }
}
