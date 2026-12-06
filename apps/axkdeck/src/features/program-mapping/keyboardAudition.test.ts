import { fireEvent, render, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import { mappingDetail } from '../../test/mappingEditorFixture';
import { editorAudio, type EditorAudioServices } from '../object-editor/audioContext';
import { objectEditors } from '../object-editor/context';
import { ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
import SampleMapping from '../devices/a-series/sample/SampleMapping.svelte';

vi.mock('../object-editor/context', () => ({ objectEditors: vi.fn() }));
vi.mock('../object-editor/audioContext', () => ({ editorAudio: vi.fn() }));

describe('inline mapping keyboard audition', () => {
    it('surfaces async playback errors even after a quick-click release', async () => {
        const transport = {
            objectDetail: vi.fn(async () => mappingDetail('sample')),
            startObjectParameterEdit: vi.fn(),
            waitForJob: vi.fn(),
        };
        const workflow = new ObjectEditorWorkflow({
            transport,
            refresh: vi.fn(),
            stopPlayback: vi.fn(),
            status: vi.fn(),
        });
        const document = (await workflow.load(1, 'sample'))!;
        let rejectPlay!: (error: Error) => void;
        const play = vi.fn(
            () =>
                new Promise<void>((_, reject) => {
                    rejectPlay = reject;
                }),
        );
        const release = vi.fn();
        vi.mocked(objectEditors).mockReturnValue(workflow);
        vi.mocked(editorAudio).mockReturnValue({
            mapping: { play, release },
        } as unknown as EditorAudioServices);

        const view = render(SampleMapping, { document, disabled: false });
        const key = view.getByRole('button', { name: 'C3' });
        key.setPointerCapture = vi.fn();
        key.hasPointerCapture = () => false;

        await fireEvent.pointerDown(key, { button: 0, pointerId: 1 });
        await fireEvent.pointerUp(key, { pointerId: 1 });
        expect(play).toHaveBeenCalledOnce();
        expect(release).toHaveBeenCalledOnce();

        rejectPlay(new Error('Activate audio and try again.'));
        await waitFor(() => expect(document.status).toBe('Activate audio and try again.'));
    });
});
