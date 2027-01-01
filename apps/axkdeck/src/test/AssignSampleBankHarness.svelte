<script lang="ts">
    import { onMount } from 'svelte';
    import AssignSampleBankDialog from '../lib/components/AssignSampleBankDialog.svelte';
    import MutationCapacityDialog from '../lib/components/MutationCapacityDialog.svelte';
    import {
        ASeriesPreferences,
        provideASeriesPreferences,
        type ASeriesGeneration,
    } from '../lib/aSeriesPreferences.svelte';
    import { MutationCapacityWorkflow } from '../features/mutation/capacityWorkflow.svelte';
    import { MutationWorkflow } from '../features/mutation/workflow.svelte';
    import { HttpCapacityGate } from '../lib/httpCapacityGate';
    import { HttpImportOperations } from '../lib/httpImportOperations';
    import type { CapacityAdmission, CapacityPolicy } from '../lib/importCapacity';
    import type { ImageTransport, JobState } from '../lib/transport';
    import type { SampleStructureItem } from '../lib/types';

    const params = new URLSearchParams(window.location.search);
    const scenario = params.get('scenario') ?? 'fits';
    const preferredGen: ASeriesGeneration = params.get('gen') === 'A3000' ? 'A3000' : 'A4000_A5000';

    const preferences = new ASeriesPreferences({ load: async () => preferredGen, save: async () => {} });
    provideASeriesPreferences(preferences);
    const mutationCapacity = new MutationCapacityWorkflow(preferences);

    let inspectCalls = $state(0);
    let writeCalls = $state(0);
    let lastPolicy = $state<CapacityPolicy | null>(null);
    let ready = $state(false);

    function makeAdmission(target: ASeriesGeneration, mode: string): CapacityAdmission {
        const fits = mode === 'fits' || (mode === 'does-not-fit-a3k' && target === 'A4000_A5000');
        return {
            target,
            allowed: fits,
            reports: [
                {
                    partitionIndex: 0,
                    volumeDirectoryId: 2,
                    volumeName: 'test',
                    baseline: 'FRESH_POWER_ON_WIPE_VOLUME_LOAD',
                    objectCounts: [{ type: 'SBNK', count: 6 }],
                    profiles: (['A3000', 'A4000_A5000'] as const).map((profileTarget) => {
                        const a3 = profileTarget === 'A3000';
                        const profileFits = mode === 'fits' || (mode === 'does-not-fit-a3k' && !a3);
                        return {
                            target: profileTarget,
                            status: profileFits ? 'FITS' : 'DOES_NOT_FIT',
                            parameterByteLimit: a3 ? 524288 : 786432,
                            sharedObjectSlotLimit: a3 ? 1024 : 2048,
                            baselineBytes: a3 ? 87720 : 111280,
                            baselineSlots: a3 ? 129 : 130,
                            minimumResidentBytes: profileFits ? 114688 : 561152,
                            minimumResidentSlots: profileFits ? 149 : 812,
                            residentBytes: profileFits ? 114688 : null,
                            peakBytes: profileFits ? 114688 : 561152,
                            peakSlots: profileFits ? 149 : 812,
                            reasons: profileFits
                                ? []
                                : [
                                      {
                                          code: 'LOAD_ALLOCATION_FAILED',
                                          message:
                                              'Parameter memory limit exceeded for a3k. Switch target to a4k/a5k or reduce volume size.',
                                      },
                                  ],
                        };
                    }),
                },
            ],
        };
    }

    let currentScenario = $state(scenario);

    const client = {
        invoke: async (operation: string, body: { capacityPolicy?: CapacityPolicy }) => {
            if (operation === 'images.alter.inspect') {
                inspectCalls++;
                if (currentScenario === 'checking') {
                    await new Promise(() => undefined);
                }
                if (currentScenario === 'error') {
                    throw new Error('Server connection unavailable.');
                }
                const target = body.capacityPolicy?.target ?? 'A4000_A5000';
                return { capacity: makeAdmission(target, currentScenario) };
            }
            if (operation === 'images.alter') {
                writeCalls++;
                lastPolicy = body.capacityPolicy ?? null;
                return { jobId: writeCalls, status: 'queued' };
            }
            throw new Error(`Unexpected operation ${operation}`);
        },
    };
    const jobs = {
        isJob: (value: { jobId?: number }) => typeof value?.jobId === 'number',
        map: (value: JobState) => value,
    };
    const gate = new HttpCapacityGate(client as never, jobs as never, (check) => mutationCapacity.review(check));
    const sessions = {
        get: () => ({
            remoteId: 'image-1',
            documentId: 'document-a-series-source-1',
            revision: 1,
            summary: { documents: [{ id: 'document-a-series-source-1' }] },
        }),
        mutations: gate,
    };
    const imports = new HttpImportOperations(client as never, jobs as never, sessions as never);

    const transport = {
        inspectImportCapacity: (
            sessionId: number,
            input: Parameters<HttpImportOperations['inspectCapacity']>[1],
            policy: CapacityPolicy,
        ) => imports.inspectCapacity(sessionId, input, policy),
        startSampleBankCreation: (
            sessionId: number,
            creation: Parameters<HttpImportOperations['startSampleBankCreation']>[1],
            policy?: CapacityPolicy,
        ) => imports.startSampleBankCreation(sessionId, creation, policy),
        startSampleBankAssignment: (
            sessionId: number,
            assignment: Parameters<HttpImportOperations['startSampleBankAssignment']>[1],
            policy?: CapacityPolicy,
        ) => imports.startSampleBankAssignment(sessionId, assignment, policy),
    } as unknown as ImageTransport;

    function makeItem(
        id: string,
        name: string,
        type: 'SBNK' | 'SBAC',
        format: 'A3000_188' | 'A4000_A5000_224',
    ): SampleStructureItem {
        return {
            id,
            objectId: id,
            name,
            objectType: type,
            sampleBankObjectIds: [],
            object: {
                key: id,
                objectType: type,
                name,
                partitionIndex: 0,
                partitionName: 'PARTITION 1',
                volumeName: 'test',
                categoryName: type,
                objectEncoding: 'current',
                directoryEntryName: name,
                sfsId: 1,
                storedSizeBytes: 512,
                sizeWithDependenciesBytes: 1024,
                sampleRate: 44100,
                rootKey: 60,
                storedFrameCount: 100,
                waveStartFrame: 0,
                waveLengthFrames: 100,
                storageState: 'COMPLETE',
                sampleWidthBytes: 2,
                sampleFormat: {
                    format,
                    structurallyValid: true,
                    headerRevision: format === 'A3000_188' ? 2 : 4,
                    parameterBytes: format === 'A3000_188' ? 188 : 224,
                    olderBodyBytes: 300,
                    laterBodyBytes: 0,
                    extensionDiffersFromPrefixDefaults: null,
                    requiresA5000: false,
                    parameterIssues: [],
                    diagnostics: [],
                },
            },
        };
    }

    const existingBank = makeItem('bank-2', 'Bank 2', 'SBAC', 'A3000_188');
    const samples = Array.from({ length: 6 }, (_, index) =>
        makeItem(`sample-${index + 1}`, `Sample ${index + 1}`, 'SBNK', 'A4000_A5000_224'),
    );
    samples[0]!.sampleBankObjectIds = ['bank-2'];
    samples[1]!.sampleBankObjectIds = ['bank-other'];

    const catalog = {
        sampleBanks: [existingBank],
        programs: [],
        relationships: [],
        membersForBank: (id: string) => (id === 'bank-2' ? [samples[0]!] : []),
        selectedBankId: '',
        inspectorObjectId: '',
        editorObjectIds: { 'sample-banks': '' },
    };

    const workflow = new MutationWorkflow({
        transport,
        jobs: {
            run: async (start: () => Promise<unknown>) => {
                await start();
                return { status: 'completed' };
            },
        } as never,
        catalog: catalog as never,
        audition: { invalidateSession: async () => {} } as never,
        sessionId: () => 1,
        imageOpen: () => true,
        workspaceView: () => 'samples',
        setWorkspaceView: () => {},
        clearSelection: () => {},
        refreshSession: async () => {},
        setStatus: () => {},
        reportTiming: () => {},
        preferredASeriesGeneration: () => preferences.generation,
    });
    workflow.setCapabilities({
        volumeMutationsAvailable: true,
        partitionMutationsAvailable: true,
        objectRenameAvailable: true,
    });

    onMount(() => {
        void preferences.ready.then(() => {
            ready = true;
            workflow.requestSampleBankAssignment(samples);
        });
        return () => mutationCapacity.dispose();
    });
</script>

{#if ready}
    <output data-fixture-state
        >{JSON.stringify({
            inspectCalls,
            writeCalls,
            lastPolicy,
            open: Boolean(workflow.sampleBankAssignmentRequest),
        })}</output
    >
    <button
        type="button"
        data-set-fits
        onclick={() => {
            currentScenario = 'fits';
        }}>Set fits</button
    >
    <button
        type="button"
        data-set-error
        onclick={() => {
            currentScenario = 'error';
        }}>Set error</button
    >
    <MutationCapacityDialog workflow={mutationCapacity} />
    {#if workflow.sampleBankAssignmentRequest}
        {#key workflow.sampleBankAssignmentRequest}
            <AssignSampleBankDialog
                initialSampleFormat={workflow.sampleBankAssignmentRequest.initialSampleFormat}
                volumeName={workflow.sampleBankAssignmentRequest.volumeName}
                sampleCount={workflow.sampleBankAssignmentRequest.samples.length}
                assignedSampleCount={workflow.sampleBankAssignmentRequest.assignedSampleCount}
                options={workflow.sampleBankAssignmentRequest.options}
                blockers={workflow.sampleBankAssignmentRequest.blockers}
                busy={workflow.sampleBankAssignmentRequest.busy}
                error={workflow.sampleBankAssignmentRequest.error}
                capacityAvailable={workflow.sampleBankAssignmentRequest.capacityAvailable}
                capacityTarget={workflow.sampleBankAssignmentRequest.capacityTarget}
                capacityStatus={workflow.sampleBankAssignmentRequest.capacityStatus}
                capacityAdmission={workflow.sampleBankAssignmentRequest.capacityAdmission}
                capacityError={workflow.sampleBankAssignmentRequest.capacityError}
                capacityKey={workflow.sampleBankAssignmentRequest.capacityKey}
                oninspectcapacity={(check, target, options) =>
                    void workflow.inspectSampleBankAssignmentCapacity(check, target, options)}
                oncancel={() => workflow.cancelSampleBankAssignment()}
                onsubmit={(target) => void workflow.submitSampleBankAssignment(target)}
            />
        {/key}
    {/if}
{/if}
