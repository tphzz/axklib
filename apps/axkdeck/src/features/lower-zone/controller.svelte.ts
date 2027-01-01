import type { ImageTransport, ObjectDetail } from '../../lib/transport';
import type { AuditionWorkflow } from '../audition/workflow.svelte';
import type { ObjectEditorDocument, ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
import type { MappingController } from '../program-mapping/controller.svelte';
import type { MappingAudition } from '../program-mapping/audition';
import { BankDraft } from '../devices/a-series/bank/draft.svelte';
import { loadEditorAudio } from '../object-editor/audioSource';
import { draftPlaybackPlan, prepareSampleDraft } from '../devices/a-series/sample/audition';
import { sourceFrame } from '../devices/a-series/sample/geometry';
import { sampleSnapshot } from '../../lib/objectEditing';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { LowerZoneASeriesMeta, LowerZoneShellContext, LowerZoneWorkspaceMeta } from './context';
import type {
    LowerZoneAuditionSnapshot,
    LowerZoneCommand,
    LowerZoneHostAdapter,
    LowerZoneRpcReply,
    LowerZoneStateMessage,
} from './protocol';
import {
    applySyncDraftCommand,
    buildComparisonEntries,
    buildDocumentSnapshot,
    buildIdleState,
    buildWindowContext,
} from './snapshot';

interface ControllerDependencies {
    transport: ImageTransport;
    editors: ObjectEditorWorkflow;
    audition: AuditionWorkflow;
    mappings: MappingController[];
    mappingAudio: MappingAudition;
    sessionId: () => number | null;
    onStatus?: (message: string) => void;
}

interface ActiveDraftRun {
    objectId: string;
    start: number;
    length: number;
    speed: number;
    outputRate: number;
    sourceRate: number;
    gain?: GainNode;
}

export class LowerZoneController implements LowerZoneShellContext {
    available = $state(false);
    detached = $state(false);
    readonly isDetachedWindow = false;

    workspaceMeta = $state.raw<LowerZoneWorkspaceMeta>({
        mode: 'device',
        documentFormatId: null,
        workspaceView: 'programs',
        imageName: '',
        volumeName: '',
        liveUsbAccess: null,
        selection: null,
    });
    aSeriesMeta = $state.raw<LowerZoneASeriesMeta | null>(null);
    activeDocument = $state.raw<ObjectEditorDocument | null>(null);

    private readonly owner = crypto.randomUUID();
    private adapter: LowerZoneHostAdapter | undefined;
    private stopCommands: (() => void) | undefined;
    private stopReattached: (() => void) | undefined;
    private version = 0;
    private ackedClientSeq = 0;
    private authorizedAuditions = new Set<string>();
    private draftRun: ActiveDraftRun | null = null;
    private playheadTimer: ReturnType<typeof setInterval> | null = null;
    private draftPlayRequest = 0;
    private activeMappingTokens = new Set<string>();
    private lastPublishedKey = '';
    private windowOpen = false;
    private openGeneration = 0;
    private commandQueue: Promise<void> = Promise.resolve();

    constructor(private readonly deps: ControllerDependencies) {}

    get canDetach(): boolean {
        return this.available && !this.detached;
    }

    async connect(adapter: LowerZoneHostAdapter): Promise<void> {
        this.dispose();
        this.adapter = adapter;
        this.stopCommands = await adapter.listenCommands((command) => {
            if (
                command.kind === 'rpcObjectDetail' ||
                command.kind === 'rpcPreview' ||
                command.kind === 'rpcPrepareAuditionBundle' ||
                command.kind === 'rpcDeleteAudition' ||
                command.kind === 'auditionVolume' ||
                command.kind === 'mappingRelease'
            ) {
                void this.handleCommand(command);
                return;
            }
            this.commandQueue = this.commandQueue.then(() => this.handleCommand(command)).catch(() => undefined);
        });
        this.stopReattached = await adapter.listenReattached(() => {
            this.handleExternalReattach();
        });
        this.available = true;
    }

    dispose(): void {
        this.stopPlayheadTimer();
        this.releaseDraftRun();
        this.releaseMappingTokens();
        this.openGeneration++;
        this.windowOpen = false;
        if (this.detached && this.adapter) {
            void this.adapter.close().catch(() => undefined);
        }
        this.revokeAllAuditions();
        this.stopCommands?.();
        this.stopReattached?.();
        this.stopCommands = undefined;
        this.stopReattached = undefined;
        this.adapter = undefined;
        this.available = false;
        this.detached = false;
    }

    setWorkspaceMeta(meta: LowerZoneWorkspaceMeta): void {
        this.workspaceMeta = meta;
    }

    setASeriesMeta(meta: LowerZoneASeriesMeta | null): void {
        this.aSeriesMeta = meta;
    }

    detach(): void {
        if (!this.available || !this.adapter) return;
        if (this.detached) {
            this.focus();
            return;
        }
        this.deps.audition.unlock();
        const generation = ++this.openGeneration;
        this.windowOpen = false;
        this.detached = true;
        this.lastPublishedKey = '';
        void this.adapter
            .open()
            .then(() => {
                if (!this.detached || generation !== this.openGeneration) return;
                this.windowOpen = true;
                return this.publishNow();
            })
            .catch((error) => {
                if (generation !== this.openGeneration) return;
                this.windowOpen = false;
                this.cleanupDetachedState();
                this.detached = false;
                this.deps.onStatus?.(`Could not open detached editor window: ${userFacingMessage(error)}`);
            });
    }

    reattach(): void {
        if (!this.detached) return;
        this.openGeneration++;
        this.windowOpen = false;
        this.cleanupDetachedState();
        this.detached = false;
        void this.adapter?.close().catch(() => undefined);
    }

    focus(): void {
        if (!this.detached || !this.adapter) return;
        void this.adapter.focus().catch(() => undefined);
    }

    handleSessionChange(sessionId: number | null): void {
        if (sessionId === null && this.detached) {
            this.reattach();
        }
    }

    private stateKey(message: LowerZoneStateMessage): string {
        return JSON.stringify({
            ackedClientSeq: message.ackedClientSeq,
            sessionId: message.sessionId,
            windowContext: message.windowContext,
            idle: message.idle,
            selection: message.selection,
            assignmentQuery: message.assignmentQuery,
            multiPartContext: message.multiPartContext,
            document: message.document,
            comparisonCount: message.comparisonCount,
            comparisonStatus: message.comparisonStatus,
            comparisonEntries: message.comparisonEntries,
            editorsLocked: message.editorsLocked,
            audition: message.audition,
        });
    }

    publishIfChanged(): void {
        if (!this.detached || !this.windowOpen || !this.adapter) return;
        const message = this.buildStateMessage();
        const key = this.stateKey(message);
        if (key === this.lastPublishedKey) return;
        this.lastPublishedKey = key;
        void this.adapter.publish(message).catch(() => undefined);
    }

    async publishNow(reply?: LowerZoneRpcReply): Promise<void> {
        if (!this.detached || !this.adapter) return;
        const message = this.buildStateMessage(reply);
        if (!reply) this.lastPublishedKey = this.stateKey(message);
        await this.adapter.publish(message).catch(() => undefined);
    }

    private handleExternalReattach(): void {
        if (!this.detached) return;
        this.openGeneration++;
        this.windowOpen = false;
        this.cleanupDetachedState();
        this.detached = false;
    }

    private cleanupDetachedState(): void {
        this.activeDocument?.draft.endGesture();
        this.stopPlayheadTimer();
        this.releaseDraftRun();
        this.releaseMappingTokens();
        this.revokeAllAuditions();
        this.lastPublishedKey = '';
        this.deps.editors.visible = false;
    }

    private releaseDraftRun(): void {
        this.draftPlayRequest++;
        if (this.draftRun) {
            this.draftRun.gain?.disconnect();
            this.draftRun = null;
        }
    }

    private releaseMappingTokens(): void {
        for (const token of this.activeMappingTokens) {
            this.deps.mappingAudio.release(token);
        }
        this.activeMappingTokens.clear();
    }

    private revokeAllAuditions(): void {
        if (!this.adapter) {
            this.authorizedAuditions.clear();
            return;
        }
        for (const id of this.authorizedAuditions) {
            void this.adapter.authorizeAudition(id, 0).catch(() => undefined);
        }
        this.authorizedAuditions.clear();
    }

    private startPlayheadTimer(): void {
        this.stopPlayheadTimer();
        this.playheadTimer = setInterval(() => {
            if (!this.detached || !this.draftRun || this.deps.audition.state.status !== 'playing') {
                this.stopPlayheadTimer();
                if (this.draftRun && this.deps.audition.state.status !== 'playing') {
                    this.releaseDraftRun();
                    void this.publishNow();
                }
                return;
            }
            void this.publishNow();
        }, 33);
    }

    private stopPlayheadTimer(): void {
        if (this.playheadTimer !== null) {
            clearInterval(this.playheadTimer);
            this.playheadTimer = null;
        }
    }

    private buildAuditionSnapshot(): LowerZoneAuditionSnapshot {
        const state = this.deps.audition.state;
        const status: LowerZoneAuditionSnapshot['status'] =
            state.status === 'preparing' || state.status === 'playing' || state.status === 'failed'
                ? state.status
                : 'idle';
        let playheadSourceFrame: number | null = null;
        if (status === 'playing' && state.draft && this.draftRun && state.objectId === this.draftRun.objectId) {
            playheadSourceFrame = sourceFrame(
                state.playheadFrame,
                this.draftRun.outputRate,
                this.draftRun.sourceRate,
                this.draftRun.speed,
                this.draftRun.start,
                this.draftRun.length,
                false,
            );
        }
        const selection = this.workspaceMeta.selection;
        let auditionableSampleIds: string[] = [];
        let auditionableSampleBankIds: string[] = [];
        if (selection?.kind === 'program') {
            const sampleSet = this.deps.audition.auditionableSampleObjectIds;
            const bankSet = this.deps.audition.auditionableSampleBankObjectIds;
            const docTargets =
                this.activeDocument?.detail?.editing?.profile === 'a-series/program'
                    ? this.activeDocument.detail.editing.targets
                    : [];
            const seenSamples = new Set<string>();
            const seenBanks = new Set<string>();
            for (const row of selection.sampleSelect.all) {
                if (!row.targetObjectId) continue;
                if (row.targetType === 'SBNK' && sampleSet?.has(row.targetObjectId))
                    seenSamples.add(row.targetObjectId);
                if (row.targetType === 'SBAC' && bankSet?.has(row.targetObjectId)) seenBanks.add(row.targetObjectId);
            }
            for (const target of docTargets) {
                if (target.kind === 'SBNK' && sampleSet?.has(target.objectId)) seenSamples.add(target.objectId);
                if (target.kind === 'SBAC' && bankSet?.has(target.objectId)) seenBanks.add(target.objectId);
            }
            auditionableSampleIds = [...seenSamples];
            auditionableSampleBankIds = [...seenBanks];
        }
        return {
            status,
            objectId: state.objectId,
            playingProgramId: this.deps.audition.playingProgramId ?? '',
            playingSampleBankId: this.deps.audition.playingSampleBankId ?? '',
            auditionableSampleIds,
            auditionableSampleBankIds,
            draft: Boolean(state.draft),
            error: state.error ?? '',
            autoplay: this.deps.audition.autoplay,
            playheadFrame: state.playheadFrame,
            playheadSourceFrame,
        };
    }

    private buildStateMessage(reply?: LowerZoneRpcReply): LowerZoneStateMessage {
        const sessionId = this.deps.sessionId();
        const idle = buildIdleState(sessionId, this.workspaceMeta);
        const doc = idle ? null : this.activeDocument;
        let audioIdentity: LowerZoneStateMessage['audioIdentity'];
        if (sessionId !== null) {
            try {
                audioIdentity = this.deps.transport.audioIdentity(sessionId);
            } catch {
                audioIdentity = undefined;
            }
        }
        return {
            owner: this.owner,
            version: ++this.version,
            ackedClientSeq: this.ackedClientSeq,
            sessionId,
            audioIdentity,
            windowContext: buildWindowContext(this.workspaceMeta, this.aSeriesMeta, doc, idle),
            idle,
            selection: idle ? null : this.workspaceMeta.selection,
            assignmentQuery: this.aSeriesMeta?.assignmentQuery ?? '',
            multiPartContext: this.aSeriesMeta?.multiPartContext ?? null,
            document: buildDocumentSnapshot(doc),
            comparisonCount: this.deps.editors.comparison.count,
            comparisonStatus: this.deps.editors.comparison.status,
            comparisonEntries: buildComparisonEntries(this.deps.editors),
            editorsLocked: this.deps.editors.locked,
            audition: this.buildAuditionSnapshot(),
            ...(reply ? { reply } : {}),
        };
    }

    private findTargetDocument(objectId: string): ObjectEditorDocument | undefined {
        const sessionId = this.deps.sessionId();
        if (sessionId === null) return undefined;
        return this.deps.editors.find(sessionId, objectId);
    }

    private ack(clientSeq: number | undefined): void {
        if (typeof clientSeq === 'number' && clientSeq > this.ackedClientSeq) {
            this.ackedClientSeq = clientSeq;
        }
    }

    private async handleCommand(command: LowerZoneCommand): Promise<void> {
        if ('objectId' in command) {
            const doc = this.findTargetDocument(command.objectId);
            if (applySyncDraftCommand(doc, command)) {
                this.ack('clientSeq' in command ? command.clientSeq : undefined);
                await this.publishNow();
                return;
            }
        }
        switch (command.kind) {
            case 'ready':
                this.windowOpen = true;
                await this.publishNow();
                return;
            case 'reattach':
                this.reattach();
                return;
            case 'setPreviewMember': {
                const doc = this.findTargetDocument(command.objectId);
                if (doc) {
                    doc.previewMemberId = command.memberId;
                    if (command.memberId) {
                        const member = await this.deps.editors.load(doc.sessionId, command.memberId).catch(() => null);
                        if (member?.detail && doc.previewMemberId === command.memberId) {
                            doc.previewDetail = member.detail;
                            doc.previewStatus = '';
                            if (doc.draft instanceof BankDraft) {
                                doc.draft.member = {
                                    ...member.draft.values,
                                    ...(sampleSnapshot(member.detail)?.sampleFormat.format === 'A3000_188'
                                        ? { sample_eq_type: 0 }
                                        : {}),
                                };
                            }
                        }
                    } else {
                        doc.previewDetail = null;
                        if (doc.draft instanceof BankDraft) doc.draft.member = {};
                    }
                }
                this.ack(command.clientSeq);
                await this.publishNow();
                return;
            }
            case 'discard': {
                const doc = this.findTargetDocument(command.objectId);
                if (doc) {
                    await this.deps.editors.discard(doc).catch((error) => {
                        doc.status = userFacingMessage(error);
                    });
                }
                this.ack(command.clientSeq);
                await this.publishNow();
                return;
            }
            case 'save': {
                const doc = this.findTargetDocument(command.objectId);
                if (doc) {
                    const savePromise = this.deps.editors.save(doc);
                    queueMicrotask(() => {
                        if (typeof document !== 'undefined' && document.querySelector('[role="dialog"]')) {
                            void this.adapter?.focusMain().catch(() => undefined);
                        }
                    });
                    await savePromise;
                }
                this.ack(command.clientSeq);
                await this.publishNow();
                return;
            }
            case 'recover': {
                const doc = this.findTargetDocument(command.objectId);
                if (doc) await this.deps.editors.recover(doc);
                this.ack(command.clientSeq);
                await this.publishNow();
                return;
            }
            case 'openConversion': {
                const sessionId = this.deps.sessionId();
                if (sessionId !== null) {
                    await this.adapter?.focusMain().catch(() => undefined);
                    await this.deps.editors.openConversion(sessionId, command.objectId);
                    await this.publishNow();
                }
                return;
            }
            case 'setAssignmentQuery':
                this.aSeriesMeta?.onassignmentquerychange(command.query);
                await this.publishNow();
                return;
            case 'selectAssignment':
                this.aSeriesMeta?.onassignmentselect(command.row);
                await this.publishNow();
                return;
            case 'auditionPlayDraft':
                await this.handleAuditionPlayDraft(command);
                return;
            case 'auditionPlayTarget':
                this.stopPlayheadTimer();
                this.releaseDraftRun();
                await this.deps.audition.playAssignmentTarget(command.targetObjectId, command.targetKind);
                await this.publishNow();
                return;
            case 'auditionSeek':
                if (this.draftRun && this.deps.audition.state.status === 'playing') {
                    this.deps.audition.seekPrepared(
                        Math.round(
                            ((command.frame - this.draftRun.start) * this.draftRun.outputRate) /
                                this.draftRun.sourceRate /
                                this.draftRun.speed,
                        ),
                    );
                    await this.publishNow();
                }
                return;
            case 'auditionStop':
                this.stopPlayheadTimer();
                this.releaseDraftRun();
                await this.deps.audition.stop();
                await this.publishNow();
                return;
            case 'auditionVolume':
                if (this.draftRun?.gain && Number.isFinite(command.volume)) {
                    this.draftRun.gain.gain.value = Math.max(0, Math.min(1, command.volume / 100));
                }
                return;
            case 'setAutoplay':
                this.deps.audition.autoplay = command.autoplay;
                await this.publishNow();
                return;
            case 'mappingNote': {
                const doc = this.findTargetDocument(command.objectId);
                if (doc) {
                    this.activeMappingTokens.add(command.token);
                    await this.deps.mappingAudio
                        .play(doc, command.role, command.token, command.note, command.velocity)
                        .catch((error) => {
                            doc.status = userFacingMessage(error);
                            this.activeMappingTokens.delete(command.token);
                        });
                    await this.publishNow();
                }
                return;
            }
            case 'mappingRelease':
                this.activeMappingTokens.delete(command.token);
                this.deps.mappingAudio.release(command.token);
                return;
            case 'openMapping': {
                const mapping = this.deps.mappings.find((item) => item.role === command.role);
                if (mapping) await mapping.open().catch(() => undefined);
                return;
            }
            case 'rpcObjectDetail':
                await this.handleRpc(command.requestId, async () => {
                    const loaded = await this.deps.editors.load(command.sessionId, command.objectId);
                    return loaded?.detail ?? this.deps.transport.objectDetail(command.sessionId, command.objectId);
                });
                return;
            case 'rpcPreview':
                await this.handleRpc(command.requestId, () =>
                    this.deps.transport.preview(command.sessionId, command.objectId, command.bins, {
                        readIntent: command.readIntent ?? 'REFINEMENT',
                    }),
                );
                return;
            case 'rpcPrepareAuditionBundle':
                await this.handleRpc(command.requestId, async () => {
                    const bundle = await this.deps.transport.prepareAuditionBundle(
                        command.sessionId,
                        command.objectIds,
                        {
                            sourceWindow: 'STORED',
                            readIntent: 'PLAYBACK',
                        },
                    );
                    if (this.adapter) {
                        await this.adapter.authorizeAudition(bundle.auditionId, bundle.contentSizeBytes);
                        this.authorizedAuditions.add(bundle.auditionId);
                    }
                    return bundle;
                });
                return;
            case 'rpcDeleteAudition':
                await this.handleRpc(command.requestId, async () => {
                    this.authorizedAuditions.delete(command.auditionId);
                    await this.adapter?.authorizeAudition(command.auditionId, 0).catch(() => undefined);
                    await this.deps.transport.deleteAudition(command.auditionId);
                    return null;
                });
                return;
        }
    }

    private async handleRpc(requestId: string, action: () => Promise<unknown>): Promise<void> {
        try {
            const result = await action();
            await this.publishNow({ requestId, ok: true, result });
        } catch (error) {
            await this.publishNow({ requestId, ok: false, error: userFacingMessage(error) });
        }
    }

    private async handleAuditionPlayDraft(
        command: Extract<LowerZoneCommand, { kind: 'auditionPlayDraft' }>,
    ): Promise<void> {
        const sessionId = this.deps.sessionId();
        if (sessionId === null) return;
        const doc = this.findTargetDocument(command.objectId);
        if (!doc?.detail) return;
        const request = ++this.draftPlayRequest;
        this.stopPlayheadTimer();
        let sourceDetail: ObjectDetail | null =
            command.sourceObjectId === doc.detail.object.id
                ? doc.detail
                : doc.previewDetail?.object.id === command.sourceObjectId
                  ? doc.previewDetail
                  : ((await this.deps.editors.load(sessionId, command.sourceObjectId))?.detail ?? null);
        if (request !== this.draftPlayRequest || !this.detached) return;
        if (!sourceDetail || !sampleSnapshot(sourceDetail)) return;
        const values = { ...command.values };
        if (command.monitor) {
            const start = Math.max(
                0,
                Number(values.loop_start_frame) + Math.round((command.monitorMs / 1000) * command.rate),
            );
            values['playback.start_frame'] = start;
            values['playback.length_frames'] =
                Number(values.loop_start_frame) + Number(values.loop_length_frames) - start;
            values.loop_mode = 1;
        }
        try {
            await this.deps.audition.playPrepared(sessionId, command.objectId, async (context, signal) => {
                const source = await loadEditorAudio(
                    this.deps.transport,
                    sessionId,
                    sourceDetail!.object.id,
                    context,
                    signal,
                );
                signal.throwIfAborted();
                this.draftRun?.gain?.disconnect();
                const gain = context.createGain();
                const safeVolume = Number.isFinite(command.volume) ? command.volume : 100;
                gain.gain.value = Math.max(0, Math.min(1, safeVolume / 100));
                gain.connect(context.destination);
                const plan = draftPlaybackPlan(values, source.sampleRate, context.sampleRate, command.note);
                this.draftRun = {
                    objectId: command.objectId,
                    start: plan.start,
                    length: plan.length,
                    speed: plan.speed,
                    outputRate: context.sampleRate,
                    sourceRate: source.sampleRate,
                    gain,
                };
                const prepared = await prepareSampleDraft(
                    this.deps.transport,
                    sessionId,
                    sourceDetail!.object.id,
                    sampleSnapshot(sourceDetail!)!,
                    values,
                    command.note,
                    context,
                    signal,
                    { source, output: gain },
                );
                return {
                    ...prepared,
                    objectId: command.objectId,
                    descriptor: { ...prepared.descriptor, objectId: command.objectId },
                };
            });
            if (request !== this.draftPlayRequest) return;
            const origin =
                Number(command.values['playback.start_frame'] ?? 0) +
                ([3, 5].includes(Number(command.values.loop_mode))
                    ? Math.max(0, Number(command.values['playback.length_frames']) - 1)
                    : 0);
            if (
                !command.monitor &&
                this.draftRun &&
                this.deps.audition.state.status === 'playing' &&
                command.cursor !== origin &&
                command.cursor >= this.draftRun.start &&
                command.cursor < this.draftRun.start + this.draftRun.length
            ) {
                this.deps.audition.seekPrepared(
                    Math.round(
                        ((command.cursor - this.draftRun.start) * this.draftRun.outputRate) /
                            this.draftRun.sourceRate /
                            this.draftRun.speed,
                    ),
                );
            }
            if (this.deps.audition.state.status === 'playing') {
                this.startPlayheadTimer();
            }
            await this.publishNow();
        } catch (error) {
            if (request === this.draftPlayRequest) {
                this.releaseDraftRun();
                if (doc) {
                    doc.status = userFacingMessage(error);
                    await this.publishNow();
                }
            }
        }
    }
}
