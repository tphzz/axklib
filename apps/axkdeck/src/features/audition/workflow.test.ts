import { describe, expect, it, vi } from 'vitest';
import { CatalogWorkflow } from '../catalog/workflow.svelte';
import type { ImageTransport, PreviewEnvelope, SamplerObject, SamplerRelationship } from '../../lib/transport';
import type { PackageExportSelectionState } from '../../lib/objectSelection';
import type {
    PackageExportObject,
    Program,
    ProgramSampleSelectRow,
    SampleStructureItem,
    WaveDataItem,
    WorkspaceView,
} from '../../lib/types';
import { AuditionWorkflow } from './workflow.svelte';

function transportFixture(): ImageTransport {
    const identity = { imageId: 'image-1', documentId: 'document-1', revision: 1 };
    return {
        audioIdentity: () => identity,
        preview: async (_session: number, objectId: string): Promise<PreviewEnvelope> => ({
            ...identity,
            objectId,
            warnings: [],
            lanes: [],
        }),
    } as unknown as ImageTransport;
}

function relationship(
    id: string,
    sourceObjectId: string,
    relationshipType: string,
    targetObjectId: string,
): SamplerRelationship {
    return {
        id,
        sourceObjectId,
        targetObjectId,
        candidateObjectIds: [],
        relationshipType,
        quality: 'KNOWN',
        basis: 'test',
        notes: [],
        assignmentName: '',
        assignmentState: '',
        receiveChannelDisplay: '',
    };
}

describe('AuditionWorkflow auditionability indexes', () => {
    it('reuses one indexed Sample Bank result across repeated row reads', () => {
        const sample = { objectId: 'sample-1' } as SampleStructureItem;
        const bank = { objectId: 'bank-1' } as SampleStructureItem;
        const waveData = { objectKey: 'wave-1' } as WaveDataItem;
        const membersForBank = vi.fn(() => [sample]);
        const catalog = {
            relationships: [
                relationship('bank-member', bank.objectId, 'SBAC_SLOT_TO_SBNK', sample.objectId),
                relationship('sample-wave', sample.objectId, 'SBNK_LEFT_MEMBER_TO_SMPL', waveData.objectKey),
            ],
            waveData: [waveData],
            sampleBanks: [bank],
            samples: [sample],
            membersForBank,
        } as unknown as CatalogWorkflow;
        const workflow = new AuditionWorkflow({
            transport: transportFixture(),
            catalog,
            sessionId: () => 1,
            workspaceView: () => 'sample-banks',
            selection: () => ({ items: [], anchors: {} }),
            setSelection: () => undefined,
            setWorkspaceView: () => undefined,
            setInspectorOpen: () => undefined,
            setStatus: () => undefined,
            requestCompanionDisks: () => undefined,
        });

        const first = workflow.auditionableSampleBankObjectIds;
        const second = workflow.auditionableSampleBankObjectIds;

        expect(first).toEqual(new Set([bank.objectId]));
        expect(second).toBe(first);
        expect(membersForBank).not.toHaveBeenCalled();
    });

    it('clears assigned Sample context and stops its playback when the standalone filter is enabled', async () => {
        const sample = { objectId: 'sample-1', sampleBankObjectIds: ['bank-1'] } as SampleStructureItem;
        const waveData = { objectKey: 'wave-1' } as WaveDataItem;
        const clearSampleSelection = vi.fn();
        const catalog = {
            relationships: [],
            waveData: [waveData],
            sampleBanks: [],
            samples: [sample],
            selectedSampleId: sample.objectId,
            waveDataForSample: vi.fn(() => [waveData]),
            clearSampleSelection,
        } as unknown as CatalogWorkflow;
        const workflow = new AuditionWorkflow({
            transport: transportFixture(),
            catalog,
            sessionId: () => 1,
            workspaceView: () => 'samples',
            selection: () => ({ items: [], anchors: {} }),
            setSelection: () => undefined,
            setWorkspaceView: () => undefined,
            setInspectorOpen: () => undefined,
            setStatus: () => undefined,
            requestCompanionDisks: () => undefined,
        });
        workflow.showOnlyStandaloneSamples = false;
        workflow.state = { objectId: waveData.objectKey, status: 'playing', playheadFrame: 0 };

        workflow.updateShowOnlyStandaloneSamples(true);
        await vi.waitFor(() => expect(workflow.state.status).toBe('idle'));

        expect(workflow.showOnlyStandaloneSamples).toBe(true);
        expect(clearSampleSelection).toHaveBeenCalledOnce();
    });

    it('stops playback and exposes an assigned Sample before relationship navigation', async () => {
        const sample = {
            objectId: 'sample-1',
            sampleBankObjectIds: ['bank-1'],
        } as SampleStructureItem;
        const catalog = {
            relationships: [],
            programs: [],
            sequences: [],
            sampleBanks: [],
            samples: [sample],
            waveData: [],
            selectedSampleId: '',
            selectedSampleWaveDataId: '',
            editorObjectIds: { programs: '', sequences: '', 'sample-banks': '', samples: '', 'wave-data': '' },
            inspectorObjectId: '',
            samplePreviewStates: {},
        } as unknown as CatalogWorkflow;
        let workspaceView: 'programs' | 'samples' = 'programs';
        const setWorkspaceView = vi.fn((view: WorkspaceView) => {
            if (view === 'programs' || view === 'samples') workspaceView = view;
        });
        const setInspectorOpen = vi.fn();
        const workflow = new AuditionWorkflow({
            transport: transportFixture(),
            catalog,
            sessionId: () => null,
            workspaceView: () => workspaceView,
            selection: () => ({ items: [], anchors: {} }),
            setSelection: () => undefined,
            setWorkspaceView,
            setInspectorOpen,
            setStatus: () => undefined,
            requestCompanionDisks: () => undefined,
        });
        const stop = vi.spyOn(workflow, 'stop').mockResolvedValue();
        workflow.showOnlyStandaloneSamples = true;
        workflow.laneQueries.samples.primary = 'hidden';

        const view = await workflow.navigateToObject(sample.objectId);

        expect(view).toBe('samples');
        expect(stop).toHaveBeenCalledOnce();
        expect(setWorkspaceView).toHaveBeenCalledWith('samples');
        expect(workflow.showOnlyStandaloneSamples).toBe(false);
        expect(workflow.laneQueries.samples.primary).toBe('');
        expect(catalog.selectedSampleId).toBe(sample.objectId);
        expect(catalog.editorObjectIds.samples).toBe(sample.objectId);
        expect(catalog.inspectorObjectId).toBe(sample.objectId);
        expect(setInspectorOpen).toHaveBeenCalledWith(true);
    });

    it('does not navigate an object outside the active volume graph', async () => {
        const catalog = {
            relationships: [],
            programs: [],
            sequences: [],
            sampleBanks: [],
            samples: [],
            waveData: [],
        } as unknown as CatalogWorkflow;
        const workflow = new AuditionWorkflow({
            transport: transportFixture(),
            catalog,
            sessionId: () => null,
            workspaceView: () => 'programs',
            selection: () => ({ items: [], anchors: {} }),
            setSelection: () => undefined,
            setWorkspaceView: () => undefined,
            setInspectorOpen: () => undefined,
            setStatus: () => undefined,
            requestCompanionDisks: () => undefined,
        });
        const stop = vi.spyOn(workflow, 'stop').mockResolvedValue();

        expect(await workflow.navigateToObject('missing')).toBeNull();
        expect(stop).not.toHaveBeenCalled();
    });
});

function refreshSample(id: string, name = id): SampleStructureItem {
    return {
        id,
        objectId: id,
        objectType: 'SBNK',
        name,
        membershipLabel: 'Standalone',
        object: {
            key: id,
            name,
            objectType: 'SBNK',
            partitionIndex: 0,
            partitionName: 'Partition',
            volumeName: 'Volume',
        } as SamplerObject,
    };
}

function sampleSelection(sample: SampleStructureItem): PackageExportObject {
    return {
        kind: 'SBNK',
        objectId: sample.objectId,
        name: sample.name,
        typeLabel: 'Sample',
        partitionIndex: sample.object.partitionIndex,
        partitionName: sample.object.partitionName,
        volumeName: sample.object.volumeName,
    };
}

function refreshSetup() {
    const samples = [refreshSample('sample-1', 'Piano'), refreshSample('sample-2', 'Brass')];
    const catalog = {
        activeVolumeId: 'volume-1',
        samples,
        objectsById: new Map(samples.map((sample) => [sample.objectId, sample.object])),
        editorObjectIds: {
            programs: '',
            sequences: '',
            'sample-banks': '',
            samples: 'sample-1',
            'wave-data': '',
        },
        inspectorObjectId: 'sample-1',
        selectedSampleId: 'sample-1',
    };
    const state = {
        sessionId: 1,
        view: 'samples' as WorkspaceView,
        selection: {
            items: samples.map(sampleSelection),
            anchors: { retained: 'sample-1', removed: 'sample-2' },
        } as PackageExportSelectionState,
    };
    const setSelection = vi.fn((selection: PackageExportSelectionState) => (state.selection = selection));
    const workflow = new AuditionWorkflow({
        transport: transportFixture(),
        catalog: catalog as unknown as CatalogWorkflow,
        sessionId: () => state.sessionId,
        workspaceView: () => state.view,
        selection: () => state.selection,
        setSelection,
        setWorkspaceView: (view) => (state.view = view),
        setInspectorOpen: () => undefined,
        setStatus: () => undefined,
        requestCompanionDisks: () => undefined,
    });
    function replaceCatalog(next: SampleStructureItem[]) {
        catalog.samples = next;
        catalog.objectsById = new Map(next.map((sample) => [sample.objectId, sample.object]));
    }
    return { workflow, catalog, state, setSelection, replaceCatalog };
}

describe('AuditionWorkflow editor refresh selection', () => {
    it('retains the selected Samples and rebinds their current names and placement metadata after Save refresh', async () => {
        const { workflow, catalog, state, replaceCatalog } = refreshSetup();
        const renamed = refreshSample('sample-1', 'Piano revised');
        renamed.object.partitionName = 'Current partition';
        const unchanged = refreshSample('sample-2', 'Brass');

        await workflow.refreshEditorWorkspace(async () => replaceCatalog([renamed, unchanged]));

        expect(state.selection.items).toEqual([sampleSelection(renamed), sampleSelection(unchanged)]);
        expect(state.selection.anchors).toEqual({ retained: 'sample-1', removed: 'sample-2' });
        expect(catalog.selectedSampleId).toBe('sample-1');
        expect(catalog.editorObjectIds.samples).toBe('sample-1');
        expect(catalog.inspectorObjectId).toBe('sample-1');
    });

    it('drops deleted Sample identities and anchors without selecting a replacement with the same name', async () => {
        const { workflow, state, replaceCatalog } = refreshSetup();
        const surviving = refreshSample('sample-1', 'Piano revised');
        const replacement = refreshSample('sample-3', 'Brass');

        await workflow.refreshEditorWorkspace(async () => replaceCatalog([surviving, replacement]));

        expect(state.selection.items).toEqual([sampleSelection(surviving)]);
        expect(state.selection.anchors).toEqual({ retained: 'sample-1' });
    });

    it.each(['session', 'volume', 'view'] as const)(
        'does not restore selection after the %s changes during refresh',
        async (scope) => {
            const { workflow, catalog, state, setSelection, replaceCatalog } = refreshSetup();

            await workflow.refreshEditorWorkspace(async () => {
                replaceCatalog([refreshSample('sample-1'), refreshSample('sample-2')]);
                state.selection = { items: [], anchors: {} };
                if (scope === 'session') state.sessionId = 2;
                if (scope === 'volume') catalog.activeVolumeId = 'volume-2';
                if (scope === 'view') state.view = 'programs';
            });

            expect(state.selection).toEqual({ items: [], anchors: {} });
            expect(setSelection).not.toHaveBeenCalled();
        },
    );

    it.each(['non-Sample', 'mixed'] as const)('reconciles a %s selection by current identity', async (kind) => {
        const { workflow, state, catalog, replaceCatalog } = refreshSetup();
        const wave: PackageExportObject = {
            kind: 'SMPL',
            objectId: 'wave-1',
            name: 'Wave',
            typeLabel: 'Wave Data',
            partitionIndex: 0,
            partitionName: 'Partition',
            volumeName: 'Volume',
        };
        state.selection.items = kind === 'mixed' ? [state.selection.items[0]!, wave] : [wave];

        await workflow.refreshEditorWorkspace(async () => {
            replaceCatalog([refreshSample('sample-1')]);
            catalog.objectsById.set('wave-1', {
                ...refreshSample('wave-1', 'Wave').object,
                objectType: 'SMPL',
            });
        });

        expect(state.selection.items.map((item) => item.objectId)).toEqual(
            kind === 'mixed' ? ['sample-1', 'wave-1'] : ['wave-1'],
        );
    });

    it('retains surviving Sample selection in the Sample Banks view', async () => {
        const { workflow, state, replaceCatalog } = refreshSetup();
        state.view = 'sample-banks';

        await workflow.refreshEditorWorkspace(async () => replaceCatalog([refreshSample('sample-1')]));

        expect(state.selection.items.map((item) => item.objectId)).toEqual(['sample-1']);
    });

    it('does not overwrite a newer selection made during refresh', async () => {
        const { workflow, state, replaceCatalog } = refreshSetup();
        await workflow.refreshEditorWorkspace(async () => {
            const sample = refreshSample('sample-2');
            replaceCatalog([refreshSample('sample-1'), sample]);
            state.selection = { items: [sampleSelection(sample)], anchors: { current: 'sample-2' } };
        });
        expect(state.selection.items.map((item) => item.objectId)).toEqual(['sample-2']);
        expect(state.selection.anchors).toEqual({ current: 'sample-2' });
    });

    it('propagates refresh failures without restoring the previous selection', async () => {
        const { workflow, state, setSelection } = refreshSetup();

        await expect(
            workflow.refreshEditorWorkspace(async () => {
                state.selection = { items: [], anchors: {} };
                throw new Error('Refresh unavailable');
            }),
        ).rejects.toThrow('Refresh unavailable');

        expect(state.selection).toEqual({ items: [], anchors: {} });
        expect(setSelection).not.toHaveBeenCalled();
    });
});

describe('CatalogWorkflow Sample context', () => {
    it('clears only the Sample lane and its dependent inspector context', () => {
        const catalog = new CatalogWorkflow({
            transport: transportFixture(),
            sessionId: () => 1,
            stopPlayback: () => Promise.resolve(),
            resetPreviews: () => undefined,
            resetCleanup: () => undefined,
            setStatus: () => undefined,
        });
        catalog.selectedSampleId = 'sample-1';
        catalog.selectedSampleWaveDataId = 'wave-1';
        catalog.inspectorObjectId = 'wave-1';
        catalog.editorObjectIds = { ...catalog.editorObjectIds, programs: 'program-1', samples: 'sample-1' };

        catalog.clearSampleSelection();

        expect(catalog.selectedSampleId).toBe('');
        expect(catalog.selectedSampleWaveDataId).toBe('');
        expect(catalog.inspectorObjectId).toBe('');
        expect(catalog.editorObjectIds.samples).toBe('');
        expect(catalog.editorObjectIds.programs).toBe('program-1');
    });
});

describe('AuditionWorkflow Program preview playback and Autoplay', () => {
    it('indexes auditionable Programs and plays assigned Samples and expanded Sample Banks without switching views', async () => {
        const directSample = { objectId: 'sample-direct', name: 'Oboe C4' } as SampleStructureItem;
        const bankSampleA = { objectId: 'sample-bank-a', name: 'Strings A3' } as SampleStructureItem;
        const bankSampleB = { objectId: 'sample-bank-b', name: 'Strings B3' } as SampleStructureItem;
        const bank = { objectId: 'bank-1', name: 'Strings Bank' } as SampleStructureItem;
        const program = { objectId: 'program-1', slot: '007', name: 'WND OBOE' } as Program;
        const waveDirect = { objectKey: 'wave-direct' } as WaveDataItem;
        const waveA = { objectKey: 'wave-a' } as WaveDataItem;
        const waveB = { objectKey: 'wave-b' } as WaveDataItem;

        const catalog = {
            programs: [program],
            sampleBanks: [bank],
            samples: [directSample, bankSampleA, bankSampleB],
            waveData: [waveDirect, waveA, waveB],
            relationships: [
                {
                    ...relationship('p-1', program.objectId, 'PROG_ASSIGNMENT_TO_SBNK', directSample.objectId),
                    assignmentState: 'stored-assignment',
                    assignmentIndex: 1,
                },
                {
                    ...relationship('p-2', program.objectId, 'PROG_ASSIGNMENT_TO_SBAC', bank.objectId),
                    assignmentState: 'stored-assignment',
                    assignmentIndex: 2,
                },
                {
                    ...relationship('b-1', bank.objectId, 'SBAC_SLOT_TO_SBNK', bankSampleA.objectId),
                    assignmentIndex: 1,
                },
                {
                    ...relationship('b-2', bank.objectId, 'SBAC_SLOT_TO_SBNK', bankSampleB.objectId),
                    assignmentIndex: 2,
                },
                relationship('w-direct', directSample.objectId, 'SBNK_LEFT_MEMBER_TO_SMPL', waveDirect.objectKey),
                relationship('w-a', bankSampleA.objectId, 'SBNK_LEFT_MEMBER_TO_SMPL', waveA.objectKey),
                relationship('w-b', bankSampleB.objectId, 'SBNK_LEFT_MEMBER_TO_SMPL', waveB.objectKey),
            ],
            selectedProgramId: '',
            selectedBankId: '',
            inspectorObjectId: '',
            editorObjectIds: { programs: '', sequences: '', 'sample-banks': '', samples: '', 'wave-data': '' },
            samplePreviewStates: {},
            membersForBank: (bankId: string) => (bankId === bank.objectId ? [bankSampleA, bankSampleB] : []),
            waveDataForSample: () => [],
        } as unknown as CatalogWorkflow;

        const setStatus = vi.fn();
        const workflow = new AuditionWorkflow({
            transport: transportFixture(),
            catalog,
            sessionId: () => 1,
            workspaceView: () => 'programs',
            selection: () => ({ items: [], anchors: {} }),
            setSelection: () => undefined,
            setWorkspaceView: () => undefined,
            setInspectorOpen: () => undefined,
            setStatus,
            requestCompanionDisks: () => undefined,
        });

        const controller = (
            workflow as unknown as {
                controller: {
                    playSequence: (...args: unknown[]) => void;
                    play: (...args: unknown[]) => Promise<void>;
                    stop: () => Promise<void>;
                };
            }
        ).controller;
        const playSequence = vi.spyOn(controller, 'playSequence').mockImplementation(() => undefined);
        const play = vi.spyOn(controller, 'play').mockResolvedValue(undefined);

        expect(workflow.auditionableProgramObjectIds).toEqual(new Set([program.objectId]));

        // Autoplay off: selecting a Program does not start playback.
        await workflow.selectProgram(program);
        expect(playSequence).not.toHaveBeenCalled();

        // Autoplay on: selecting a Program starts sequential playback of direct Sample + expanded Bank members.
        workflow.autoplay = true;
        await workflow.selectProgram(program);
        expect(playSequence).toHaveBeenCalledWith(
            1,
            [directSample.objectId, bankSampleA.objectId, bankSampleB.objectId],
            expect.any(Function),
            program.objectId,
            'Program',
        );
        expect(workflow.playingProgramId).toBe(program.objectId);
        workflow.state = { objectId: directSample.objectId, status: 'playing', playheadFrame: 0 };
        expect(workflow.label).toBe('WND OBOE / Oboe C4');

        // Selecting a Sample Bank row inside Sample Select with Autoplay plays the Sample Bank without mutating selectedBankId.
        playSequence.mockClear();
        const bankRow = {
            id: bank.objectId,
            targetType: 'SBAC',
            targetName: bank.name,
            targetObjectId: bank.objectId,
            navigable: true,
            assigned: true,
            receiveChannelDisplays: ['=Smp'],
            sourceLoad: false,
            relationships: [],
        } satisfies ProgramSampleSelectRow;
        await workflow.selectAssignment(bankRow);
        expect(catalog.selectedBankId).toBe('');
        expect(workflow.playingProgramId).toBe('');
        expect(workflow.playingSampleBankId).toBe(bank.objectId);
        expect(playSequence).toHaveBeenCalledWith(
            1,
            [bankSampleA.objectId, bankSampleB.objectId],
            expect.any(Function),
            bank.objectId,
        );

        // Direct play button click on a Sample assignment plays that Sample.
        await workflow.playAssignmentTarget(directSample.objectId, 'SBNK');
        expect(play).toHaveBeenCalledWith(1, directSample.objectId);
        expect(setStatus).not.toHaveBeenCalled();
    });
});
