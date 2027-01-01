<script lang="ts">
    import { onDestroy } from 'svelte';
    import { AuditionController, type AuditionState } from '../lib/audio/auditionController';
    import { fixtureFrames, fixtureRate, fixtureWave, fixtureBins } from './sampleEditorAudio';
    import DeviceEditorHost from '../features/object-editor/DeviceEditorHost.svelte';
    import ObjectEditor from '../lib/components/ObjectEditor.svelte';
    import EditorBoundary from '../features/object-editor/EditorBoundary.svelte';
    import WorkspaceShell from '../features/workspace/WorkspaceShell.svelte';
    import SampleEditorCollection from './SampleEditorCollection.svelte';
    import LowerZoneDetachMetaBridge from './LowerZoneDetachMetaBridge.svelte';
    import { createBrowserLowerZoneHostAdapter } from '../features/lower-zone/desktop';
    import type { ImageSessionWorkflow } from '../features/image-session/workflow.svelte';
    import type { AuditionWorkflow } from '../features/audition/workflow.svelte';
    import type { WorkspaceMode } from '../features/workspace/contracts';
    import { sampleFields } from '../features/devices/a-series/sample/fields';
    import { sampleConversionFixture, sampleFormatFixture } from './sampleFormatFixture';
    import type { ObjectDetail, ImageTransport, PreviewEnvelope } from '../lib/transport';
    import type { ObjectParameterEdit } from '../lib/objectEditing';
    import type { InspectorSelection } from '../lib/types';
    import { SelectionReadScheduler } from '../lib/audio/selectionReadScheduler';

    const params = new URLSearchParams(window.location.search);
    const channelName = params.get('channel') || 'axkdeck-lower-zone-fixture';
    const openUrl = `${window.location.origin}/?view=lower-zone&channel=${encodeURIComponent(channelName)}`;

    let mode = $state<WorkspaceMode>('device');
    let selected = $state<string | null>(params.has('empty') ? null : 'Sample A');
    let lowerOpen = $state(true);
    let writes = $state(0);
    const names = ['Sample A', 'Sample B'];
    const copies = new Map<string, Record<string, unknown>>();
    const parameters: Record<string, unknown> = {};
    for (const field of sampleFields) {
        if (field.key.startsWith('playback.')) continue;
        const keys = field.key.split('.');
        let target = parameters;
        for (const key of keys.slice(0, -1)) target = (target[key] ??= {}) as Record<string, unknown>;
        target[keys.at(-1)!] = field.boolean ? false : (field.options?.[0]?.value ?? Math.max(0, field.min));
    }
    Object.assign(parameters, {
        level: 100,
        pan: 0,
        root_key: 60,
        key_low: 0,
        key_high: 127,
        loop_start_frame: 20401,
        loop_length_frames: 42195,
        loop_tempo_hundredths: 12600,
        level_scaling_break1: 0,
        level_scaling_break2: 127,
        level_scaling_level1: 100,
        level_scaling_level2: 127,
        filter_scaling_break1: 24,
        filter_scaling_break2: 96,
        loop_mode: 1,
        velocity_low: 0,
        velocity_high: 127,
    });

    const wavBytes = 44 + fixtureFrames * 2;
    const audioIdentity = () => ({ imageId: 'image-detach-fixture', documentId: 'document-1', revision: writes + 1 });

    function patchParameters(target: Record<string, unknown>, patch: Record<string, unknown>) {
        for (const [key, value] of Object.entries(patch)) {
            if (value && typeof value === 'object') {
                const group = (target[key] ??= {}) as Record<string, unknown>;
                patchParameters(group, value as Record<string, unknown>);
            } else target[key] = value;
        }
    }

    function detail(name: string): ObjectDetail {
        const format = sampleFormatFixture('A4000_A5000_224');
        const currentParameters = structuredClone(
            copies.get(name) ?? { ...parameters, ...(name === 'Sample B' ? { level: 75, root_key: 64 } : {}) },
        );
        return {
            formatId: 'yamaha.a-series',
            profile: 'a-series',
            image: { revision: writes + 1 },
            object: { id: name, key: name, name, type: 'SBNK' },
            relationships: [],
            formatConversion: sampleConversionFixture(format.sampleFormat.format, { volumeName: 'Factory Vol 1' }),
            editing: {
                profile: 'a-series/sample',
                editable: true,
                reason: '',
                payloadSha256: 'a'.repeat(64),
                parameters: currentParameters,
                eqCoefficients: [-15904, 7738, 8192, 15904, -7738],
                blockedParameters: [],
                blockedParameterReasons: {},
                ...format,
                unavailableParameters: {},
                partitionIndex: 0,
                volumeName: 'Factory Vol 1',
                playbackWindow: { start_frame: 0, length_frames: fixtureFrames },
                canEditPlayback: true,
                maximumFrames: fixtureFrames,
                sources: [],
            },
        } as unknown as ObjectDetail;
    }

    const preview = (objectId: string, count = 256): PreviewEnvelope =>
        ({
            ...audioIdentity(),
            warnings: [],
            objectId,
            lanes: [
                {
                    role: 'MONO',
                    sourceObjectId: `${objectId}-MONO`,
                    sampleRate: fixtureRate,
                    sampleWidthBytes: 2,
                    nativeBitDepth: 16,
                    sampleRateApproximate: false,
                    storedFrameCount: fixtureFrames,
                    playbackStartFrame: 0,
                    playbackLengthFrames: fixtureFrames,
                    loopStartFrame: 20401,
                    loopLengthFrames: 42195,
                    bins: fixtureBins(count),
                },
            ],
        }) as unknown as PreviewEnvelope;

    const transport = {
        storageMode: 'server',
        audioIdentity,
        objectDetail: async (_sessionId: number, objectId: string) => detail(objectId),
        preview: async (_sessionId: number, objectId: string, count: number) => preview(objectId, count),
        startObjectParameterEdit: async (_sessionId: number, edit: ObjectParameterEdit) => {
            writes += 1;
            for (const operation of edit.operations) {
                const targetName =
                    'sample_name' in operation && typeof operation.sample_name === 'string'
                        ? operation.sample_name
                        : (selected ?? 'Sample A');
                const current = structuredClone(
                    copies.get(targetName) ?? {
                        ...parameters,
                        ...(targetName === 'Sample B' ? { level: 75, root_key: 64 } : {}),
                    },
                );
                patchParameters(current, operation.parameters as Record<string, unknown>);
                copies.set(targetName, current);
            }
            return { jobId: `job-write-${writes}`, revision: writes + 1 };
        },
        waitForJob: async (jobId: string) => ({
            jobId,
            state: 'COMPLETED',
            result: { revision: writes + 1 },
        }),
        prepareAuditionBundle: async () => ({
            ...audioIdentity(),
            warnings: [],
            auditionId: 'fixture-audition',
            contentSizeBytes: wavBytes,
            clips: [
                {
                    objectId: selected ?? 'Sample A',
                    direction: 'FORWARD',
                    looping: true,
                    loopStartFrame: 20401,
                    loopLengthFrames: 42195,
                    lanes: [
                        {
                            sampleRate: fixtureRate,
                            frameCount: fixtureFrames,
                            contentOffsetBytes: 0,
                            wavSizeBytes: wavBytes,
                        },
                    ],
                },
            ],
        }),
        readAuditionContent: async () => fixtureWave(),
        deleteAudition: async () => undefined,
    } as unknown as ImageTransport;

    const imageSession = {
        sessionId: 1,
        get revision() {
            return writes + 1;
        },
        confirmEditorLeave: async () => true,
        refresh: async () => undefined,
        currentSourcePreference: () => undefined,
        setStatus: () => undefined,
    } as unknown as ImageSessionWorkflow;

    let audioState = $state<AuditionState>({ objectId: null, status: 'idle', playheadFrame: 0 });
    let autoplay = $state(false);
    const controller = new AuditionController(transport, (state) => (audioState = state));
    const lowerZoneAdapter = createBrowserLowerZoneHostAdapter(channelName, openUrl, async () => fixtureWave());
    onDestroy(() => {
        controller.dispose();
        lowerZoneAdapter.dispose();
    });

    const audition = {
        selectionReads: new SelectionReadScheduler(
            () => {},
            () => {},
        ),
        get state() {
            return audioState;
        },
        get autoplay() {
            return autoplay;
        },
        set autoplay(value: boolean) {
            autoplay = value;
        },
        unlock: () => undefined,
        playPrepared: controller.play.bind(controller),
        seekPrepared: controller.seek.bind(controller),
        stop: async () => controller.stop(),
        refreshEditorWorkspace: async (refresh: () => Promise<void>) => refresh(),
    } as unknown as AuditionWorkflow;

    const selection = $derived(
        selected
            ? ({
                  kind: 'sample',
                  item: { objectId: selected, name: selected },
                  preview: { preview: preview(selected) },
              } as unknown as InspectorSelection)
            : null,
    );

    const workspaceMeta = $derived({
        mode,
        documentFormatId: 'yamaha.a-series',
        workspaceView: 'samples' as const,
        imageName: 'HD50_partition-test.hds',
        volumeName: 'Factory Vol 1',
        liveUsbAccess: null,
        selection,
    });
</script>

{#snippet empty()}{/snippet}
{#snippet deviceContent()}
    <SampleEditorCollection
        selected={selected ?? ''}
        stereo={false}
        {names}
        storedFormats={{}}
        revision={writes + 1}
        onselect={(id) => {
            selected = id;
            lowerOpen = true;
        }}
    />
{/snippet}
{#snippet filesContent()}
    <div class="files-placeholder" role="region" aria-label="Files view">Filesystem browser</div>
{/snippet}
{#snippet fallbackEditor()}
    <ObjectEditor {selection} assignmentQuery="" onassignmentquerychange={() => {}} onassignmentselect={() => {}} />
{/snippet}
{#snippet editor()}
    <DeviceEditorHost sessionId={1} {selection} fallback={fallbackEditor} />
{/snippet}

<EditorBoundary {transport} {imageSession} {audition} {selection} {lowerZoneAdapter}>
    <LowerZoneDetachMetaBridge meta={workspaceMeta} />
    <div class="workspace-fixture">
        <WorkspaceShell
            {mode}
            bind:lowerOpen
            imageName="HD50_partition-test.hds"
            imageActions={empty}
            onmodechange={(next) => (mode = next)}
            presentation={{
                navigation: empty,
                content: mode === 'device' ? deviceContent : filesContent,
                lower: mode === 'device' ? editor : undefined,
                lowerPreferredHeight: 360,
            }}
        />
    </div>
    <output class="sr-only" aria-label="Write count">{writes}</output>
</EditorBoundary>

<style>
    :global(html),
    :global(body),
    :global(#app) {
        height: 100%;
        margin: 0;
    }
    .workspace-fixture {
        height: 100%;
    }
    .workspace-fixture :global(.app-shell) {
        height: 100%;
        min-height: 0;
    }
    .files-placeholder {
        padding: 16px;
        color: var(--color-text-muted);
        font-size: 12px;
    }
    .sr-only {
        position: absolute;
        width: 1px;
        height: 1px;
        overflow: hidden;
        clip: rect(0, 0, 0, 0);
    }
</style>
