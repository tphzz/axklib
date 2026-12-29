<script lang="ts">
    import { untrack } from 'svelte';
    import { ASeriesPreferences } from '../lib/aSeriesPreferences.svelte';
    import {
        groupConvertWithMossFormats,
        type ConvertWithMossSettings,
        type StagedConvertWithMossItem,
    } from '../lib/convertWithMoss';
    import type { JobOutputLine } from '../lib/jobOutput';
    import { stagedConvertWithMossPackageLocation } from '../lib/storageLocations';
    import type { ImageSessionPackageImportPlan, ImageTransport } from '../lib/transport';
    import type { DiskTreeItem } from '../lib/types';
    import {
        buildStagedConvertWithMossItems,
        packageSummaryFromStagedItem,
    } from '../features/import/packageBatchSources';
    import type {
        BatchPackageItem,
        ConvertWithMossReviewGranularity,
        PackageBatchErrorStage,
    } from '../features/import/packageBatchTypes';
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
        | 'batch-handoff'
        | 'batch-handoff-programs'
        | 'batch-handoff-unselected'
        | 'batch-error-review'
        | 'batch-error-apply'
        | 'batch-error-unconfirmed'
        | 'batch-error-refresh-failed'
        | 'batch-error-choosing'
        | 'batch-error-conflicts'
        | 'batch-error-programs-combined';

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

    const runningConsoleLines: JobOutputLine[] = [
        {
            lineNumber: 1,
            stream: 'STDOUT',
            text: '[axklib] Running ConvertWithMoss (-s akai -d aseries -l Orchestral-Library)',
        },
        { lineNumber: 2, stream: 'STDOUT', text: 'Analyzing: Orchestral-Library.iso' },
        { lineNumber: 3, stream: 'STDOUT', text: 'Collecting: Partition A / VOL 01 STRINGS (38 programs)' },
        { lineNumber: 4, stream: 'STDOUT', text: 'Writing program: 001 STR Ensemble' },
        { lineNumber: 5, stream: 'STDOUT', text: 'Writing program: 002 STR Chamber' },
        { lineNumber: 6, stream: 'STDERR', text: 'Skipped empty zone in program 003 Plucked Strings' },
        { lineNumber: 7, stream: 'STDOUT', text: 'Writing program: 004 Solo Cello' },
        { lineNumber: 8, stream: 'STDOUT', text: 'Storing deduplicated wave data (148 unique waveforms)...' },
    ];

    const errorConsoleLines: JobOutputLine[] = [
        {
            lineNumber: 1,
            stream: 'STDOUT',
            text: '[axklib] Running ConvertWithMoss (-s akai -d aseries -l Orchestral-Library)',
        },
        { lineNumber: 2, stream: 'STDOUT', text: 'Analyzing: Orchestral-Library.iso' },
        { lineNumber: 3, stream: 'STDOUT', text: 'Collecting: Partition A / VOL 01 STRINGS' },
        { lineNumber: 4, stream: 'STDERR', text: 'Warning: unexpected loop end clamped to sample length' },
        {
            lineNumber: 5,
            stream: 'STDERR',
            text: 'java.io.IOException: Unsupported or corrupt Akai sector at 0x004A8000',
        },
        { lineNumber: 6, stream: 'STDERR', text: '[axklib] ConvertWithMoss exited with code 1' },
    ];

    const stagedVolumes: StagedConvertWithMossItem[] = [
        {
            stagedItemId: 'vol-1',
            sourceImageIndex: 0,
            sourceFilename: 'Orchestral-Library.hds',
            packageKind: 'VOLUME',
            rootKind: 'VOLUME',
            displayName: 'Orchestral-Library',
            sourceVolumeName: 'Orchestral-Library',
            parentVolumeItemId: null,
            objectCount: 1808,
            objectCounts: { programs: 128, sampleBanks: 128, samples: 912, waveData: 640, sequences: 0 },
            totalPayloadBytes: 149526937,
            valid: true,
            issues: [],
        },
        {
            stagedItemId: 'vol-2',
            sourceImageIndex: 0,
            sourceFilename: 'Orchestral-Library.hds',
            packageKind: 'VOLUME',
            rootKind: 'VOLUME',
            displayName: 'Orchestral-Library 2',
            sourceVolumeName: 'Orchestral-Library 2',
            parentVolumeItemId: null,
            objectCount: 1752,
            objectCounts: { programs: 128, sampleBanks: 128, samples: 884, waveData: 612, sequences: 0 },
            totalPayloadBytes: 176265625,
            valid: true,
            issues: [],
        },
        {
            stagedItemId: 'vol-3',
            sourceImageIndex: 0,
            sourceFilename: 'Orchestral-Library.hds',
            packageKind: 'VOLUME',
            rootKind: 'VOLUME',
            displayName: 'Orchestral-Library 3',
            sourceVolumeName: 'Orchestral-Library 3',
            parentVolumeItemId: null,
            objectCount: 616,
            objectCounts: { programs: 44, sampleBanks: 44, samples: 310, waveData: 218, sequences: 0 },
            totalPayloadBytes: 64382566,
            valid: true,
            issues: [],
        },
    ];

    const stagedProgramTemplates = [
        { name: '001 STR Ensemble', vol: 'Orchestral-Library', volId: 'vol-1', samples: 12, waves: 12, bytes: 5033164 },
        { name: '002 STR Chamber', vol: 'Orchestral-Library', volId: 'vol-1', samples: 14, waves: 14, bytes: 5452595 },
        { name: '009 STR Pad', vol: 'Orchestral-Library 2', volId: 'vol-2', samples: 10, waves: 10, bytes: 4299161 },
        {
            name: '010 STR Marcato',
            vol: 'Orchestral-Library 2',
            volId: 'vol-2',
            samples: 11,
            waves: 11,
            bytes: 4508876,
        },
        {
            name: '014 STR Pizzicato',
            vol: 'Orchestral-Library 2',
            volId: 'vol-2',
            samples: 8,
            waves: 8,
            bytes: 2726297,
        },
    ];

    const stagedPrograms: StagedConvertWithMossItem[] = Array.from({ length: 40 }, (_, index) => {
        const template = stagedProgramTemplates[index];
        if (template) {
            return {
                stagedItemId: `prog-${index + 1}`,
                sourceImageIndex: 0,
                sourceFilename: 'Orchestral-Library.hds',
                packageKind: 'PROGRAM',
                rootKind: 'PROG',
                displayName: template.name,
                sourceVolumeName: template.vol,
                parentVolumeItemId: template.volId,
                objectCount: 2 + template.samples + template.waves,
                objectCounts: {
                    programs: 1,
                    sampleBanks: 1,
                    samples: template.samples,
                    waveData: template.waves,
                    sequences: 0,
                },
                totalPayloadBytes: template.bytes,
                valid: true,
                issues: [],
            };
        }
        const volIndex = index < 16 ? 0 : index < 30 ? 1 : 2;
        const vol = stagedVolumes[volIndex]!;
        return {
            stagedItemId: `prog-${index + 1}`,
            sourceImageIndex: 0,
            sourceFilename: 'Orchestral-Library.hds',
            packageKind: 'PROGRAM',
            rootKind: 'PROG',
            displayName: `${String(20 + index).padStart(3, '0')} Brass Section ${index + 1}`,
            sourceVolumeName: vol.displayName,
            parentVolumeItemId: vol.stagedItemId,
            objectCount: 18,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 8, waveData: 8, sequences: 0 },
            totalPayloadBytes: 3145728,
            valid: true,
            issues: [],
        };
    });

    const volumeBatchItems: BatchPackageItem[] = stagedVolumes.map((vol, index) => ({
        id: `cwm-vol-${index}`,
        selected: true,
        source: stagedConvertWithMossPackageLocation('staged-1', [vol.stagedItemId], vol.displayName),
        sourceName: vol.displayName,
        summary: packageSummaryFromStagedItem(vol),
        upload: null,
        localPath: null,
    }));

    const volumePlan: ImageSessionPackageImportPlan = {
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
        packages: stagedVolumes.map((vol, packageIndex) => ({
            packageIndex,
            packageId: vol.stagedItemId,
            sourceVolumeName: vol.displayName,
            destinationVolumeName: vol.displayName,
            objectCount: vol.objectCount,
            payloadBytes: vol.totalPayloadBytes,
            objectCounts: vol.objectCounts,
        })),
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
        { waitForJob: async () => ({ jobId: 42, kind: 'import', status: 'completed' }) } as never,
        mode === 'batch-error-unconfirmed'
            ? ({
                  run: async (start: () => Promise<unknown>) => {
                      await start();
                      throw new Error('Connection dropped while waiting for job #42');
                  },
              } as never)
            : new JobController({
                  waitForJob: async () => ({ jobId: 1, kind: 'import', status: 'completed' }),
                  cancelJob: async () => undefined,
              } as never),
    );
    batchCompletion.capacity.target = 'A3000';
    if (mode === 'batch-error-unconfirmed') {
        void batchCompletion.run(
            async () => ({ jobId: 42, kind: 'import', status: 'running' }) as never,
            async () => undefined,
        );
    } else if (mode === 'batch-error-refresh-failed') {
        batchCompletion.phase = 'refresh-failed';
        batchCompletion.message = 'Import saved; refresh failed: Timed out reloading image session';
    }

    const blockedVolumePlan: ImageSessionPackageImportPlan = {
        ...volumePlan,
        valid: false,
        conflicts: [
            {
                code: 'PROGRAM_LIMIT_EXCEEDED',
                message: 'Destination volume already has 128 programs; no free program slots remain in Strings.',
                packageIndex: 0,
                rootIndex: 0,
                packageId: 'vol-1',
                nodeId: 'prog-1',
                partitionIndex: 0,
                groupName: '',
                volumeName: 'Orchestral-Library',
                rawGroup: '',
                rawVolume: '',
            },
            {
                code: 'WAVE_ALLOCATION_EXCEEDED',
                message: 'Referenced Wave Data payload exceeds maximum contiguous block allocation.',
                packageIndex: null,
                rootIndex: null,
                packageId: '',
                nodeId: '',
                partitionIndex: 0,
                groupName: '',
                volumeName: '',
                rawGroup: '',
                rawVolume: '',
            },
        ],
    };

    const isBatchMode =
        mode === 'batch-handoff' ||
        mode === 'batch-handoff-programs' ||
        mode === 'batch-handoff-unselected' ||
        mode === 'batch-error-review' ||
        mode === 'batch-error-apply' ||
        mode === 'batch-error-unconfirmed' ||
        mode === 'batch-error-refresh-failed' ||
        mode === 'batch-error-choosing' ||
        mode === 'batch-error-conflicts' ||
        mode === 'batch-error-programs-combined';

    const batchErrorText =
        mode === 'batch-error-review' || mode === 'batch-error-programs-combined'
            ? 'Package closure requires one known PROG_ASSIGNMENT_TO_SBNK relationship'
            : mode === 'batch-error-apply'
              ? 'Alteration journal storage is full — unable to stage rollback journal for Partition 1. Free at least 64 MiB in server state storage or import fewer items in one transaction.'
              : mode === 'batch-error-unconfirmed' || mode === 'batch-error-refresh-failed'
                ? batchCompletion.message
                : mode === 'batch-error-choosing'
                  ? 'Select at most 256 packages at once'
                  : '';

    const batchErrorStage: PackageBatchErrorStage | null =
        mode === 'batch-error-review' || mode === 'batch-error-programs-combined'
            ? 'review'
            : mode === 'batch-error-apply' ||
                mode === 'batch-error-unconfirmed' ||
                mode === 'batch-error-refresh-failed'
              ? 'apply'
              : mode === 'batch-error-choosing'
                ? 'choosing'
                : null;

    const batchStatus: 'choosing' | 'ready' | 'applying' =
        mode === 'batch-error-choosing'
            ? 'choosing'
            : mode === 'batch-error-unconfirmed' || mode === 'batch-error-refresh-failed'
              ? 'applying'
              : 'ready';

    let sampleOutput = $state<'STEREO' | 'EFFECT1'>('STEREO');
    let libraryName = $state('Orchestral-Library');
    let libraryNameAutoFilled = $state(true);

    let programItems = $state<BatchPackageItem[]>(
        buildStagedConvertWithMossItems(1, 'staged-1', stagedPrograms, false).map((item, idx) => ({
            ...item,
            selected: mode === 'batch-handoff-programs' || mode === 'batch-error-programs-combined' ? idx < 4 : false,
        })),
    );
    const combinedProgramPlan: ImageSessionPackageImportPlan = {
        ...blockedVolumePlan,
        packages: [
            {
                packageIndex: 0,
                packageId: 'cwm-bundle-0',
                sourceVolumeName: 'Orchestral-Library',
                destinationVolumeName: 'Strings',
                objectCount: 56,
                payloadBytes: 16384,
                objectCounts: { programs: 4, sampleBanks: 4, samples: 24, waveData: 24, sequences: 0 },
            },
        ],
    };
    const combinedProgramSelectionKey = `cwm-shared:staged-1:programs:${stagedPrograms
        .slice(0, 4)
        .map((entry) => entry.stagedItemId)
        .join(',')}`;
    let programFilterQuery = $state(mode === 'batch-handoff-programs' ? 'STR' : '');
    let activeGranularity = $state<ConvertWithMossReviewGranularity>(
        mode === 'batch-handoff' ||
            mode === 'batch-error-review' ||
            mode === 'batch-error-apply' ||
            mode === 'batch-error-unconfirmed' ||
            mode === 'batch-error-refresh-failed' ||
            mode === 'batch-error-conflicts'
            ? 'volumes'
            : 'programs',
    );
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
            format={{ id: 'akai', label: 'Akai S1000 / S3000', group: 'Akai' }}
            targetLabel="Yamaha A5000 HD · PARTITION 1 / Strings"
            sourceLabel="Orchestral-Library.iso"
            sourceIsDirectory={false}
            {sampleOutput}
            {libraryName}
            {libraryNameAutoFilled}
            error=""
            onchoosefiles={() => undefined}
            onchoosefolder={() => undefined}
            onsampleoutput={(value) => (sampleOutput = value)}
            onlibraryname={(value) => {
                libraryName = value;
                libraryNameAutoFilled = false;
            }}
            onconfirm={() => undefined}
            oncancel={() => undefined}
        />
    {:else if mode === 'progress-running'}
        <ConvertWithMossProgressDialog
            mode="import"
            title="Importing Akai S1000 / S3000 via ConvertWithMoss"
            phase="running"
            percent={18}
            phaseLabel="Converting with ConvertWithMoss"
            detailLabel="Writing program: 004 Solo Cello (Orchestral-Library.hds)"
            retainedSummary="Source: Orchestral-Library.iso · Library: Orchestral-Library · Output: Stereo Out"
            cancelling={false}
            error=""
            consoleLines={runningConsoleLines}
            consoleTruncated={false}
            oncancel={() => undefined}
            onretry={() => undefined}
        />
    {:else if mode === 'progress-error'}
        <ConvertWithMossProgressDialog
            mode="import"
            title="Import Akai S1000 / S3000 via ConvertWithMoss"
            phase="error"
            percent={18}
            phaseLabel=""
            detailLabel=""
            retainedSummary="Source: Orchestral-Library.iso · Library: Orchestral-Library · Output: Stereo Out"
            cancelling={false}
            error="ConvertWithMoss failed (exit code 1): Unsupported or corrupt Akai sector in source image."
            consoleLines={errorConsoleLines}
            consoleTruncated={false}
            stagingCleanedUp={true}
            oncancel={() => undefined}
            onretry={() => undefined}
        />
    {:else if isBatchMode}
        <PackageBatchImportDialog
            completion={batchCompletion}
            onrecover={() => undefined}
            desktop={true}
            canChangeSources={mode === 'batch-error-choosing'}
            stagedConvertWithMossOrigin={mode === 'batch-error-choosing'
                ? null
                : {
                      stagedImportId: 'staged-1',
                      sourceFormatLabel: 'Akai S1000 / S3000',
                      libraryName: 'Orchestral-Library',
                      volumes: stagedVolumes,
                      items: stagedPrograms,
                      granularity: activeGranularity,
                      warnings:
                          mode === 'batch-handoff'
                              ? ['Rounded 1 sample loop boundary to A-Series frame alignment']
                              : [],
                  }}
            items={mode === 'batch-error-choosing'
                ? []
                : activeGranularity === 'volumes'
                  ? volumeBatchItems
                  : programItems}
            filterQuery={activeGranularity === 'programs' ? programFilterQuery : ''}
            plannedPackages={mode === 'batch-error-programs-combined' ? [volumeBatchItems[0]!] : []}
            plannedSelectionKey={mode === 'batch-error-programs-combined' ? combinedProgramSelectionKey : null}
            plan={mode === 'batch-error-programs-combined'
                ? combinedProgramPlan
                : mode === 'batch-error-conflicts'
                  ? blockedVolumePlan
                  : mode === 'batch-error-choosing' || mode === 'batch-error-review'
                    ? null
                    : activeGranularity === 'volumes'
                      ? volumePlan
                      : null}
            partitionOptions={[{ partitionIndex: 0, name: 'Partition 1' }]}
            volumeOptions={[
                { partitionIndex: 0, name: 'Partition 1', volumeName: 'Strings', label: 'Partition 1 / Strings' },
            ]}
            separateVolumesAvailable={activeGranularity === 'volumes'}
            destinationStrategy={activeGranularity === 'volumes' ? 'separate' : 'shared'}
            destinationMode={activeGranularity === 'volumes' ? 'create' : 'existing'}
            destinationPartitionIndex={0}
            destinationVolumeName={activeGranularity === 'volumes' ? '' : 'Strings'}
            volumeNames={{
                'cwm-vol-0': 'Orchestral-Library',
                'cwm-vol-1': 'Orchestral-Library 2',
                'cwm-vol-2': 'Orchestral-Library 3',
            }}
            renames={{}}
            programSlots={{}}
            opaqueSequenceActions={{}}
            hasUnvalidatedChanges={activeGranularity !== 'volumes' || mode === 'batch-error-review'}
            status={batchStatus}
            completedFiles={activeGranularity === 'volumes' ? 3 : 40}
            totalFiles={activeGranularity === 'volumes' ? 3 : 40}
            progress={1}
            error={batchErrorText}
            errorStage={batchErrorStage}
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
            ontoggleselected={(id, selected) => {
                programItems = programItems.map((item) => (item.id === id ? { ...item, selected } : item));
            }}
            ontoggleall={(selected) => {
                programItems = programItems.map((item) => ({ ...item, selected }));
            }}
            onsetitemsselected={(ids, selected) => {
                const set = new Set(ids);
                programItems = programItems.map((item) => (set.has(item.id) ? { ...item, selected } : item));
            }}
            onfilterquery={(query) => (programFilterQuery = query)}
            ongranularity={(granularity) => (activeGranularity = granularity)}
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
