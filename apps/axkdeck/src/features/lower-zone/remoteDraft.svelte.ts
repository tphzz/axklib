import { EditorDraft, type EditorValues } from '../object-editor/draft.svelte';
import { ProgramDraft, type DraftAssignment } from '../devices/a-series/program/draft.svelte';
import { BankDraft, type OverrideUnit } from '../devices/a-series/bank/draft.svelte';
import { ObjectEditorDocument } from '../object-editor/workflow.svelte';
import type { LowerZoneCommand, LowerZoneDocumentSnapshot } from './protocol';

export type RemoteDraftCommandSink = (command: LowerZoneCommand) => void;

export interface RemoteDraftSyncTarget {
    syncFromSnapshot(snapshot: LowerZoneDocumentSnapshot): void;
}

function draftSyncKey(snapshot: LowerZoneDocumentSnapshot): string {
    return `${snapshot.detail.image.revision}:${snapshot.detail.editing?.payloadSha256 ?? ''}:${snapshot.draftRevision}`;
}

export class RemoteEditorDraft extends EditorDraft implements RemoteDraftSyncTarget {
    private remoteCanUndo = $state(false);
    private remoteCanRedo = $state(false);
    private optimistic = $state(false);
    private lastSyncKey = '';

    constructor(
        values: EditorValues,
        private readonly objectId: string,
        private readonly emit: RemoteDraftCommandSink,
    ) {
        super(values);
    }

    override get canUndo(): boolean {
        return this.optimistic ? super.canUndo || this.remoteCanUndo : this.remoteCanUndo;
    }

    override get canRedo(): boolean {
        return this.optimistic ? super.canRedo : this.remoteCanRedo;
    }

    override patch(values: EditorValues): void {
        this.optimistic = true;
        super.patch(values);
        this.emit({ kind: 'patch', objectId: this.objectId, values: { ...values } });
    }

    override beginGesture(): void {
        super.beginGesture();
        this.emit({ kind: 'beginGesture', objectId: this.objectId });
    }

    override endGesture(): void {
        super.endGesture();
        this.emit({ kind: 'endGesture', objectId: this.objectId });
    }

    override cancelGesture(): void {
        super.cancelGesture();
        this.emit({ kind: 'cancelGesture', objectId: this.objectId });
    }

    override undo(): void {
        this.optimistic = true;
        super.undo();
        this.emit({ kind: 'undo', objectId: this.objectId });
    }

    override redo(): void {
        this.optimistic = true;
        super.redo();
        this.emit({ kind: 'redo', objectId: this.objectId });
    }

    syncFromSnapshot(snapshot: LowerZoneDocumentSnapshot): void {
        const key = draftSyncKey(snapshot);
        if (this.optimistic || key !== this.lastSyncKey) {
            this.restoreSnapshot(snapshot.baselineValues, snapshot.storedValues);
            this.lastSyncKey = key;
        }
        this.remoteCanUndo = snapshot.canUndo;
        this.remoteCanRedo = snapshot.canRedo;
        this.optimistic = false;
    }
}

export class RemoteBankDraft extends BankDraft implements RemoteDraftSyncTarget {
    private remoteCanUndo = $state(false);
    private remoteCanRedo = $state(false);
    private optimistic = $state(false);
    private suppressForward = false;
    private lastSyncKey = '';
    private lastMemberKey = '';

    constructor(
        values: EditorValues,
        units: OverrideUnit[],
        private readonly objectId: string,
        private readonly emit: RemoteDraftCommandSink,
    ) {
        super(values, units);
    }

    override get canUndo(): boolean {
        return this.optimistic ? super.canUndo || this.remoteCanUndo : this.remoteCanUndo;
    }

    override get canRedo(): boolean {
        return this.optimistic ? super.canRedo : this.remoteCanRedo;
    }

    override patch(values: EditorValues): void {
        this.optimistic = true;
        super.patch(values);
        if (!this.suppressForward) {
            this.emit({ kind: 'patch', objectId: this.objectId, values: { ...values } });
        }
    }

    override beginGesture(): void {
        super.beginGesture();
        this.emit({ kind: 'beginGesture', objectId: this.objectId });
    }

    override endGesture(): void {
        super.endGesture();
        this.emit({ kind: 'endGesture', objectId: this.objectId });
    }

    override cancelGesture(): void {
        super.cancelGesture();
        this.emit({ kind: 'cancelGesture', objectId: this.objectId });
    }

    override undo(): void {
        this.optimistic = true;
        super.undo();
        this.emit({ kind: 'undo', objectId: this.objectId });
    }

    override redo(): void {
        this.optimistic = true;
        super.redo();
        this.emit({ kind: 'redo', objectId: this.objectId });
    }

    override clearOverride(key: string): void {
        this.optimistic = true;
        this.suppressForward = true;
        try {
            super.clearOverride(key);
        } finally {
            this.suppressForward = false;
        }
        this.emit({ kind: 'bankClearOverride', objectId: this.objectId, key });
    }

    override restore(values: EditorValues): void {
        this.optimistic = true;
        this.suppressForward = true;
        try {
            super.restore(values);
        } finally {
            this.suppressForward = false;
        }
        this.emit({ kind: 'bankRestore', objectId: this.objectId, values: { ...values } });
    }

    override resetUnits(keys: string[]): void {
        this.optimistic = true;
        this.suppressForward = true;
        try {
            super.resetUnits(keys);
        } finally {
            this.suppressForward = false;
        }
        this.emit({ kind: 'bankResetUnits', objectId: this.objectId, keys: [...keys] });
    }

    syncFromSnapshot(snapshot: LowerZoneDocumentSnapshot): void {
        if (snapshot.detail.editing?.profile !== 'a-series/program' && snapshot.detail.editing?.bankOverrides) {
            this.units = snapshot.detail.editing.bankOverrides.units;
        }
        const memberValues = snapshot.bankMemberValues ?? {};
        const memberKey = JSON.stringify(memberValues);
        if (memberKey !== this.lastMemberKey) {
            this.member = { ...memberValues };
            this.lastMemberKey = memberKey;
        }
        const key = draftSyncKey(snapshot);
        if (this.optimistic || key !== this.lastSyncKey) {
            this.restoreSnapshot(snapshot.baselineValues, snapshot.storedValues);
            this.lastSyncKey = key;
        }
        this.remoteCanUndo = snapshot.canUndo;
        this.remoteCanRedo = snapshot.canRedo;
        this.optimistic = false;
    }
}

export class RemoteProgramDraft extends ProgramDraft implements RemoteDraftSyncTarget {
    private remoteCanUndo = $state(false);
    private remoteCanRedo = $state(false);
    private optimistic = $state(false);
    private suppressForward = false;
    private lastSyncKey = '';

    constructor(
        values: EditorValues,
        assignments: NonNullable<
            Extract<LowerZoneDocumentSnapshot['detail']['editing'], { profile: 'a-series/program' }>['assignments']
        >,
        private readonly objectId: string,
        private readonly emit: RemoteDraftCommandSink,
    ) {
        super(values, assignments);
    }

    override get canUndo(): boolean {
        return this.optimistic ? super.canUndo || this.remoteCanUndo : this.remoteCanUndo;
    }

    override get canRedo(): boolean {
        return this.optimistic ? super.canRedo : this.remoteCanRedo;
    }

    override patch(values: EditorValues): void {
        this.optimistic = true;
        super.patch(values);
        if (!this.suppressForward) {
            this.emit({ kind: 'patch', objectId: this.objectId, values: { ...values } });
        }
    }

    override beginGesture(): void {
        super.beginGesture();
        this.emit({ kind: 'beginGesture', objectId: this.objectId });
    }

    override endGesture(): void {
        super.endGesture();
        this.emit({ kind: 'endGesture', objectId: this.objectId });
    }

    override cancelGesture(): void {
        super.cancelGesture();
        this.emit({ kind: 'cancelGesture', objectId: this.objectId });
    }

    override undo(): void {
        this.optimistic = true;
        super.undo();
        this.emit({ kind: 'undo', objectId: this.objectId });
    }

    override redo(): void {
        this.optimistic = true;
        super.redo();
        this.emit({ kind: 'redo', objectId: this.objectId });
    }

    override addAssignment(target: { objectId: string; kind: string; name: string }, defaults: EditorValues): number {
        this.optimistic = true;
        this.suppressForward = true;
        let id: number;
        try {
            id = super.addAssignment(target, defaults);
        } finally {
            this.suppressForward = false;
        }
        this.emit({
            kind: 'programAddAssignment',
            objectId: this.objectId,
            target: { ...target },
            defaults: { ...defaults },
        });
        return id;
    }

    override removeAssignment(id: number): void {
        this.optimistic = true;
        this.suppressForward = true;
        try {
            super.removeAssignment(id);
        } finally {
            this.suppressForward = false;
        }
        this.emit({ kind: 'programRemoveAssignment', objectId: this.objectId, assignmentId: id });
    }

    override changeEffectType(slot: number, type: number, defaults: readonly number[]): void {
        this.optimistic = true;
        this.suppressForward = true;
        try {
            super.changeEffectType(slot, type, defaults);
        } finally {
            this.suppressForward = false;
        }
        this.emit({
            kind: 'programChangeEffectType',
            objectId: this.objectId,
            slot,
            effectType: type,
            defaults: [...defaults],
        });
    }

    syncFromSnapshot(snapshot: LowerZoneDocumentSnapshot): void {
        const key = draftSyncKey(snapshot);
        if (this.optimistic || key !== this.lastSyncKey) {
            const original =
                snapshot.detail.editing?.profile === 'a-series/program'
                    ? snapshot.detail.editing.assignments
                    : undefined;
            const definitions: DraftAssignment[] =
                snapshot.programDefinitions ??
                original?.map(({ ordinal, ...row }) => ({ ...row, id: ordinal, retainOrdinal: ordinal })) ??
                [];
            this.restoreProgramSnapshot(snapshot.baselineValues, snapshot.storedValues, definitions, original);
            this.lastSyncKey = key;
        }
        this.remoteCanUndo = snapshot.canUndo;
        this.remoteCanRedo = snapshot.canRedo;
        this.optimistic = false;
    }
}

export function createRemoteDocument(
    snapshot: LowerZoneDocumentSnapshot,
    preferencesScope: object,
    emit: RemoteDraftCommandSink,
): ObjectEditorDocument {
    const doc = new ObjectEditorDocument(
        snapshot.sessionId,
        snapshot.detail,
        preferencesScope,
        snapshot.programCatalog,
    );
    const editing = snapshot.detail.editing;
    if (editing?.profile === 'a-series/program') {
        const draft = new RemoteProgramDraft(snapshot.baselineValues, editing.assignments, snapshot.objectId, emit);
        draft.syncFromSnapshot(snapshot);
        doc.draft = draft;
    } else if (editing?.bankOverrides) {
        const draft = new RemoteBankDraft(
            snapshot.baselineValues,
            editing.bankOverrides.units,
            snapshot.objectId,
            emit,
        );
        draft.syncFromSnapshot(snapshot);
        doc.draft = draft;
    } else {
        const draft = new RemoteEditorDraft(snapshot.baselineValues, snapshot.objectId, emit);
        draft.syncFromSnapshot(snapshot);
        doc.draft = draft;
    }
    doc.conflict = snapshot.conflict;
    doc.status = snapshot.status;
    doc.phase = snapshot.phase;
    doc.jobId = snapshot.jobId;
    doc.inputErrors = { ...snapshot.inputErrors };
    doc.previewMemberId = snapshot.previewMemberId;
    doc.previewDetail = snapshot.previewDetail;
    doc.previewStatus = snapshot.previewStatus;
    doc.programAssignmentId = snapshot.programAssignmentId;
    return doc;
}
