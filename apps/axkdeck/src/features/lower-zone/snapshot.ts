import type { ObjectEditorDocument, ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
import { ProgramDraft } from '../devices/a-series/program/draft.svelte';
import { BankDraft } from '../devices/a-series/bank/draft.svelte';
import { EditorDraft } from '../object-editor/draft.svelte';
import { objectEditorAdapter } from '../object-editor/registry';
import type { LowerZoneASeriesMeta, LowerZoneWorkspaceMeta } from './context';
import type {
    LowerZoneCommand,
    LowerZoneComparisonEntrySnapshot,
    LowerZoneDocumentSnapshot,
    LowerZoneIdleState,
    LowerZoneWindowContext,
} from './protocol';

function friendlyFormatLabel(formatId: string): string {
    switch (formatId) {
        case 'yamaha.tx16w':
            return 'TX16W';
        case 'nuedge.typhoon':
            return 'Typhoon';
        case 'yamaha.su700':
            return 'SU700';
        case 'yamaha.ex5':
            return 'EX5';
        default:
            return 'Native view';
    }
}

export function buildIdleState(sessionId: number | null, meta: LowerZoneWorkspaceMeta): LowerZoneIdleState | null {
    if (sessionId === null) {
        return {
            title: 'No image open',
            detail: 'Open a disk image in the main workspace to edit objects.',
            modeLabel: 'Idle',
        };
    }
    if (meta.mode === 'files') {
        return {
            title: 'Files mode active',
            detail: 'Switch back to Device mode in the main window to edit sampler objects here.',
            modeLabel: 'Files',
        };
    }
    if (meta.documentFormatId && meta.documentFormatId !== 'yamaha.a-series') {
        return {
            title: 'Object editor unavailable',
            detail: 'The active native document format does not have a lower-zone editor.',
            modeLabel: friendlyFormatLabel(meta.documentFormatId),
        };
    }
    if (meta.workspaceView === 'wave-data') {
        return {
            title: 'Wave Data view active',
            detail: 'Wave Data objects do not have a lower-zone parameter editor. Select a Program, Sample Bank, or Sample.',
            modeLabel: 'Wave Data',
        };
    }
    if (meta.workspaceView === 'sequences') {
        return {
            title: 'Sequences view active',
            detail: 'Sequence objects do not have a lower-zone parameter editor. Select a Program, Sample Bank, or Sample.',
            modeLabel: 'Sequences',
        };
    }
    return null;
}

export function buildWindowContext(
    meta: LowerZoneWorkspaceMeta,
    aSeriesMeta: LowerZoneASeriesMeta | null,
    doc: ObjectEditorDocument | null,
    idle: LowerZoneIdleState | null,
): LowerZoneWindowContext {
    const selection = meta.selection;
    let objectName = '';
    let objectKind: LowerZoneWindowContext['objectKind'] = null;
    if (!idle && selection) {
        if (selection.kind === 'program') {
            objectName = selection.program.name;
            objectKind = 'program';
        } else if (selection.kind === 'sample-bank') {
            objectName = selection.item.name;
            objectKind = 'sample-bank';
        } else if (selection.kind === 'sample') {
            objectName = selection.item.name;
            objectKind = 'sample';
        } else if (selection.kind === 'wave-data') {
            objectName = selection.waveData.name;
            objectKind = 'wave-data';
        } else if (selection.kind === 'sequence') {
            objectName = selection.sequence.name;
            objectKind = 'sequence';
        }
    }
    return {
        imageName:
            idle && meta.mode !== 'files' && !meta.imageName ? '' : idle?.modeLabel === 'Idle' ? '' : meta.imageName,
        volumeName: idle ? '' : meta.volumeName,
        objectName: idle ? '' : (doc?.detail?.object.name ?? objectName),
        objectKind,
        dirty: Boolean(!idle && doc?.draft.dirty),
        liveUsbAccess: meta.liveUsbAccess,
        multiPartContext: idle ? null : (aSeriesMeta?.multiPartContext ?? null),
    };
}

export function buildDocumentSnapshot(doc: ObjectEditorDocument | null): LowerZoneDocumentSnapshot | null {
    if (!doc?.detail || !objectEditorAdapter(doc.detail)) return null;
    const draft = doc.draft;
    const baselineValues =
        draft instanceof ProgramDraft || draft instanceof EditorDraft
            ? draft.baselineValues
            : { ...draft.storedValues };
    return {
        sessionId: doc.sessionId,
        objectId: doc.detail.object.id,
        detail: doc.detail,
        programCatalog: doc.programCatalog,
        storedValues: { ...draft.storedValues },
        baselineValues,
        programDefinitions: draft instanceof ProgramDraft ? draft.allDefinitions : undefined,
        bankMemberValues: draft instanceof BankDraft ? { ...draft.member } : undefined,
        canUndo: draft.canUndo,
        canRedo: draft.canRedo,
        conflict: doc.conflict,
        status: doc.status,
        phase: doc.phase,
        jobId: doc.jobId,
        inputErrors: { ...doc.inputErrors },
        previewMemberId: doc.previewMemberId,
        previewDetail: doc.previewDetail,
        previewStatus: doc.previewStatus,
        programAssignmentId: doc.programAssignmentId,
        draftRevision: draft.revision,
    };
}

export function buildComparisonEntries(editors: ObjectEditorWorkflow): LowerZoneComparisonEntrySnapshot[] {
    const comparison = editors.comparison;
    return comparison.entries.map((entry) => ({
        id: entry.id,
        name: entry.name,
        values: comparison.values(entry),
        error: entry.error,
    }));
}

export function applySyncDraftCommand(doc: ObjectEditorDocument | undefined, command: LowerZoneCommand): boolean {
    switch (command.kind) {
        case 'patch':
            if (doc && doc.phase === 'editable') doc.draft.patch(command.values);
            return true;
        case 'beginGesture':
            if (doc && doc.phase === 'editable') doc.draft.beginGesture();
            return true;
        case 'endGesture':
            if (doc && doc.phase === 'editable') doc.draft.endGesture();
            return true;
        case 'cancelGesture':
            if (doc && doc.phase === 'editable') doc.draft.cancelGesture();
            return true;
        case 'undo':
            if (doc && doc.phase === 'editable') doc.draft.undo();
            return true;
        case 'redo':
            if (doc && doc.phase === 'editable') doc.draft.redo();
            return true;
        case 'programAddAssignment':
            if (doc && doc.phase === 'editable' && doc.draft instanceof ProgramDraft) {
                doc.draft.addAssignment(command.target, command.defaults);
            }
            return true;
        case 'programRemoveAssignment':
            if (doc && doc.phase === 'editable' && doc.draft instanceof ProgramDraft) {
                doc.draft.removeAssignment(command.assignmentId);
            }
            return true;
        case 'programChangeEffectType':
            if (doc && doc.phase === 'editable' && doc.draft instanceof ProgramDraft) {
                doc.draft.changeEffectType(command.slot, command.effectType, command.defaults);
            }
            return true;
        case 'bankClearOverride':
            if (doc && doc.phase === 'editable' && doc.draft instanceof BankDraft) {
                doc.draft.clearOverride(command.key);
            }
            return true;
        case 'bankRestore':
            if (doc && doc.phase === 'editable' && doc.draft instanceof BankDraft) {
                doc.draft.restore(command.values);
            }
            return true;
        case 'bankResetUnits':
            if (doc && doc.phase === 'editable' && doc.draft instanceof BankDraft) {
                doc.draft.resetUnits(command.keys);
            }
            return true;
        case 'setProgramAssignmentId':
            if (doc) doc.programAssignmentId = command.assignmentId;
            return true;
        case 'setInputErrors':
            if (doc) doc.inputErrors = { ...command.errors };
            return true;
        default:
            return false;
    }
}
