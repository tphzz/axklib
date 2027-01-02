<script lang="ts">
    import { onMount, untrack } from 'svelte';
    import WaveDiskDialog from '../features/conversion/WaveDiskDialog.svelte';
    import { WaveDiskWorkflow } from '../features/conversion/waveDiskWorkflow.svelte';
    import { isDiskSetProfile } from '../features/conversion/waveDiskHelpers';
    import { serverDirectoryLocation, serverFileLocation } from '../lib/storageLocations';
    import { waveFixtureTransport, waveSource, waveProfile, waveSetProfile, waveRows } from './waveDiskFixture';

    let {
        mode: propMode,
        delivery: propDelivery,
    }: {
        mode?: 'single' | 'auto-switch-blocked' | 'auto-switch-blocked-long' | 'disk-set-ready';
        delivery?: 'server' | 'download';
    } = $props();

    const params = typeof window !== 'undefined' ? new URLSearchParams(window.location.search) : null;
    const mode = untrack(() => propMode) ?? (params?.get('mode') as typeof propMode) ?? 'single';
    const initialDelivery = untrack(() => propDelivery) ?? (params?.get('delivery') as typeof propDelivery) ?? 'server';

    const autoSwitchRows = [
        { id: 'eg-054', name: 'EG Hollow 054', type: 'SMPL', volumeName: 'foo' },
        { id: 'eg-094', name: 'EG-S Clean 094', type: 'SMPL', volumeName: 'foo' },
        {
            id: 'pad-rel',
            name: mode === 'auto-switch-blocked-long' ? 'Pad Release Long' : 'Pad Release 01',
            type: 'SMPL',
            volumeName: 'foo',
        },
        { id: 'eg-058', name: 'EG Hollow 058', type: 'SMPL', volumeName: 'foo' },
    ];
    const diskSetRows = [
        { id: 'd1-a', name: 'EG Hollow 054', type: 'SMPL', volumeName: 'foo' },
        { id: 'd1-b', name: 'EG Hollow 058', type: 'SMPL', volumeName: 'foo' },
        { id: 'd2-a', name: 'EG-S Clean 094', type: 'SMPL', volumeName: 'foo' },
        { id: 'd2-b', name: 'EG-S Clean 088', type: 'SMPL', volumeName: 'foo' },
        { id: 'd3-a', name: 'EG Hollow 088', type: 'SMPL', volumeName: 'foo' },
    ];
    const isBlockedMode = mode === 'auto-switch-blocked' || mode === 'auto-switch-blocked-long';
    const rows = isBlockedMode ? autoSwitchRows : mode === 'disk-set-ready' ? diskSetRows : waveRows;
    const summaries: Record<string, string> = {
        'wave-0': '44.1 kHz · 118 KiB',
        'wave-1': '44.1 kHz · 96 KiB',
        'wave-2': '44.1 kHz · 84 KiB',
        'eg-054': '25.0 kHz · 62 KiB',
        'eg-094': '32.8 kHz · 112 KiB',
        'pad-rel': '44.1 kHz · 148 KiB',
        'eg-058': '25.0 kHz · 54 KiB',
        'd1-a': '25.0 kHz · 62 KiB',
        'd1-b': '25.0 kHz · 54 KiB',
        'd2-a': '32.8 kHz · 112 KiB',
        'd2-b': '32.8 kHz · 126 KiB',
        'd3-a': '25.0 kHz · 88 KiB',
    };
    const transport = waveFixtureTransport(
        isBlockedMode
            ? {
                  rows,
                  blockedIds: ['pad-rel'],
                  clustersById: { 'eg-054': 420, 'eg-094': 480, 'eg-058': 460 },
              }
            : mode === 'disk-set-ready'
              ? {
                    rows,
                    clustersById: { 'd1-a': 350, 'd1-b': 344, 'd2-a': 360, 'd2-b': 328, 'd3-a': 438 },
                    extraDetailsById: {
                        'd2-a': [
                            { label: 'Trimmed post-loop frames', value: '4' },
                            { label: 'Loop unroll', value: '2x repeat' },
                        ],
                    },
                }
              : { rows },
    );
    const outputFile = serverFileLocation({ rootId: 'exports', relativePath: 'Studio.img' }, 'exports/Studio.img');
    const outputDir = serverDirectoryLocation(
        { rootId: 'exports', relativePath: 'EG-Clean-TX16W' },
        'exports/EG-Clean-TX16W',
    );
    let downloaded = $state('');
    const workflow = new WaveDiskWorkflow(
        transport,
        async (_, name) => {
            downloaded = name;
            return { saved: true, destinationLabel: name };
        },
        () => {},
    );
    onMount(() => {
        const initialIds = mode === 'single' ? ['wave-0'] : rows.map((row) => row.id);
        const scopeLabel = mode === 'single' ? 'Partition 1 / Studio' : 'Partition 1 / foo';
        const locationPrefix = mode === 'single' ? 'Partition 1 / Studio' : 'PARTITION 1 / foo';
        void workflow
            .open(waveSource, 'Keys.hds', 'yamaha.a-series', [waveProfile, waveSetProfile], initialIds, {
                kind: 'volume',
                label: scopeLabel,
                locations: async () => new Map(rows.map((row) => [row.id, `${locationPrefix} / ${row.name}`])),
                meta: async () =>
                    new Map(
                        rows.map((row) => [
                            row.id,
                            { location: `${locationPrefix} / ${row.name}`, summary: summaries[row.id] },
                        ]),
                    ),
            })
            .then(() => {
                if (mode === 'single') {
                    workflow.change({
                        delivery:
                            initialDelivery === 'download'
                                ? { kind: 'download', filename: 'Waves.img' }
                                : { kind: 'server', file: outputFile },
                    });
                } else if (mode === 'disk-set-ready') {
                    workflow.change({
                        delivery:
                            initialDelivery === 'download'
                                ? { kind: 'download', folderName: 'TX16W Waves' }
                                : { kind: 'server', directory: outputDir },
                    });
                }
            });
        return () => workflow.close();
    });
    function browse() {
        if (isDiskSetProfile(workflow.request?.profile)) {
            workflow.change({ delivery: { kind: 'server', directory: outputDir } });
            return;
        }
        workflow.change({ delivery: { kind: 'server', file: outputFile } });
    }
</script>

{#if workflow.request}<WaveDiskDialog {workflow} request={workflow.request} {browse} />{/if}
{#if downloaded}<output>{downloaded}</output>{/if}
