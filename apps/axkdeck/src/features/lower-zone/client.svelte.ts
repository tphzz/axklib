import type { AuditionBundleDescriptor, ImageTransport, ObjectDetail, PreviewEnvelope } from '../../lib/transport';
import type { EditorValue, EditorValues } from '../object-editor/draft.svelte';
import type { AuditionState } from '../../lib/audio/auditionController';
import type { ProgramSampleSelectRow } from '../../lib/types';
import type { MappingRole } from '../program-mapping/protocol';
import type { MappingController } from '../program-mapping/controller.svelte';
import { EditorNavigation } from '../object-editor/navigation.svelte';
import { ObjectEditorDocument, type ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
import type { EditorAudioServices } from '../object-editor/audioContext';
import { createRemoteDocument, RemoteBankDraft, RemoteEditorDraft, RemoteProgramDraft } from './remoteDraft.svelte';
import type {
    LowerZoneCommand,
    LowerZoneComparisonEntrySnapshot,
    LowerZoneDocumentSnapshot,
    LowerZoneStateMessage,
    LowerZoneWindowAdapter,
} from './protocol';

const EMPTY_STATE: LowerZoneStateMessage = {
    owner: '',
    version: 0,
    ackedClientSeq: 0,
    sessionId: null,
    windowContext: {
        imageName: '',
        volumeName: '',
        objectName: '',
        objectKind: null,
        dirty: false,
        liveUsbAccess: null,
        multiPartContext: null,
    },
    idle: null,
    selection: null,
    assignmentQuery: '',
    multiPartContext: null,
    document: null,
    comparisonCount: 0,
    comparisonStatus: '',
    comparisonEntries: [],
    editorsLocked: false,
    audition: {
        status: 'idle',
        objectId: null,
        playingProgramId: '',
        playingSampleBankId: '',
        auditionableSampleIds: [],
        auditionableSampleBankIds: [],
        draft: false,
        error: '',
        autoplay: false,
        playheadFrame: 0,
        playheadSourceFrame: null,
    },
};

class ProxyComparison {
    count = $state(0);
    status = $state('');
    entries = $state.raw<LowerZoneComparisonEntrySnapshot[]>([]);

    sync(count: number, status: string, entries: LowerZoneComparisonEntrySnapshot[]): void {
        this.count = count;
        this.status = status;
        this.entries = entries;
    }

    differing(key: string, read: (values: EditorValues) => EditorValue | undefined = (values) => values[key]): boolean {
        const values = this.entries.filter((entry) => !entry.error && entry.values).map((entry) => entry.values!);
        return values.length > 1 && values.some((value) => read(value) !== read(values[0]!));
    }

    description(
        key: string,
        format: (value: EditorValue | undefined) => string = (value) =>
            value === undefined ? 'Unavailable' : String(value),
        read: (values: EditorValues) => EditorValue | undefined = (values) => values[key],
    ): string {
        return this.entries
            .map((entry) => `${entry.name}: ${entry.error || (entry.values ? format(read(entry.values)) : 'Loading')}`)
            .join('\n');
    }

    select(): Promise<void> {
        return Promise.resolve();
    }

    clear(): void {
        this.count = 0;
        this.status = '';
        this.entries = [];
    }
}

export class LowerZoneClient {
    connected = $state(false);
    state = $state.raw<LowerZoneStateMessage>(EMPTY_STATE);
    activeDocument = $state.raw<ObjectEditorDocument | null>(null);
    private memberDocuments = $state.raw<ObjectEditorDocument[]>([]);
    private navigations = new Map<string, EditorNavigation>();
    private preferenceScopes = new Map<number, object>();
    private readonly comparison = new ProxyComparison();
    private readonly pendingRpc = new Map<
        string,
        { resolve: (value: unknown) => void; reject: (error: Error) => void }
    >();
    private rpcCounter = 0;
    private localSeq = 0;
    private lastOwner = '';
    private lastDocIdentity = '';
    private lastDetailJson = '';
    private lastPreviewDetailJson = '';
    private lastTitle = '';
    private lastSelectionJson = 'null';
    private lastMultiPartJson = 'null';
    private stopListen: (() => void) | undefined;
    private readyTimer: ReturnType<typeof setInterval> | null = null;

    readonly auditionState = $state<AuditionState>({
        objectId: null,
        status: 'idle',
        playheadFrame: 0,
        draft: false,
        error: '',
    });

    constructor(private readonly adapter: LowerZoneWindowAdapter) {}

    async connect(): Promise<void> {
        this.stopListen = await this.adapter.listenState((message) => this.applyMessage(message));
        const sendReady = () => {
            void this.adapter.send({ kind: 'ready' }).catch(() => undefined);
        };
        sendReady();
        this.readyTimer = setInterval(() => {
            if (this.connected) {
                this.stopReadyTimer();
                return;
            }
            sendReady();
        }, 150);
    }

    dispose(): void {
        this.stopReadyTimer();
        this.stopListen?.();
        this.stopListen = undefined;
        for (const pending of this.pendingRpc.values()) {
            pending.reject(new Error('Detached editor closed'));
        }
        this.pendingRpc.clear();
        this.lastTitle = '';
        this.lastDetailJson = '';
        this.lastPreviewDetailJson = '';
    }

    private stopReadyTimer(): void {
        if (this.readyTimer !== null) {
            clearInterval(this.readyTimer);
            this.readyTimer = null;
        }
    }

    reattach(): void {
        void this.adapter.send({ kind: 'reattach' }).catch(() => undefined);
    }

    setAssignmentQuery(query: string): void {
        this.state = { ...this.state, assignmentQuery: query };
        void this.adapter.send({ kind: 'setAssignmentQuery', query }).catch(() => undefined);
    }

    selectAssignment(row: ProgramSampleSelectRow): void {
        void this.adapter.send({ kind: 'selectAssignment', row }).catch(() => undefined);
    }

    syncDocumentLocalProps(doc: ObjectEditorDocument): void {
        const snapshot = this.state.document;
        if (!snapshot || doc !== this.activeDocument || doc.detail?.object.id !== snapshot.objectId) return;
        if (doc.programAssignmentId !== snapshot.programAssignmentId) {
            this.sendMutation({
                kind: 'setProgramAssignmentId',
                objectId: snapshot.objectId,
                assignmentId: doc.programAssignmentId,
            });
        }
        if (doc.previewMemberId !== undefined && doc.previewMemberId !== snapshot.previewMemberId) {
            this.sendMutation({
                kind: 'setPreviewMember',
                objectId: snapshot.objectId,
                memberId: doc.previewMemberId,
            });
        }
        const currentErrors = JSON.stringify(doc.inputErrors);
        const snapshotErrors = JSON.stringify(snapshot.inputErrors);
        if (currentErrors !== snapshotErrors) {
            this.sendMutation({
                kind: 'setInputErrors',
                objectId: snapshot.objectId,
                errors: { ...doc.inputErrors },
            });
        }
    }

    private sendMutation(command: LowerZoneCommand): void {
        const seq = ++this.localSeq;
        void this.adapter.send({ ...command, clientSeq: seq } as LowerZoneCommand).catch(() => undefined);
    }

    private rpc<T>(build: (requestId: string) => LowerZoneCommand): Promise<T> {
        const requestId = `lz-rpc-${++this.rpcCounter}`;
        return new Promise<T>((resolve, reject) => {
            this.pendingRpc.set(requestId, {
                resolve: (value) => resolve(value as T),
                reject,
            });
            void this.adapter.send(build(requestId)).catch((error) => {
                this.pendingRpc.delete(requestId);
                reject(error instanceof Error ? error : new Error(String(error)));
            });
        });
    }

    private applyMessage(message: LowerZoneStateMessage): void {
        if (message.reply) {
            const pending = this.pendingRpc.get(message.reply.requestId);
            if (pending) {
                this.pendingRpc.delete(message.reply.requestId);
                if (message.reply.ok) pending.resolve(message.reply.result);
                else pending.reject(new Error(message.reply.error || 'Request failed'));
            }
        }
        const ownerChanged = message.owner !== this.lastOwner;
        if (ownerChanged) {
            this.lastOwner = message.owner;
            this.localSeq = message.ackedClientSeq;
            this.memberDocuments = [];
        }
        this.connected = true;
        this.stopReadyTimer();
        const selectionJson = JSON.stringify(message.selection);
        const stableSelection = selectionJson === this.lastSelectionJson ? this.state.selection : message.selection;
        this.lastSelectionJson = selectionJson;
        const multiPartJson = JSON.stringify(message.multiPartContext);
        const stableMultiPart =
            multiPartJson === this.lastMultiPartJson ? this.state.multiPartContext : message.multiPartContext;
        this.lastMultiPartJson = multiPartJson;
        this.state =
            stableSelection === message.selection && stableMultiPart === message.multiPartContext
                ? message
                : { ...message, selection: stableSelection, multiPartContext: stableMultiPart };
        this.comparison.sync(message.comparisonCount, message.comparisonStatus, message.comparisonEntries);
        this.auditionState.objectId = message.audition.objectId;
        this.auditionState.status = message.audition.status;
        this.auditionState.draft = message.audition.draft;
        this.auditionState.error = message.audition.error;
        this.auditionState.playheadFrame = message.audition.playheadFrame;
        this.reconcileDocument(message.document, ownerChanged, message.ackedClientSeq >= this.localSeq);
        this.updateWindowTitle(message);
    }

    private updateWindowTitle(message: LowerZoneStateMessage): void {
        const ctx = message.windowContext;
        let title: string;
        if (!message.idle && ctx.objectName) {
            const kindLabel =
                ctx.objectKind === 'program'
                    ? 'Program'
                    : ctx.objectKind === 'sample-bank'
                      ? 'Sample Bank'
                      : ctx.objectKind === 'sample'
                        ? 'Sample'
                        : 'Object';
            const dirtyMark = ctx.dirty ? ' •' : '';
            const imagePart = ctx.imageName ? ` — ${ctx.imageName}` : '';
            title = `${ctx.objectName}${dirtyMark} — ${kindLabel}${imagePart} · axkdeck`;
        } else {
            title = `Editor${ctx.imageName ? ` — ${ctx.imageName}` : ''} · axkdeck`;
        }
        if (title === this.lastTitle) return;
        this.lastTitle = title;
        void this.adapter.setTitle?.(title);
    }

    private reconcileDocument(
        snapshot: LowerZoneDocumentSnapshot | null,
        ownerChanged: boolean,
        hostCaughtUp: boolean,
    ): void {
        if (!snapshot) {
            this.activeDocument = null;
            this.lastDocIdentity = '';
            this.lastDetailJson = '';
            this.lastPreviewDetailJson = '';
            return;
        }
        const identity = `${snapshot.sessionId}:${snapshot.objectId}:${snapshot.detail.editing?.profile ?? ''}`;
        const detailJson = JSON.stringify(snapshot.detail);
        const previewDetailJson = snapshot.previewDetail ? JSON.stringify(snapshot.previewDetail) : '';
        const payloadChanged =
            this.activeDocument?.detail?.editing?.payloadSha256 !== snapshot.detail.editing?.payloadSha256 ||
            this.activeDocument?.detail?.image.revision !== snapshot.detail.image.revision;
        if (!this.activeDocument || ownerChanged || identity !== this.lastDocIdentity) {
            let scope = this.preferenceScopes.get(snapshot.sessionId);
            if (!scope) {
                scope = {};
                this.preferenceScopes.set(snapshot.sessionId, scope);
            }
            this.activeDocument = createRemoteDocument(snapshot, scope, (cmd) => this.sendMutation(cmd));
            this.lastDocIdentity = identity;
            this.lastDetailJson = detailJson;
            this.lastPreviewDetailJson = previewDetailJson;
            return;
        }
        const doc = this.activeDocument;
        if (detailJson !== this.lastDetailJson) {
            doc.detail = snapshot.detail;
            this.lastDetailJson = detailJson;
        }
        doc.conflict = snapshot.conflict;
        doc.status = snapshot.status;
        doc.phase = snapshot.phase;
        doc.jobId = snapshot.jobId;
        if (!snapshot.previewDetail) {
            if (doc.previewDetail !== null) doc.previewDetail = null;
            this.lastPreviewDetailJson = '';
            doc.previewStatus = snapshot.previewStatus;
        } else {
            if (previewDetailJson !== this.lastPreviewDetailJson) {
                doc.previewDetail = snapshot.previewDetail;
                this.lastPreviewDetailJson = previewDetailJson;
            }
            doc.previewStatus = snapshot.previewStatus;
        }
        if (hostCaughtUp || payloadChanged) {
            doc.inputErrors = { ...snapshot.inputErrors };
            doc.programAssignmentId = snapshot.programAssignmentId;
            if (snapshot.previewMemberId !== undefined) doc.previewMemberId = snapshot.previewMemberId;
            if (
                doc.draft instanceof RemoteEditorDraft ||
                doc.draft instanceof RemoteBankDraft ||
                doc.draft instanceof RemoteProgramDraft
            ) {
                doc.draft.syncFromSnapshot(snapshot);
            }
        }
    }

    createWorkflowProxy(): ObjectEditorWorkflow {
        const self = this;
        const workflow = {
            get visible() {
                return true;
            },
            set visible(_value: boolean) {
                // Visibility is managed by the main host controller while detached.
            },
            get documents(): ObjectEditorDocument[] {
                return self.activeDocument ? [self.activeDocument, ...self.memberDocuments] : self.memberDocuments;
            },
            get locked(): boolean {
                return self.state.editorsLocked;
            },
            get comparison() {
                return self.comparison;
            },
            navigation(profile: string): EditorNavigation {
                let nav = self.navigations.get(profile);
                if (!nav) {
                    nav = new EditorNavigation();
                    if (profile === 'a-series/program') nav.tab = 'sample-select';
                    self.navigations.set(profile, nav);
                }
                return nav;
            },
            find(sessionId: number, objectId: string): ObjectEditorDocument | undefined {
                if (
                    self.activeDocument?.sessionId === sessionId &&
                    self.activeDocument.detail?.object.id === objectId
                ) {
                    return self.activeDocument;
                }
                return self.memberDocuments.find(
                    (item) => item.sessionId === sessionId && item.detail?.object.id === objectId,
                );
            },
            async load(sessionId: number, objectId: string): Promise<ObjectEditorDocument | null> {
                if (
                    self.activeDocument?.sessionId === sessionId &&
                    self.activeDocument.detail?.object.id === objectId
                ) {
                    return self.activeDocument;
                }
                const sel = self.state.selection;
                const activeSelectedId =
                    sel?.kind === 'program'
                        ? sel.program.objectId
                        : sel?.kind === 'sample-bank' || sel?.kind === 'sample'
                          ? sel.item.objectId
                          : null;
                if (sessionId === self.state.sessionId && objectId === activeSelectedId) {
                    // Never fall back to a plain non-remote member document for the active object.
                    return self.activeDocument;
                }
                const cached = self.memberDocuments.find(
                    (item) => item.sessionId === sessionId && item.detail?.object.id === objectId,
                );
                if (cached) return cached;
                const detail = await self.rpc<ObjectDetail>((requestId) => ({
                    kind: 'rpcObjectDetail',
                    requestId,
                    sessionId,
                    objectId,
                }));
                if (
                    self.activeDocument?.sessionId === sessionId &&
                    self.activeDocument.detail?.object.id === objectId
                ) {
                    return self.activeDocument;
                }
                if (sessionId === self.state.sessionId && objectId === activeSelectedId) {
                    return self.activeDocument;
                }
                const memberDoc = new ObjectEditorDocument(sessionId, detail);
                self.memberDocuments = [
                    ...self.memberDocuments.filter((d) => d.detail?.object.id !== objectId),
                    memberDoc,
                ];
                return memberDoc;
            },
            async check(): Promise<boolean> {
                return true;
            },
            async discard(doc: ObjectEditorDocument): Promise<void> {
                const objectId = doc.detail?.object.id;
                if (objectId) self.sendMutation({ kind: 'discard', objectId });
            },
            async save(doc: ObjectEditorDocument): Promise<void> {
                const objectId = doc.detail?.object.id;
                if (objectId) self.sendMutation({ kind: 'save', objectId });
            },
            async recover(doc: ObjectEditorDocument): Promise<void> {
                const objectId = doc.detail?.object.id;
                if (objectId) self.sendMutation({ kind: 'recover', objectId });
            },
            async openConversion(_sessionId: number, objectId: string): Promise<void> {
                await self.adapter.send({ kind: 'openConversion', objectId });
            },
            stop(): void {
                void self.adapter.send({ kind: 'auditionStop' }).catch(() => undefined);
            },
            members: {
                documents: () => self.memberDocuments,
                changed: () => [],
                canSave: () => false,
                contains: () => false,
                historyRevision: () => 0,
                canUndo: () => false,
                canRedo: () => false,
            },
        };
        return workflow as unknown as ObjectEditorWorkflow;
    }

    createAudioServices(): EditorAudioServices {
        const self = this;
        const transportProxy = {
            objectDetail: (sessionId: number, objectId: string) =>
                self.rpc<ObjectDetail>((requestId) => ({ kind: 'rpcObjectDetail', requestId, sessionId, objectId })),
            preview: (
                sessionId: number,
                objectId: string,
                bins: number,
                options?: { readIntent?: 'SELECTED' | 'REFINEMENT' },
            ) =>
                self.rpc<PreviewEnvelope>((requestId) => ({
                    kind: 'rpcPreview',
                    requestId,
                    sessionId,
                    objectId,
                    bins,
                    readIntent: options?.readIntent,
                })),
            prepareAuditionBundle: (sessionId: number, objectIds: string[]) =>
                self.rpc<AuditionBundleDescriptor>((requestId) => ({
                    kind: 'rpcPrepareAuditionBundle',
                    requestId,
                    sessionId,
                    objectIds,
                })),
            readAuditionContent: (auditionId: string) => self.adapter.readAuditionBytes(auditionId),
            deleteAudition: (auditionId: string) =>
                self.rpc<void>((requestId) => ({ kind: 'rpcDeleteAudition', requestId, auditionId })),
            audioIdentity: () => self.state.audioIdentity ?? { imageId: '', documentId: '', revision: 0 },
        } as unknown as ImageTransport;

        return {
            transport: transportProxy,
            audition: {
                get state() {
                    return self.auditionState;
                },
                get autoplay() {
                    return self.state.audition.autoplay;
                },
                set autoplay(value: boolean) {
                    self.state = {
                        ...self.state,
                        audition: { ...self.state.audition, autoplay: value },
                    };
                    void self.adapter.send({ kind: 'setAutoplay', autoplay: value }).catch(() => undefined);
                },
                get playingProgramId() {
                    return self.state.audition.playingProgramId ?? '';
                },
                get playingSampleBankId() {
                    return self.state.audition.playingSampleBankId ?? '';
                },
                get auditionableSampleObjectIds() {
                    return new Set(self.state.audition.auditionableSampleIds ?? []);
                },
                get auditionableSampleBankObjectIds() {
                    return new Set(self.state.audition.auditionableSampleBankIds ?? []);
                },
                playAssignmentTarget: async (targetObjectId: string, targetKind: 'SBNK' | 'SBAC') => {
                    await self.adapter.send({ kind: 'auditionPlayTarget', targetObjectId, targetKind });
                },
                playPrepared: async () => undefined,
                seekPrepared: (frame: number) => {
                    void self.adapter.send({ kind: 'auditionSeek', frame }).catch(() => undefined);
                },
                stop: async () => {
                    await self.adapter.send({ kind: 'auditionStop' }).catch(() => undefined);
                },
            },
            mapping: {
                play: async (document, role, token, note, velocity) => {
                    const objectId = document.detail?.object.id;
                    if (!objectId) return;
                    await self.adapter.send({ kind: 'mappingNote', objectId, role, token, note, velocity });
                },
                release: (token) => {
                    void self.adapter.send({ kind: 'mappingRelease', token }).catch(() => undefined);
                },
            },
            playDraft: async (request) => {
                await self.adapter.send({ kind: 'auditionPlayDraft', ...request });
            },
            seekDraft: (frame) => {
                void self.adapter.send({ kind: 'auditionSeek', frame }).catch(() => undefined);
            },
            setDraftVolume: (volume) => {
                void self.adapter.send({ kind: 'auditionVolume', volume }).catch(() => undefined);
            },
            playheadSourceFrame: () => self.state.audition.playheadSourceFrame,
        };
    }

    createMappingProxy(role: MappingRole): MappingController {
        const self = this;
        return {
            role,
            available: true,
            async open(): Promise<void> {
                await self.adapter.send({ kind: 'openMapping', role });
            },
        } as unknown as MappingController;
    }
}
