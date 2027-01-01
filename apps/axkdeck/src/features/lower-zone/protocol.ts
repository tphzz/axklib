import type { EditorValues } from '../object-editor/draft.svelte';
import type { DraftAssignment } from '../devices/a-series/program/draft.svelte';
import type { ProgramEditorCatalog } from '../../lib/objectEditing';
import type { AudioIdentity, ObjectDetail } from '../../lib/transport';
import type { InspectorSelection, ProgramSampleSelectRow } from '../../lib/types';
import type { MappingRole } from '../program-mapping/protocol';

export interface LowerZoneWindowContext {
    imageName: string;
    volumeName: string;
    objectName: string;
    objectKind: 'program' | 'sample-bank' | 'sample' | 'wave-data' | 'sequence' | null;
    dirty: boolean;
    liveUsbAccess: 'read-only' | 'read-write' | null;
    multiPartContext: { partLabel: string; programNumber: number } | null;
}

export interface LowerZoneIdleState {
    title: string;
    detail: string;
    modeLabel: string;
}

export interface LowerZoneDocumentSnapshot {
    sessionId: number;
    objectId: string;
    detail: ObjectDetail;
    programCatalog?: ProgramEditorCatalog;
    storedValues: EditorValues;
    baselineValues: EditorValues;
    programDefinitions?: DraftAssignment[];
    bankMemberValues?: EditorValues;
    canUndo: boolean;
    canRedo: boolean;
    conflict: string;
    status: string;
    phase: 'editable' | 'saving' | 'unconfirmed' | 'refresh-failed';
    jobId: number | null;
    inputErrors: Record<string, string>;
    previewMemberId: string | null | undefined;
    previewDetail: ObjectDetail | null;
    previewStatus: string;
    programAssignmentId: number;
    draftRevision: number;
}

export interface LowerZoneAuditionSnapshot {
    status: 'idle' | 'preparing' | 'playing' | 'failed';
    objectId: string | null;
    playingProgramId?: string;
    playingSampleBankId?: string;
    auditionableSampleIds?: string[];
    auditionableSampleBankIds?: string[];
    draft: boolean;
    error: string;
    autoplay: boolean;
    playheadFrame: number;
    playheadSourceFrame: number | null;
}

export interface LowerZoneComparisonEntrySnapshot {
    id: string;
    name: string;
    values?: EditorValues;
    error?: string;
}

export interface LowerZoneRpcReply {
    requestId: string;
    ok: boolean;
    result?: unknown;
    error?: string;
}

export interface LowerZoneStateMessage {
    owner: string;
    version: number;
    ackedClientSeq: number;
    sessionId: number | null;
    audioIdentity?: AudioIdentity;
    windowContext: LowerZoneWindowContext;
    idle: LowerZoneIdleState | null;
    selection: InspectorSelection;
    assignmentQuery: string;
    multiPartContext: { partLabel: string; programNumber: number } | null;
    document: LowerZoneDocumentSnapshot | null;
    comparisonCount: number;
    comparisonStatus: string;
    comparisonEntries: LowerZoneComparisonEntrySnapshot[];
    editorsLocked: boolean;
    audition: LowerZoneAuditionSnapshot;
    reply?: LowerZoneRpcReply;
}

export type LowerZoneCommand =
    | { kind: 'ready' }
    | { kind: 'reattach' }
    | { kind: 'patch'; clientSeq?: number; objectId: string; values: EditorValues }
    | { kind: 'beginGesture'; clientSeq?: number; objectId: string }
    | { kind: 'endGesture'; clientSeq?: number; objectId: string }
    | { kind: 'cancelGesture'; clientSeq?: number; objectId: string }
    | { kind: 'undo'; clientSeq?: number; objectId: string }
    | { kind: 'redo'; clientSeq?: number; objectId: string }
    | { kind: 'discard'; clientSeq?: number; objectId: string }
    | { kind: 'save'; clientSeq?: number; objectId: string }
    | { kind: 'recover'; clientSeq?: number; objectId: string }
    | { kind: 'openConversion'; objectId: string }
    | {
          kind: 'programAddAssignment';
          clientSeq?: number;
          objectId: string;
          target: { objectId: string; kind: string; name: string };
          defaults: EditorValues;
      }
    | { kind: 'programRemoveAssignment'; clientSeq?: number; objectId: string; assignmentId: number }
    | {
          kind: 'programChangeEffectType';
          clientSeq?: number;
          objectId: string;
          slot: number;
          effectType: number;
          defaults: number[];
      }
    | { kind: 'bankClearOverride'; clientSeq?: number; objectId: string; key: string }
    | { kind: 'bankRestore'; clientSeq?: number; objectId: string; values: EditorValues }
    | { kind: 'bankResetUnits'; clientSeq?: number; objectId: string; keys: string[] }
    | { kind: 'setProgramAssignmentId'; clientSeq?: number; objectId: string; assignmentId: number }
    | { kind: 'setPreviewMember'; clientSeq?: number; objectId: string; memberId: string | null }
    | { kind: 'setInputErrors'; clientSeq?: number; objectId: string; errors: Record<string, string> }
    | { kind: 'setAssignmentQuery'; query: string }
    | { kind: 'selectAssignment'; row: ProgramSampleSelectRow }
    | {
          kind: 'auditionPlayDraft';
          objectId: string;
          sourceObjectId: string;
          values: EditorValues;
          note: number;
          cursor: number;
          volume: number;
          monitor: boolean;
          monitorMs: number;
          rate: number;
      }
    | { kind: 'auditionPlayTarget'; targetObjectId: string; targetKind: 'SBNK' | 'SBAC' }
    | { kind: 'auditionSeek'; frame: number }
    | { kind: 'auditionStop' }
    | { kind: 'auditionVolume'; volume: number }
    | { kind: 'setAutoplay'; autoplay: boolean }
    | {
          kind: 'mappingNote';
          objectId: string;
          role: MappingRole;
          token: string;
          note: number;
          velocity: number;
      }
    | { kind: 'mappingRelease'; token: string }
    | { kind: 'openMapping'; role: MappingRole }
    | { kind: 'rpcObjectDetail'; requestId: string; sessionId: number; objectId: string }
    | {
          kind: 'rpcPreview';
          requestId: string;
          sessionId: number;
          objectId: string;
          bins: number;
          readIntent?: 'SELECTED' | 'REFINEMENT';
      }
    | { kind: 'rpcPrepareAuditionBundle'; requestId: string; sessionId: number; objectIds: string[] }
    | { kind: 'rpcDeleteAudition'; requestId: string; auditionId: string };

export interface LowerZoneHostAdapter {
    open(): Promise<void>;
    close(): Promise<void>;
    focus(): Promise<void>;
    focusMain(): Promise<void>;
    publish(message: LowerZoneStateMessage): Promise<void>;
    authorizeAudition(auditionId: string, sizeBytes: number): Promise<void>;
    listenCommands(handler: (command: LowerZoneCommand) => void): Promise<() => void>;
    listenReattached(handler: () => void): Promise<() => void>;
}

export interface LowerZoneWindowAdapter {
    send(command: LowerZoneCommand): Promise<void>;
    listenState(handler: (message: LowerZoneStateMessage) => void): Promise<() => void>;
    readAuditionBytes(auditionId: string): Promise<ArrayBuffer>;
    setTitle?(title: string): Promise<void>;
}
