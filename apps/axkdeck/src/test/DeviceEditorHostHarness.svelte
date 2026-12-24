<script lang="ts">
    import { untrack } from 'svelte';
    import DeviceEditorHost from '../features/object-editor/DeviceEditorHost.svelte';
    import { provideObjectEditors } from '../features/object-editor/context';
    import { provideEditorAudio, type EditorAudioServices } from '../features/object-editor/audioContext';
    import { provideLowerZone, type LowerZoneShellContext } from '../features/lower-zone/context';
    import type { ObjectEditorWorkflow } from '../features/object-editor/workflow.svelte';
    import type { InspectorSelection, SampleWaveformPreview } from '../lib/types';

    let {
        workflow,
        sessionId = 1,
        sample = 'A',
        kind = 'sample',
        visible = true,
        preview = { preview: { lanes: [] } } as unknown as SampleWaveformPreview,
        audio,
        lowerZone,
    }: {
        workflow: ObjectEditorWorkflow;
        sessionId?: number;
        sample?: string;
        kind?: 'sample' | 'sample-bank';
        visible?: boolean;
        preview?: SampleWaveformPreview;
        audio?: EditorAudioServices;
        lowerZone?: LowerZoneShellContext;
    } = $props();
    provideObjectEditors(untrack(() => workflow));
    untrack(() => {
        if (audio) provideEditorAudio(audio);
        if (lowerZone) provideLowerZone(lowerZone);
    });
    const selection = $derived({
        kind,
        item: { objectId: sample },
        preview,
    } as unknown as InspectorSelection);
</script>

{#if visible}<DeviceEditorHost {sessionId} {selection} />{/if}
