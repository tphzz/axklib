import { fireEvent, render, waitFor } from '@testing-library/svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { ImageTransport, ObjectDetail } from '../../lib/transport';
import type { InspectorSelection, SampleWaveformPreview } from '../../lib/types';
import { sampleConversionFixture, sampleFormatFixture } from '../../test/sampleFormatFixture';
import { ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
import type { AuditionWorkflow } from '../audition/workflow.svelte';
import type { MappingAudition } from '../program-mapping/audition';
import LayoutControls from '../../lib/components/LayoutControls.svelte';
import DetachedLowerZoneWindow from './DetachedLowerZoneWindow.svelte';
import { LowerZoneClient } from './client.svelte';
import { LowerZoneController } from './controller.svelte';
import type {
    LowerZoneCommand,
    LowerZoneDocumentSnapshot,
    LowerZoneHostAdapter,
    LowerZoneStateMessage,
    LowerZoneWindowAdapter,
} from './protocol';

beforeEach(() => vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockReturnValue(null));

function sampleDetail(id: string): ObjectDetail {
    return {
        formatId: 'yamaha.a-series',
        profile: 'a-series',
        image: { revision: 1 },
        object: { id, key: id, type: 'SBNK', name: `Sample ${id}` },
        formatConversion: sampleConversionFixture(),
        editing: {
            profile: 'a-series/sample',
            editable: true,
            reason: '',
            payloadSha256: 'a'.repeat(64),
            parameters: {
                level: 100,
                pan: 0,
                coarse_tune: 3,
                fine_tune_cents: 0,
                fixed_pitch: false,
                random_pitch: 0,
                loop_mode: 4,
                loop_start_frame: 0,
                loop_length_frames: 100,
            },
            playbackWindow: { start_frame: 0, length_frames: 100 },
            maximumFrames: 100,
            canEditPlayback: true,
            eqCoefficients: [-15904, 7738, 8192, 15904, -7738],
            blockedParameters: [],
            blockedParameterReasons: {},
            ...sampleFormatFixture(),
            unavailableParameters: {},
            partitionIndex: 0,
            volumeName: 'a_foo',
            sources: [],
        },
    } as unknown as ObjectDetail;
}

function createPairedAdapters() {
    const commandHandlers = new Set<(command: LowerZoneCommand) => void>();
    const stateHandlers = new Set<(message: LowerZoneStateMessage) => void>();
    const reattachHandlers = new Set<() => void>();
    let opened = false;
    let lastTitle = '';
    const open = vi.fn(async () => {
        opened = true;
    });
    const close = vi.fn(async () => {
        opened = false;
    });
    const focus = vi.fn(async () => undefined);
    const focusMain = vi.fn(async () => undefined);
    const authorizeAudition = vi.fn(async () => undefined);
    const setTitle = vi.fn(async (title: string) => {
        lastTitle = title;
    });
    const publish = vi.fn(async (message: LowerZoneStateMessage) => {
        const cloned = JSON.parse(JSON.stringify(message)) as LowerZoneStateMessage;
        for (const handler of stateHandlers) handler(cloned);
    });
    const send = vi.fn(async (command: LowerZoneCommand) => {
        const cloned = JSON.parse(JSON.stringify(command)) as LowerZoneCommand;
        for (const handler of commandHandlers) handler(cloned);
    });

    const host: LowerZoneHostAdapter = {
        open,
        close,
        focus,
        focusMain,
        publish,
        authorizeAudition,
        listenCommands: async (handler) => {
            commandHandlers.add(handler);
            return () => commandHandlers.delete(handler);
        },
        listenReattached: async (handler) => {
            reattachHandlers.add(handler);
            return () => reattachHandlers.delete(handler);
        },
    };

    const windowAdapter: LowerZoneWindowAdapter = {
        send,
        listenState: async (handler) => {
            stateHandlers.add(handler);
            return () => stateHandlers.delete(handler);
        },
        readAuditionBytes: vi.fn(async () => new ArrayBuffer(0)),
        setTitle,
    };

    return {
        host,
        windowAdapter,
        open,
        close,
        focus,
        focusMain,
        authorizeAudition,
        publish,
        send,
        setTitle,
        isOpened: () => opened,
        lastTitle: () => lastTitle,
        triggerExternalClose: () => {
            opened = false;
            for (const handler of reattachHandlers) handler();
        },
    };
}

describe('Detachable lower zone host <-> detached window sync', () => {
    it('syncs edits, undo/redo, dirty title, idle modes, and preserves unsaved drafts across close-to-reattach', async () => {
        const pair = createPairedAdapters();
        const transport = {
            objectDetail: vi.fn(async (_sessionId: number, id: string) => sampleDetail(id)),
            startObjectParameterEdit: vi.fn(async () => ({ jobId: 9, status: 'queued' })),
            waitForJob: vi.fn(async () => ({ jobId: 9, status: 'completed' })),
            audioIdentity: vi.fn(() => ({ imageId: 'img-1', documentId: 'doc-1', revision: 1 })),
        } as unknown as ImageTransport;
        const editors = new ObjectEditorWorkflow({
            transport,
            refresh: vi.fn(async () => undefined),
            stopPlayback: vi.fn(),
            status: vi.fn(),
        });
        const audition = {
            state: { objectId: null, status: 'idle', playheadFrame: 0 },
            autoplay: false,
            unlock: vi.fn(),
            stop: vi.fn(async () => undefined),
            playPrepared: vi.fn(async () => undefined),
            seekPrepared: vi.fn(),
        } as unknown as AuditionWorkflow;
        const mappingAudio = {
            play: vi.fn(async () => undefined),
            release: vi.fn(),
        } as unknown as MappingAudition;

        let sessionId: number | null = 1;
        const controller = new LowerZoneController({
            transport,
            editors,
            audition,
            mappings: [],
            mappingAudio,
            sessionId: () => sessionId,
        });
        await controller.connect(pair.host);

        const doc = (await editors.load(1, 'sample-1'))!;
        const preview: SampleWaveformPreview = {
            previewState: 'ready',
            preview: {
                lanes: [
                    { role: 'mono', sampleRate: 44100, storedFrameCount: 100, bins: [{ minimum: -0.2, maximum: 0.2 }] },
                ],
            },
        } as unknown as SampleWaveformPreview;
        const selection = {
            kind: 'sample',
            item: { objectId: 'sample-1', name: 'Sample sample-1' },
            preview,
        } as unknown as InspectorSelection;

        controller.activeDocument = doc;
        controller.setWorkspaceMeta({
            mode: 'device',
            documentFormatId: 'yamaha.a-series',
            workspaceView: 'samples',
            imageName: 'HD50_partition-test.hds',
            volumeName: 'a_foo',
            liveUsbAccess: null,
            selection,
        });

        controller.detach();
        expect(controller.detached).toBe(true);
        expect(audition.unlock).toHaveBeenCalledTimes(1);
        expect(pair.open).toHaveBeenCalledTimes(1);

        const view = render(DetachedLowerZoneWindow, { adapter: pair.windowAdapter });

        await view.findByRole('tab', { name: 'Trim/Loop' });
        expect(view.container.querySelector('.context-name')?.textContent?.trim()).toBe('Sample sample-1');
        expect(view.container.querySelector('.context-trail')?.textContent).toContain(
            'a_foo · HD50_partition-test.hds',
        );
        // Detached window shows Reattach in the context strip and does NOT show a Detach button in the TabBar.
        expect(view.getByRole('button', { name: 'Reattach editor to main window' })).toBeTruthy();
        expect(view.queryByRole('button', { name: 'Detach editor to window' })).toBeNull();
        expect(pair.lastTitle()).toBe('Sample sample-1 — Sample — HD50_partition-test.hds · axkdeck');

        // Edit in main -> publishes dirty state to detached window.
        doc.draft.set('level', 84);
        await controller.publishNow();
        await waitFor(() => {
            expect(view.container.querySelector('.dirty-dot')).not.toBeNull();
            expect(pair.lastTitle()).toBe('Sample sample-1 • — Sample — HD50_partition-test.hds · axkdeck');
        });

        // Click Undo in detached window -> relays to main authoritative draft!
        const undoButton = view.getByRole('button', { name: 'Undo Sample edit' });
        await fireEvent.click(undoButton);
        await waitFor(() => {
            expect(doc.draft.values.level).toBe(100);
            expect(doc.draft.dirty).toBe(false);
        });

        // Click Redo in detached window -> restores edit in main!
        const redoButton = view.getByRole('button', { name: 'Redo Sample edit' });
        await fireEvent.click(redoButton);
        await waitFor(() => {
            expect(doc.draft.values.level).toBe(84);
            expect(doc.draft.dirty).toBe(true);
        });

        // Switch main to Files mode -> detached window enters DS-06 idle state cleanly.
        controller.setWorkspaceMeta({
            ...controller.workspaceMeta,
            mode: 'files',
        });
        await controller.publishNow();
        await waitFor(() => {
            expect(view.getByText('Files mode active')).toBeTruthy();
        });

        // Switch back to Device mode -> editor returns with unsaved draft intact.
        controller.setWorkspaceMeta({
            ...controller.workspaceMeta,
            mode: 'device',
        });
        await controller.publishNow();
        await view.findByRole('tab', { name: 'Trim/Loop' });

        // Close detached window externally -> reattaches silently without losing the unsaved draft!
        pair.triggerExternalClose();
        expect(controller.detached).toBe(false);
        expect(doc.draft.values.level).toBe(84);
        expect(doc.draft.dirty).toBe(true);

        // Detach again, then close the image session -> auto-reattaches and closes detached window!
        controller.detach();
        expect(controller.detached).toBe(true);
        sessionId = null;
        controller.handleSessionChange(null);
        expect(controller.detached).toBe(false);
        expect(pair.close).toHaveBeenCalled();

        controller.dispose();
    });
});

describe('LayoutControls detached lower-zone indicator', () => {
    it('shows detached dot, focuses on click, and reattaches on Shift+click or contextmenu', async () => {
        const ontoggleeditor = vi.fn();
        const onfocuseditor = vi.fn();
        const onreattacheditor = vi.fn();
        const view = render(LayoutControls, {
            libraryOpen: true,
            editorOpen: false,
            editorAvailable: false,
            editorDetached: true,
            inspectorOpen: true,
            ontogglelibrary: vi.fn(),
            ontoggleeditor,
            onfocuseditor,
            onreattacheditor,
            ontoggleinspector: vi.fn(),
        });

        const button = view.getByRole('button', { name: 'Editor panel (detached)' });
        expect(button.hasAttribute('disabled')).toBe(false);
        expect(button.classList.contains('active')).toBe(true);
        expect(button.querySelector('.detached-dot')).not.toBeNull();

        await fireEvent.click(button);
        expect(onfocuseditor).toHaveBeenCalledTimes(1);
        expect(ontoggleeditor).not.toHaveBeenCalled();

        await fireEvent.click(button, { shiftKey: true });
        expect(onreattacheditor).toHaveBeenCalledTimes(1);

        await fireEvent.contextMenu(button);
        expect(onreattacheditor).toHaveBeenCalledTimes(2);

        await fireEvent.keyDown(button, { key: 'Enter', shiftKey: true });
        expect(onreattacheditor).toHaveBeenCalledTimes(3);
    });
});

describe('LowerZoneClient snapshot reference stability and active-object remote safety', () => {
    it('preserves storedValues reference on unchanged playhead snapshots and never binds active object to non-remote member cache', async () => {
        const { LowerZoneClient } = await import('./client.svelte');
        const { RemoteEditorDraft } = await import('./remoteDraft.svelte');
        const pair = createPairedAdapters();
        const client = new LowerZoneClient(pair.windowAdapter);
        await client.connect();

        const detail = sampleDetail('s1');
        const baseSnapshot: LowerZoneDocumentSnapshot = {
            sessionId: 1,
            objectId: 's1',
            detail,
            programCatalog: undefined,
            storedValues: { level: 100, pan: 0, coarse_tune: 3 },
            baselineValues: { level: 100, pan: 0, coarse_tune: 3 },
            canUndo: false,
            canRedo: false,
            conflict: '',
            status: '',
            phase: 'editable',
            jobId: null,
            inputErrors: {},
            previewMemberId: undefined,
            previewDetail: null,
            previewStatus: '',
            programAssignmentId: 0,
            draftRevision: 1,
        };
        const msg = (version: number, playheadSourceFrame: number | null): LowerZoneStateMessage => ({
            version,
            owner: 'owner-1',
            ackedClientSeq: 0,
            sessionId: 1,
            editorsLocked: false,
            selection: { kind: 'sample', item: { objectId: 's1', name: 'Sample s1' } } as unknown as InspectorSelection,
            audioIdentity: { imageId: 'img-1', documentId: 'doc-1', revision: 1 },
            multiPartContext: null,
            assignmentQuery: '',
            windowContext: {
                imageName: 'test.hds',
                volumeName: 'Vol 1',
                objectName: 'Sample s1',
                objectKind: 'sample',
                dirty: false,
                liveUsbAccess: null,
                multiPartContext: null,
            },
            idle: null,
            document: baseSnapshot,
            comparisonCount: 0,
            comparisonStatus: '',
            comparisonEntries: [],
            audition: {
                status: playheadSourceFrame !== null ? 'playing' : 'idle',
                objectId: 's1',
                draft: true,
                playheadFrame: 0,
                playheadSourceFrame,
                error: '',
                autoplay: false,
            },
        });

        await pair.host.publish(msg(1, null));
        expect(client.activeDocument?.draft).toBeInstanceOf(RemoteEditorDraft);
        const firstValuesRef = client.activeDocument!.draft.values;
        const firstDetailRef = client.activeDocument!.detail;
        expect(pair.setTitle).toHaveBeenCalledTimes(1);

        // Playhead update with unchanged detail and draftRevision must preserve both
        // storedValues and detail references and must not spam setTitle IPC.
        await pair.host.publish(msg(2, 42));
        expect(client.activeDocument!.draft.values).toBe(firstValuesRef);
        expect(client.activeDocument!.detail).toBe(firstDetailRef);
        expect(pair.setTitle).toHaveBeenCalledTimes(1);

        // When detail actually changes, doc.detail updates to the new object.
        const updatedDetail = {
            ...detail,
            image: { revision: 2 },
        } as unknown as ObjectDetail;
        await pair.host.publish({
            ...msg(3, 42),
            document: { ...baseSnapshot, detail: updatedDetail },
        });
        expect(client.activeDocument!.detail).not.toBe(firstDetailRef);
        expect(client.activeDocument!.detail?.image.revision).toBe(2);

        // Switching selection to s2 while document is still null must NOT return a dead non-remote doc (B3).
        const workflow = client.createWorkflowProxy();
        await pair.host.publish({
            ...msg(4, null),
            selection: { kind: 'sample', item: { objectId: 's2', name: 'Sample s2' } } as unknown as InspectorSelection,
            document: null,
        });
        const pendingLoad = await workflow.load(1, 's2');
        expect(pendingLoad).toBeNull();

        client.dispose();
    });

    it('stops after one TrimLoop waveform refinement RPC and keeps detached playback alive across playhead ticks', async () => {
        const pair = createPairedAdapters();
        const refinedBins = Array.from({ length: 100 }, () => ({ minimum: -0.5, maximum: 0.5 }));
        const previewSpy = vi.fn(async () => ({
            imageId: 'img-1',
            documentId: 'doc-1',
            revision: 1,
            objectId: 'sample-1',
            lanes: [{ role: 'mono', sampleRate: 44100, storedFrameCount: 100, bins: refinedBins }],
        }));
        const transport = {
            objectDetail: vi.fn(async (_sessionId: number, id: string) => sampleDetail(id)),
            preview: previewSpy,
            audioIdentity: vi.fn(() => ({ imageId: 'img-1', documentId: 'doc-1', revision: 1 })),
        } as unknown as ImageTransport;
        const editors = new ObjectEditorWorkflow({
            transport,
            refresh: vi.fn(async () => undefined),
            stopPlayback: vi.fn(),
            status: vi.fn(),
        });
        const auditionState = { objectId: null as string | null, status: 'idle', playheadFrame: 0, draft: false };
        const audition = {
            get state() {
                return auditionState;
            },
            autoplay: false,
            unlock: vi.fn(),
            stop: vi.fn(async () => undefined),
            playPrepared: vi.fn(async () => undefined),
            seekPrepared: vi.fn(),
        } as unknown as AuditionWorkflow;
        const controller = new LowerZoneController({
            transport,
            editors,
            audition,
            mappings: [],
            mappingAudio: { play: vi.fn(), release: vi.fn() } as unknown as MappingAudition,
            sessionId: () => 1,
        });
        await controller.connect(pair.host);

        const doc = (await editors.load(1, 'sample-1'))!;
        const selection = {
            kind: 'sample',
            item: { objectId: 'sample-1', name: 'Sample sample-1' },
            preview: {
                previewState: 'ready',
                preview: {
                    lanes: [
                        {
                            role: 'mono',
                            sampleRate: 44100,
                            storedFrameCount: 100,
                            bins: [{ minimum: -0.2, maximum: 0.2 }],
                        },
                    ],
                },
            },
        } as unknown as InspectorSelection;
        controller.activeDocument = doc;
        controller.setWorkspaceMeta({
            mode: 'device',
            documentFormatId: 'yamaha.a-series',
            workspaceView: 'samples',
            imageName: 'test.hds',
            volumeName: 'Vol',
            liveUsbAccess: null,
            selection,
        });

        controller.detach();
        const view = render(DetachedLowerZoneWindow, { adapter: pair.windowAdapter });
        await view.findByRole('tab', { name: 'Trim/Loop' });

        // Wait well past TrimLoop's 100 ms refinement timer; refinement must run once and stay settled.
        await new Promise((resolve) => setTimeout(resolve, 350));
        expect(previewSpy).toHaveBeenCalledTimes(1);

        // Simulate active detached playback + multiple playhead ticks; detached window must NOT send auditionStop.
        pair.send.mockClear();
        auditionState.objectId = 'sample-1';
        auditionState.status = 'playing';
        auditionState.draft = true;
        auditionState.playheadFrame = 10;
        await controller.publishNow();
        auditionState.playheadFrame = 30;
        await controller.publishNow();
        auditionState.playheadFrame = 60;
        await controller.publishNow();
        await new Promise((resolve) => setTimeout(resolve, 50));

        const stopCommands = pair.send.mock.calls.filter(([cmd]) => cmd.kind === 'auditionStop');
        expect(stopCommands).toHaveLength(0);

        view.unmount();
        controller.dispose();
    });

    it('gates publishIfChanged until open resolves and cleans up cleanly on open failure or early reattach', async () => {
        const pair = createPairedAdapters();
        let resolveOpen!: () => void;
        let rejectOpen!: (error: Error) => void;
        let openCall = 0;
        pair.open.mockImplementation(
            () =>
                new Promise<void>((resolve, reject) => {
                    openCall++;
                    resolveOpen = resolve;
                    rejectOpen = reject;
                }),
        );
        const onStatus = vi.fn();
        const transport = {
            objectDetail: vi.fn(async (_sessionId: number, id: string) => sampleDetail(id)),
            audioIdentity: vi.fn(() => ({ imageId: 'img-1', documentId: 'doc-1', revision: 1 })),
        } as unknown as ImageTransport;
        const editors = new ObjectEditorWorkflow({
            transport,
            refresh: vi.fn(async () => undefined),
            stopPlayback: vi.fn(),
            status: vi.fn(),
        });
        const audition = {
            state: { objectId: null, status: 'idle', playheadFrame: 0 },
            autoplay: false,
            unlock: vi.fn(),
            stop: vi.fn(async () => undefined),
            playPrepared: vi.fn(async () => undefined),
            seekPrepared: vi.fn(),
        } as unknown as AuditionWorkflow;
        const controller = new LowerZoneController({
            transport,
            editors,
            audition,
            mappings: [],
            mappingAudio: { play: vi.fn(), release: vi.fn() } as unknown as MappingAudition,
            sessionId: () => 1,
            onStatus,
        });
        await controller.connect(pair.host);

        editors.visible = true;
        controller.detach();
        expect(openCall).toBe(1);
        controller.publishIfChanged();
        expect(pair.publish).not.toHaveBeenCalled();

        // Reattach before open resolves: stale resolution must not publish.
        controller.reattach();
        resolveOpen();
        await Promise.resolve();
        await Promise.resolve();
        expect(pair.publish).not.toHaveBeenCalled();
        expect(controller.detached).toBe(false);

        // Failed open rolls back detached state and clears editors.visible.
        editors.visible = true;
        controller.detach();
        rejectOpen(new Error('window creation failed'));
        await waitFor(() => expect(controller.detached).toBe(false));
        expect(editors.visible).toBe(false);
        expect(onStatus).toHaveBeenCalledWith(expect.stringContaining('Window creation failed'));

        controller.dispose();
    });

    it('forwards detached Program Sample Select auditionPlayTarget commands and syncs playability snapshot', async () => {
        const pair = createPairedAdapters();
        const playAssignmentTarget = vi.fn(async () => undefined);
        const transport = {
            audioIdentity: () => ({ imageId: 'img-1', documentId: 'doc-1', revision: 1 }),
        } as unknown as ImageTransport;
        const editors = {
            visible: false,
            locked: false,
            documents: [],
            comparison: { count: 0, status: '', entries: [] },
            find: () => undefined,
            load: vi.fn(async () => null),
        } as unknown as ObjectEditorWorkflow;
        const audition = {
            state: { objectId: null, status: 'idle', playheadFrame: 0 },
            autoplay: true,
            playingProgramId: '',
            playingSampleBankId: '',
            auditionableSampleObjectIds: new Set(['s-1']),
            auditionableSampleBankObjectIds: new Set(['b-1']),
            unlock: vi.fn(),
            stop: vi.fn(async () => undefined),
            playPrepared: vi.fn(async () => undefined),
            seekPrepared: vi.fn(),
            playAssignmentTarget,
        } as unknown as AuditionWorkflow;
        const controller = new LowerZoneController({
            transport,
            editors,
            audition,
            mappings: [],
            mappingAudio: { play: vi.fn(), release: vi.fn() } as unknown as MappingAudition,
            sessionId: () => 1,
        });
        controller.setWorkspaceMeta({
            mode: 'device',
            documentFormatId: 'yamaha.a-series',
            workspaceView: 'programs',
            imageName: 'test.hds',
            volumeName: 'Vol',
            liveUsbAccess: null,
            selection: {
                kind: 'program',
                program: { objectId: 'p-1', name: 'Pgm 1' },
                assignments: [],
                sampleSelect: {
                    assigned: [],
                    all: [
                        { id: 's-1', targetObjectId: 's-1', targetType: 'SBNK', targetName: 'S1' },
                        { id: 'b-1', targetObjectId: 'b-1', targetType: 'SBAC', targetName: 'B1' },
                    ],
                },
            } as unknown as LowerZoneStateMessage['selection'],
        });
        await controller.connect(pair.host);
        controller.detach();
        const client = new LowerZoneClient(pair.windowAdapter);
        await client.connect();
        await waitFor(() => expect(client.connected).toBe(true));

        const audioServices = client.createAudioServices();
        expect(audioServices.audition.auditionableSampleObjectIds?.has('s-1')).toBe(true);
        expect(audioServices.audition.auditionableSampleBankObjectIds?.has('b-1')).toBe(true);

        await audioServices.audition.playAssignmentTarget?.('b-1', 'SBAC');
        await waitFor(() => expect(playAssignmentTarget).toHaveBeenCalledWith('b-1', 'SBAC'));

        client.dispose();
        controller.dispose();
    });
});
