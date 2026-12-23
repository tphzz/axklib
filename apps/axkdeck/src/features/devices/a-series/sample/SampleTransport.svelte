<script lang="ts">
    import { sampleSnapshot } from '../../../../lib/objectEditing';
    import { onDestroy, untrack, tick } from 'svelte';
    import { on } from 'svelte/events';
    import type { ObjectEditorDocument } from '../../../object-editor/workflow.svelte';
    import type { EditorValues } from '../../../object-editor/draft.svelte';
    import { editorAudio } from '../../../object-editor/audioContext';
    import AttributeHelp from '../../../../lib/components/AttributeHelp.svelte';
    import Icon from '../../../../lib/components/Icon.svelte';
    import { loadEditorAudio } from '../../../object-editor/audioSource';
    import { draftPlaybackPlan, prepareSampleDraft } from './audition';
    import { sampleView } from './view.svelte';
    import { clamp, noteName, sourceFrame } from './geometry';
    import { userFacingMessage } from '../../../../lib/userFacingMessage';
    import BankPreview from '../bank/BankPreview.svelte';
    let { document, rate, disabled }: { document: ObjectEditorDocument; rate: number; disabled: boolean } = $props();
    const audio = editorAudio();
    const view = $derived(sampleView(document));
    let playbackRequest = 0;
    const bank = $derived(sampleSnapshot(document.detail)?.profile === 'a-series/sample-bank');
    const sourceDetail = $derived(bank ? document.previewDetail : document.detail);
    $effect(() => {
        document.detail;
        sourceDetail;
        untrack(() => {
            if (playing || busy) void audio?.audition.stop();
            view.release();
            resetCursor();
        });
    });
    let run = $state.raw<{
        values: EditorValues;
        start: number;
        length: number;
        speed: number;
        outputRate: number;
        sourceRate: number;
    }>();
    let detachedRunValues = $state.raw<EditorValues | undefined>(undefined);
    const playing = $derived(
        !!audio?.audition.state?.draft &&
            audio.audition.state.objectId === document.detail!.object.id &&
            audio.audition.state.status === 'playing',
    );
    const busy = $derived(
        !!audio?.audition.state?.draft &&
            audio.audition.state.objectId === document.detail!.object.id &&
            audio.audition.state.status === 'preparing',
    );
    const playbackValidation = $derived(
        sampleSnapshot(document.detail)?.editable === false && !document.draft.dirty
            ? document.conflict || Object.values(document.inputErrors ?? {}).find(Boolean) || ''
            : document.validation,
    );
    const status = $derived(
        playbackValidation ||
            document.status ||
            document.previewStatus ||
            (audio?.audition.state?.objectId === document.detail!.object.id ? audio.audition.state.error : '') ||
            (playing ? 'Playing' : busy ? 'Preparing audio' : 'Ready'),
    );
    function playbackOrigin() {
        const values = document.draft.values;
        return (
            Number(values['playback.start_frame'] ?? 0) +
            ([3, 5].includes(Number(values.loop_mode)) ? Math.max(0, Number(values['playback.length_frames']) - 1) : 0)
        );
    }
    function resetCursor() {
        playbackRequest += 1;
        view.cursor = playbackOrigin();
        run = undefined;
        detachedRunValues = undefined;
    }
    const idleOrigin = $derived(playbackOrigin());
    $effect(() => {
        const frame = idleOrigin;
        untrack(() => {
            if (!playing && !busy && !run) view.cursor = frame;
        });
    });
    $effect(() => {
        if (audio?.playheadSourceFrame) {
            if (playing) {
                const frame = audio.playheadSourceFrame();
                if (frame !== null) view.cursor = frame;
            } else if (detachedRunValues && !busy) {
                resetCursor();
            }
            return;
        }
        if (playing && run)
            view.cursor = sourceFrame(
                audio!.audition.state.playheadFrame,
                run.outputRate,
                run.sourceRate,
                run.speed,
                run.start,
                run.length,
                false,
            );
        else if (run && !busy) resetCursor();
    });
    $effect(() => {
        if (view.gain) view.gain.gain.value = view.volume / 100;
        if (audio?.setDraftVolume && (playing || busy)) audio.setDraftVolume(view.volume);
    });
    function sameDraftValues(a: Record<string, unknown>, b: Record<string, unknown>): boolean {
        if (a === b) return true;
        const aKeys = Object.keys(a);
        if (aKeys.length !== Object.keys(b).length) return false;
        return aKeys.every((key) => a[key] === b[key]);
    }
    $effect(() => {
        if (run && (disabled || document.draft.values !== run.values)) {
            resetCursor();
            if (playing || busy) void audio?.audition.stop();
        }
        if (detachedRunValues && (disabled || !sameDraftValues(document.draft.values, detachedRunValues))) {
            resetCursor();
            if (playing || busy) void audio?.audition.stop();
        }
    });
    $effect(() => {
        const release = on(window, 'keydown', (event) => {
            if (disabled) return;
            if (
                (event.target as HTMLElement)?.closest(
                    'input,select,textarea,button,[role=slider],[role=listbox],[role=dialog]',
                )
            )
                return;
            if (event.code === 'Space') {
                event.preventDefault();
                if (playing || busy) void audio?.audition.stop();
                else void play();
            } else if (event.key === 'Escape' && (playing || busy)) {
                event.preventDefault();
                void audio?.audition.stop();
            }
        });
        return release;
    });
    export async function play(monitor = false) {
        if (!audio || disabled || playbackValidation || !sourceDetail?.editing) return;
        const request = ++playbackRequest;
        const identity = document.detail!;
        const sourceIdentity = sourceDetail;
        const original = document.draft.values;
        const values = { ...original };
        if (monitor) {
            const start = Math.max(0, Number(values.loop_start_frame) + Math.round((view.monitorMs / 1000) * rate));
            values['playback.start_frame'] = start;
            values['playback.length_frames'] =
                Number(values.loop_start_frame) + Number(values.loop_length_frames) - start;
            values.loop_mode = 1;
        }
        const cursor = view.cursor;
        if (audio.playDraft) {
            detachedRunValues = original;
            try {
                await audio.playDraft({
                    objectId: identity.object.id,
                    sourceObjectId: sourceIdentity.object.id,
                    values: original,
                    note: view.note,
                    cursor,
                    volume: view.volume,
                    monitor,
                    monitorMs: view.monitorMs,
                    rate,
                });
            } catch (error) {
                if (request === playbackRequest && document.detail === identity)
                    document.status = userFacingMessage(error);
            }
            return;
        }
        try {
            await audio.audition.playPrepared(document.sessionId, identity.object.id, async (context, signal) => {
                const source =
                    view.source ??
                    (await loadEditorAudio(
                        audio.transport,
                        document.sessionId,
                        sourceIdentity.object.id,
                        context,
                        signal,
                    ));
                signal.throwIfAborted();
                view.source = source;
                view.gain?.disconnect();
                view.gain = context.createGain();
                view.gain.gain.value = view.volume / 100;
                view.gain.connect(context.destination);
                const plan = draftPlaybackPlan(values, source.sampleRate, context.sampleRate, view.note);
                run = {
                    values: original,
                    start: plan.start,
                    length: plan.length,
                    speed: plan.speed,
                    outputRate: context.sampleRate,
                    sourceRate: source.sampleRate,
                };
                const prepared = await prepareSampleDraft(
                    audio.transport,
                    document.sessionId,
                    sourceIdentity.object.id,
                    sampleSnapshot(sourceIdentity)!,
                    values,
                    view.note,
                    context,
                    signal,
                    { source, output: view.gain },
                );
                return {
                    ...prepared,
                    objectId: identity.object.id,
                    descriptor: { ...prepared.descriptor, objectId: identity.object.id },
                };
            });
            await tick();
            if (
                request !== playbackRequest ||
                disabled ||
                document.detail !== identity ||
                sourceDetail !== sourceIdentity
            )
                return;
            if (
                !monitor &&
                playing &&
                run &&
                cursor !== playbackOrigin() &&
                cursor >= run.start &&
                cursor < run.start + run.length
            )
                seek(cursor);
        } catch (error) {
            if (request === playbackRequest && document.detail === identity) document.status = userFacingMessage(error);
        }
    }
    export function seek(frame: number) {
        if (audio?.seekDraft && playing) {
            audio.seekDraft(frame);
            return;
        }
        if (playing && run)
            audio?.audition.seekPrepared(
                Math.round(((frame - run.start) * run.outputRate) / run.sourceRate / run.speed),
            );
    }
    onDestroy(() => {
        playbackRequest += 1;
        if (playing || busy) void audio?.audition.stop();
        view.release();
    });
</script>

<footer class="sample-transport">
    <button
        class="audition-button"
        aria-label={playing || busy ? 'Stop draft preview' : 'Play draft'}
        disabled={!playing && !busy && (disabled || !!playbackValidation || !sourceDetail?.editing)}
        onclick={() => (playing || busy ? void audio?.audition.stop() : void play())}
        ><Icon name={playing || busy ? 'stop' : 'play'} size={13} /><span>{playing || busy ? 'Stop' : 'Audition'}</span
        ></button
    >
    {#if bank}<BankPreview {document} onready={() => void play()} />{/if}
    <button
        class="editor-icon"
        aria-label="Return to wave start"
        title="Return to wave start"
        disabled={!sourceDetail?.editing}
        onclick={() => {
            view.cursor = Number(document.draft.values['playback.start_frame']);
            seek(view.cursor);
        }}><Icon name="undo" size={13} /></button
    >
    <span class="playhead-readout">{(view.cursor / rate).toFixed(3)} <small>s</small></span>
    <div class="preview-note">
        <input
            class="editor-control"
            aria-label="Preview MIDI note"
            type="number"
            min="0"
            max="127"
            value={view.note}
            onchange={(event) => {
                const value = event.currentTarget.valueAsNumber;
                if (Number.isFinite(value)) {
                    void audio?.audition.stop();
                    view.note = Math.round(clamp(value, 0, 127));
                }
            }}
        /><span class="editor-meta">{noteName(view.note)}</span>
    </div>
    <div class="monitor-volume">
        <span class="editor-meta">Vol</span><input
            class="editor-slider"
            type="range"
            aria-label="Audition volume"
            min="0"
            max="100"
            step="1"
            bind:value={view.volume}
        />
    </div>
    {#if audio}<label class="autoplay"
            ><input class="compact-checkbox" type="checkbox" bind:checked={audio.audition.autoplay} />Autoplay</label
        >{/if}
    <span class="loop-readout editor-meta"
        >Loop {(Number(document.draft.values.loop_length_frames ?? 0) / rate).toFixed(3)} s</span
    >
    <span class="transport-status" role="status" title={status}>{status}</span>
    <AttributeHelp
        label="Draft audition"
        description={'Preview applies playback and loop bounds, pitch, level and pan.\n\nFilter, envelopes, LFO, routing and effects are stored for sampler playback. Audition volume and loop monitoring are local preview settings.'}
        ><Icon name="info" size={13} /></AttributeHelp
    >
</footer>

<style>
    .sample-transport {
        display: flex;
        align-items: center;
        gap: 6px;
        padding: 5px 8px;
        flex: 0 0 auto;
        min-height: 36px;
        border-top: 1px solid var(--color-border);
        background: var(--color-panel-raised);
    }
    .audition-button {
        display: inline-flex;
        align-items: center;
        gap: 5px;
        height: 26px;
        width: 82px;
        flex: 0 0 82px;
        justify-content: center;
        padding: 0 8px;
        border: 1px solid var(--color-accent);
        border-radius: 3px;
        background: var(--color-accent);
        color: var(--color-action-text);
        font-size: 11px;
        font-weight: 600;
    }
    .playhead-readout {
        font: 11px var(--font-mono, monospace);
        width: 64px;
        flex-shrink: 0;
        text-align: right;
        white-space: nowrap;
    }
    small,
    .editor-meta {
        color: var(--color-text);
        font-size: 10px;
    }
    .preview-note {
        display: flex;
        align-items: center;
        gap: 4px;
        flex-shrink: 0;
    }
    .preview-note input {
        width: 44px;
    }
    .monitor-volume {
        display: flex;
        align-items: center;
        width: 84px;
        gap: 4px;
        flex-shrink: 0;
    }
    .autoplay {
        display: flex;
        align-items: center;
        gap: 4px;
        font-size: 10px;
        color: var(--color-text);
        white-space: nowrap;
        flex-shrink: 0;
    }
    .transport-status {
        flex: 1;
        min-width: 30px;
        text-align: right;
        color: var(--color-text);
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
        font-size: 10px;
        line-height: 18px;
    }
    .loop-readout {
        flex: 0 0 auto;
        white-space: nowrap;
    }
    :global([data-editor-under~='500']) .audition-button {
        width: 30px;
        flex-basis: 30px;
    }
    :global([data-editor-under~='1200']) .loop-readout {
        display: none;
    }
    :global([data-editor-under~='900']) .sample-transport {
        flex-wrap: wrap;
    }
    :global([data-editor-under~='900']) .monitor-volume {
        width: 65px;
    }
    :global([data-editor-under~='500']) .audition-button > span,
    :global([data-editor-under~='500']) .autoplay,
    :global([data-editor-under~='500']) .monitor-volume {
        display: none;
    }
    :global([data-editor-under~='500']) .sample-transport {
        gap: 4px;
    }
</style>
