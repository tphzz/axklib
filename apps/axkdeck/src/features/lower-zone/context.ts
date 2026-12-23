import { getContext, setContext } from 'svelte';
import type { InspectorSelection, ProgramSampleSelectRow, WorkspaceView } from '../../lib/types';
import type { WorkspaceMode } from '../workspace/contracts';

export interface LowerZoneWorkspaceMeta {
    mode: WorkspaceMode;
    documentFormatId: string | null;
    workspaceView: WorkspaceView;
    imageName: string;
    volumeName: string;
    liveUsbAccess: 'read-only' | 'read-write' | null;
    selection: InspectorSelection;
}

export interface LowerZoneASeriesMeta {
    multiPartContext: { partLabel: string; programNumber: number } | null;
    assignmentQuery: string;
    onassignmentquerychange: (query: string) => void;
    onassignmentselect: (row: ProgramSampleSelectRow) => void;
}

export interface LowerZoneShellContext {
    readonly available: boolean;
    readonly detached: boolean;
    readonly isDetachedWindow: boolean;
    readonly canDetach: boolean;
    detach(): void;
    reattach(): void;
    focus(): void;
    setWorkspaceMeta?(meta: LowerZoneWorkspaceMeta): void;
    setASeriesMeta?(meta: LowerZoneASeriesMeta | null): void;
}

const key = Symbol('axkdeck-lower-zone');

export function provideLowerZone(value: LowerZoneShellContext): void {
    setContext(key, value);
}

export function useLowerZone(): LowerZoneShellContext | undefined {
    return getContext<LowerZoneShellContext | undefined>(key);
}
