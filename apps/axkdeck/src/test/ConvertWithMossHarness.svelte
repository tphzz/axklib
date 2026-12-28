<script lang="ts">
    import { untrack } from 'svelte';
    import { ASeriesPreferences } from '../lib/aSeriesPreferences.svelte';
    import { groupConvertWithMossFormats, type ConvertWithMossSettings } from '../lib/convertWithMoss';
    import { serverFileLocation } from '../lib/storageLocations';
    import type { ImageSessionPackageImportPlan, ImageTransport, PackageInspection } from '../lib/transport';
    import type { DiskTreeItem } from '../lib/types';
    import type { BatchPackageItem } from '../features/import/packageBatchTypes';
    import { ImportCompletion } from '../features/import/importCompletion.svelte';
    import { JobController } from '../features/jobs/actions';
    import ConvertWithMossImportSourceDialog from '../lib/components/ConvertWithMossImportSourceDialog.svelte';
    import ConvertWithMossProgressDialog from '../lib/components/ConvertWithMossProgressDialog.svelte';
    import ImageTreeContextMenu from '../lib/components/ImageTreeContextMenu.svelte';
    import PackageBatchImportDialog from '../lib/components/PackageBatchImportDialog.svelte';
    import SettingsDialog from '../lib/components/SettingsDialog.svelte';

    type HarnessMode =
        | 'settings-available'
        | 'settings-custom'
        | 'settings-remote'
        | 'cascaded-menu'
        | 'source-prompt'
        | 'progress-running'
        | 'progress-error'
        | 'batch-handoff';

    const params = typeof window !== 'undefined' ? new URLSearchParams(window.location.search) : null;
    const mode = untrack(() => (params?.get('mode') as HarnessMode | null) ?? 'settings-available');

    const preferences = new ASeriesPreferences({
        load: async () => 'A4000_A5000',
        save: async () => undefined,
    });

    const sampleFormats = [
        { id: 'mpc', label: 'Akai MPC (.xpm)', group: 'Akai' },
        { id: 's1000', label: 'Akai S1000 / S3000', group: 'Akai' },
        { id: 'nki', label: 'Native Instruments Kontakt (.nki)', group: 'Native Instruments' },
        { id: 'sf2', label: 'SoundFont 2 (.sf2)', group: 'Software & Open' },
        { id: 'sfz', label: 'SFZ (.sfz)', group: 'Software & Open' },
        { id: 'future-x', label: 'Future Format', group: 'Other' },
    ];
    const formatGroups = groupConvertWithMossFormats(sampleFormats);

    function makeSettings(overrides: Partial<ConvertWithMossSettings> = {}): ConvertWithMossSettings {
        return {
            mode: 'AUTO',
            detectionSource: 'AUTO',
            status: 'AVAILABLE',
            statusMessage: '',
            configurationEditable: true,
            cliOverrideActive: false,
            stagingOverriddenByCli: false,
            configuredExecutablePath: null,
            resolvedExecutablePath: '/opt/convertwithmoss/bin/ConvertWithMoss',
            configuredStagingDirectory: null,
            effectiveStagingDirectory: '/var/tmp/axklib/convertwithmoss-staging',
            version: '22.2.0',
            supportsImport: true,
            supportsExport: true,
            importSourceFormats: sampleFormats,
            exportDestinationFormats: sampleFormats,
            configurationIssue: null,
            revision: 1,
            ...overrides,
        };
    }

    const settingsForMode: ConvertWithMossSettings =
        mode === 'settings-custom'
            ? makeSettings({
                  mode: 'CUSTOM',
                  status: 'UNAVAILABLE',
                  resolvedExecutablePath: null,
                  configuredExecutablePath: '/opt/custom/ConvertWithMoss',
                  configuredStagingDirectory: '/var/tmp/axklib-custom/cwm-staging',
                  effectiveStagingDirectory: '/var/tmp/axklib-custom/cwm-staging',
                  version: null,
                  supportsImport: false,
                  supportsExport: false,
                  importSourceFormats: [],
                  exportDestinationFormats: [],
              })
            : mode === 'settings-remote'
              ? makeSettings({
                    configurationEditable: false,
                    configuredExecutablePath: null,
                    resolvedExecutablePath: null,
                    configuredStagingDirectory: null,
                    effectiveStagingDirectory: null,
                })
              : makeSettings();

    const transport = {
        connectionMode: mode === 'settings-remote' ? 'remote' : 'local',
        convertWithMossSettings: async () => settingsForMode,
        refreshConvertWithMossSettings: async () => settingsForMode,
        updateConvertWithMossSettings: async () => settingsForMode,
    } as unknown as ImageTransport;

    const partitionItem: DiskTreeItem = {
        id: 'partition-0',
        name: 'Partition 1',
        kind: 'partition',
        childCount: 2,
        partitionIndex: 0,
    };

    function makeInspection(packageId: string, volumeName: string, bytes: number): PackageInspection {
        return {
            schemaVersion: '1.0',
            packageId,
            packageKind: 'VOLUME',
            requiredExtension: '.axkvol',
            sourceMediaKind: 'SFS',
            valid: true,
            payloadsVerified: true,
            totalPayloadBytes: bytes,
            roots: [{ kind: 'VOLUME', displayName: volumeName, nodeIds: [] }],
            objects: [],
            relationships: [],
            relationshipCount: 0,
            issues: [],
        };
    }

    const stagedItems: BatchPackageItem[] = [
        {
            id: 'cwm-0',
            selected: true,
            source: serverFileLocation({ rootId: 'ws', relativePath: 'GrandPiano.axkvol' }, 'GrandPiano.axkvol'),
            sourceName: 'GrandPiano.axkvol',
            inspection: makeInspection('cwm-pkg-0', 'Grand Piano', 1245184),
            upload: null,
            localPath: null,
        },
        {
            id: 'cwm-1',
            selected: true,
            source: serverFileLocation({ rootId: 'ws', relativePath: 'WarmPad.axkvol' }, 'WarmPad.axkvol'),
            sourceName: 'WarmPad.axkvol',
            inspection: makeInspection('cwm-pkg-1', 'Warm Pad', 642048),
            upload: null,
            localPath: null,
        },
    ];

    const stagedPlan: ImageSessionPackageImportPlan = {
        schemaVersion: '1.0',
        imageId: 'image-1',
        documentId: 'document-a-series-source-1',
        sourceMemberId: 'source-1',
        revision: 1,
        planToken: 'plan-cwm-1',
        capacity: { target: 'A3000', reports: [], allowed: true },
        expiresInSeconds: 600,
        planId: 'plan-cwm-1-id',
        targetKind: 'SFS',
        targetSnapshotId: 'snapshot-1',
        packages: [
            {
                packageIndex: 0,
                packageId: 'cwm-pkg-0',
                sourceVolumeName: 'Grand Piano',
                destinationVolumeName: 'Grand Piano',
                objectCount: 14,
                payloadBytes: 1245184,
                objectCounts: { programs: 1, sampleBanks: 1, samples: 6, waveData: 6, sequences: 0 },
            },
            {
                packageIndex: 1,
                packageId: 'cwm-pkg-1',
                sourceVolumeName: 'Warm Pad',
                destinationVolumeName: 'Warm Pad',
                objectCount: 8,
                payloadBytes: 642048,
                objectCounts: { programs: 1, sampleBanks: 1, samples: 3, waveData: 3, sequences: 0 },
            },
        ],
        valid: true,
        warnings: [],
        conflicts: [],
        actions: [],
        opaqueSequences: [],
        programAssignmentAdjustments: [],
        programSlotPlacements: [],
        allocation: [],
        sfsIndexCapacity: [],
    };

    const batchCompletion = new ImportCompletion(
        { waitForJob: async () => ({ jobId: 1, kind: 'import', status: 'completed' }) } as never,
        new JobController({
            waitForJob: async () => ({ jobId: 1, kind: 'import', status: 'completed' }),
            cancelJob: async () => undefined,
        } as never),
    );
    batchCompletion.capacity.target = 'A3000';

    let sampleOutput = $state<'STEREO' | 'EFFECT1'>('STEREO');
    let libraryName = $state('');
</script>

<main class="fixture-stage">
    {#if mode === 'settings-available' || mode === 'settings-custom' || mode === 'settings-remote'}
        <SettingsDialog
            isDesktop={true}
            {preferences}
            {transport}
            initialTab="external-tools"
            loadServerSettings={async () => ({
                mode: mode === 'settings-remote' ? 'remote' : 'local',
                baseUrl: mode === 'settings-remote' ? 'https://sampler.local:8443' : null,
                tokenConfigured: mode === 'settings-remote',
                secureStorageError: null,
            })}
            onclose={() => undefined}
        />
    {:else if mode === 'cascaded-menu'}
        <ImageTreeContextMenu
            item={partitionItem}
            left={40}
            top={40}
            volumeActionsEnabled={true}
            partitionActionsEnabled={true}
            packageImportEnabled={true}
            packageExportEnabled={true}
            volumePackageExportEnabled={true}
            volumeFloppyExportEnabled={true}
            audioExportEnabled={true}
            mediaConversionEnabled={true}
            allocationInspectionEnabled={true}
            convertWithMossImportGroups={formatGroups}
            convertWithMossExportGroups={formatGroups}
            onconvertwithmossimport={() => undefined}
            onconvertwithmossexport={() => undefined}
            onaction={() => undefined}
            onclose={() => undefined}
        />
    {:else if mode === 'source-prompt'}
        <ConvertWithMossImportSourceDialog
            format={{ id: 'sf2', label: 'SoundFont 2 (.sf2)', group: 'Software & Open' }}
            targetLabel="HD00_512_studio.hds · Partition 1"
            sourceLabel="GrandPiano.sf2"
            sourceIsDirectory={false}
            {sampleOutput}
            {libraryName}
            error=""
            onchoosefiles={() => undefined}
            onchoosefolder={() => undefined}
            onsampleoutput={(value) => (sampleOutput = value)}
            onlibraryname={(value) => (libraryName = value)}
            onconfirm={() => undefined}
            oncancel={() => undefined}
        />
    {:else if mode === 'progress-running'}
        <ConvertWithMossProgressDialog
            mode="import"
            title="Importing SoundFont 2 via ConvertWithMoss"
            phase="running"
            percent={62}
            phaseLabel="Converting with ConvertWithMoss"
            detailLabel="Converting zone 14/22: GrandPiano_C3.wav"
            retainedSummary="Source: GrandPiano.sf2 · Output: Stereo Out"
            cancelling={false}
            error=""
            oncancel={() => undefined}
            onretry={() => undefined}
        />
    {:else if mode === 'progress-error'}
        <ConvertWithMossProgressDialog
            mode="import"
            title="Import SoundFont 2 via ConvertWithMoss"
            phase="error"
            percent={62}
            phaseLabel=""
            detailLabel=""
            retainedSummary="Source: GrandPiano.sf2 · Output: Stereo Out"
            cancelling={false}
            error="ConvertWithMoss exited with code 1: Unsupported 24-bit compressed preset chunk."
            oncancel={() => undefined}
            onretry={() => undefined}
        />
    {:else if mode === 'batch-handoff'}
        <PackageBatchImportDialog
            completion={batchCompletion}
            onrecover={() => undefined}
            desktop={true}
            canChangeSources={false}
            stagedConvertWithMossOrigin={{
                stagedImportId: 'staged-1',
                sourceFormatLabel: 'SoundFont 2 (.sf2)',
                warnings: ['Rounded 1 sample loop boundary to A-Series frame alignment'],
            }}
            items={stagedItems}
            plan={stagedPlan}
            partitionOptions={[{ partitionIndex: 0, name: 'Partition 1' }]}
            volumeOptions={[
                { partitionIndex: 0, name: 'Partition 1', volumeName: 'Existing', label: 'Partition 1 / Existing' },
            ]}
            separateVolumesAvailable={true}
            destinationStrategy="separate"
            destinationMode="create"
            destinationPartitionIndex={0}
            destinationVolumeName=""
            volumeNames={{ 'cwm-0': 'Grand Piano', 'cwm-1': 'Warm Pad' }}
            renames={{}}
            programSlots={{}}
            opaqueSequenceActions={{}}
            hasUnvalidatedChanges={false}
            status="ready"
            completedFiles={2}
            totalFiles={2}
            progress={1}
            error=""
            onchooseworkspace={() => undefined}
            onchooselocal={() => undefined}
            ondestinationstrategy={() => undefined}
            ondestinationmode={() => undefined}
            ondestinationpartition={() => undefined}
            ondestinationvolume={() => undefined}
            ondestinationname={() => undefined}
            onrenamevolume={() => undefined}
            onrename={() => undefined}
            onprogramslot={() => undefined}
            onprogramstart={() => undefined}
            ontoggleselected={() => undefined}
            ontoggleall={() => undefined}
            onopaquesequenceaction={() => undefined}
            onreplan={async () => undefined}
            onconfirm={() => undefined}
            oncancel={() => undefined}
        />
    {/if}
</main>

<style>
    .fixture-stage {
        min-height: 100vh;
        background: var(--color-bg);
    }
</style>
