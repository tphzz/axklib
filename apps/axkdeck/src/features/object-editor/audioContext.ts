import { getContext, setContext } from 'svelte';
import type { ImageTransport } from '../../lib/transport';
import type { AuditionWorkflow } from '../audition/workflow.svelte';
import type { MappingAudio } from '../program-mapping/audition';
import type { SelectionReadScheduler } from '../../lib/audio/selectionReadScheduler';
import type { EditorValues } from './draft.svelte';

export interface DetachedDraftPlayRequest {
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

// The editor uses the workspace audio service, so only one audition can own output.
export interface EditorAudioServices {
    transport: ImageTransport;
    audition: Pick<AuditionWorkflow, 'state' | 'autoplay' | 'playPrepared' | 'seekPrepared' | 'stop'> &
        Partial<
            Pick<
                AuditionWorkflow,
                | 'playingSampleBankId'
                | 'playingProgramId'
                | 'auditionableSampleObjectIds'
                | 'auditionableSampleBankObjectIds'
                | 'playAssignmentTarget'
            >
        >;
    mapping?: MappingAudio;
    selectionReads?: SelectionReadScheduler;
    playDraft?: (request: DetachedDraftPlayRequest) => Promise<void>;
    seekDraft?: (sourceFrame: number) => void;
    setDraftVolume?: (volume: number) => void;
    playheadSourceFrame?: () => number | null;
}
export const editorAudioContextKey = Symbol('editor-audio');
export const provideEditorAudio = (services: EditorAudioServices) => setContext(editorAudioContextKey, services);
export const editorAudio = (): EditorAudioServices | undefined => getContext(editorAudioContextKey);
