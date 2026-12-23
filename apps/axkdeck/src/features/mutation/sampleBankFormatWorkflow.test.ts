import { describe, expect, it, vi } from 'vitest';

import type { SampleFormatMetadata, SampleStorageFormat } from '../../lib/objectEditing';
import type { ImageTransport } from '../../lib/transport';
import type { SampleStructureItem } from '../../lib/types';
import { MutationWorkflow } from './workflow.svelte';

function metadata(format: SampleStorageFormat): SampleFormatMetadata {
    return {
        format,
        structurallyValid: format !== 'UNKNOWN',
        headerRevision: format === 'A3000_188' ? 2 : format === 'A4000_A5000_224' ? 4 : 0,
        parameterBytes: format === 'A3000_188' ? 188 : format === 'A4000_A5000_224' ? 224 : null,
        olderBodyBytes: 300,
        laterBodyBytes: 0,
        extensionDiffersFromPrefixDefaults: null,
        requiresA5000: false,
        parameterIssues: [],
        diagnostics: [],
    };
}

function sample(name: string, format?: SampleStorageFormat): SampleStructureItem {
    return {
        id: name,
        objectId: name,
        name,
        objectType: 'SBNK',
        sampleBankObjectIds: [],
        object: {
            key: name,
            objectType: 'SBNK',
            name,
            partitionIndex: 0,
            partitionName: 'Partition 1',
            volumeName: 'Samples',
            categoryName: 'SBNK',
            objectEncoding: 'current',
            directoryEntryName: `${name}.001`,
            sfsId: 1,
            storedSizeBytes: 512,
            sizeWithDependenciesBytes: null,
            sampleRate: 44_100,
            rootKey: 60,
            storedFrameCount: 1,
            waveStartFrame: 0,
            waveLengthFrames: 1,
            storageState: 'COMPLETE',
            sampleWidthBytes: 2,
            sampleFormat: format === undefined ? null : metadata(format),
        },
    };
}

function createWorkflow(preferredGeneration?: 'A3000' | 'A4000_A5000', banks: SampleStructureItem[] = []) {
    const startSampleBankCreation = vi.fn().mockResolvedValue({ jobId: 1, status: 'queued' });
    const startSampleBankAssignment = vi.fn().mockResolvedValue({ jobId: 2, status: 'queued' });
    const startObjectFormatConversion = vi.fn();
    const catalog = {
        sampleBanks: banks,
        programs: [],
        relationships: [],
        membersForBank: () => [],
        selectedBankId: '',
        inspectorObjectId: '',
        editorObjectIds: { 'sample-banks': '' },
    };
    const workflow = new MutationWorkflow({
        transport: {
            startSampleBankCreation,
            startSampleBankAssignment,
            startObjectFormatConversion,
        } as unknown as ImageTransport,
        jobs: {
            run: async (start: () => Promise<unknown>) => {
                await start();
                return { status: 'completed' };
            },
        } as never,
        catalog: catalog as never,
        audition: { invalidateSession: vi.fn().mockResolvedValue(undefined) } as never,
        sessionId: () => 7,
        imageOpen: () => true,
        workspaceView: () => 'samples',
        setWorkspaceView: vi.fn(),
        clearSelection: vi.fn(),
        refreshSession: vi.fn().mockResolvedValue(undefined),
        setStatus: vi.fn(),
        reportTiming: vi.fn(),
        ...(preferredGeneration ? { preferredASeriesGeneration: () => preferredGeneration } : {}),
    });
    workflow.setCapabilities({
        volumeMutationsAvailable: true,
        partitionMutationsAvailable: true,
        objectRenameAvailable: true,
    });
    return { workflow, startSampleBankCreation, startSampleBankAssignment, startObjectFormatConversion };
}

describe('Sample Bank creation format', () => {
    it.each<{
        formats: (SampleStorageFormat | undefined)[];
        preferred?: 'A3000' | 'A4000_A5000';
        expected: Exclude<SampleStorageFormat, 'UNKNOWN'>;
    }>([
        { formats: ['A3000_188'], preferred: 'A4000_A5000', expected: 'A3000_188' },
        { formats: ['A4000_A5000_224'], expected: 'A4000_A5000_224' },
        { formats: ['A3000_188', 'A4000_A5000_224'], expected: 'A4000_A5000_224' },
        { formats: ['A4000_A5000_224', 'A3000_188'], expected: 'A4000_A5000_224' },
        { formats: ['UNKNOWN', 'A3000_188', undefined], preferred: 'A4000_A5000', expected: 'A3000_188' },
        { formats: ['UNKNOWN', 'A4000_A5000_224'], expected: 'A4000_A5000_224' },
        { formats: ['UNKNOWN', undefined], expected: 'A3000_188' },
        { formats: ['UNKNOWN', undefined], preferred: 'A4000_A5000', expected: 'A4000_A5000_224' },
    ])('chooses $expected for $formats with preference $preferred', ({ formats, preferred, expected }) => {
        const { workflow } = createWorkflow(preferred);
        const samples = formats.map((format, index) => sample(`Sample ${index}`, format));
        const before = structuredClone(samples);

        workflow.requestSampleBankAssignment(samples);

        expect(workflow.sampleBankAssignmentRequest?.initialSampleFormat).toBe(expected);
        expect(samples).toEqual(before);
    });

    it.each(['A3000_188', 'A4000_A5000_224'] as const)(
        'submits the explicit %s override without converting selected members',
        async (sampleFormat) => {
            const { workflow, startSampleBankCreation, startObjectFormatConversion } = createWorkflow();
            const samples = [sample('Native', 'A3000_188'), sample('Later', 'A4000_A5000_224')];
            const before = structuredClone(samples);
            workflow.requestSampleBankAssignment(samples);

            await workflow.submitSampleBankAssignment({ mode: 'new', name: 'Layered', sampleFormat });

            expect(startSampleBankCreation).toHaveBeenCalledExactlyOnceWith(7, {
                partitionIndex: 0,
                volumeName: 'Samples',
                sampleBankName: 'Layered',
                sampleNames: ['Native', 'Later'],
                sampleFormat,
            });
            expect(startObjectFormatConversion).not.toHaveBeenCalled();
            expect(samples).toEqual(before);
        },
    );

    it('retains existing target metadata and submits only membership assignment', async () => {
        const bank = sample('Existing Bank', 'A3000_188');
        bank.objectType = 'SBAC';
        bank.object.objectType = 'SBAC';
        bank.object.categoryName = 'SBAC';
        const { workflow, startSampleBankCreation, startSampleBankAssignment, startObjectFormatConversion } =
            createWorkflow('A4000_A5000', [bank]);
        workflow.requestSampleBankAssignment([sample('Later', 'A4000_A5000_224')]);

        expect(workflow.sampleBankAssignmentRequest?.options[0].sampleFormat).toEqual(bank.object.sampleFormat);
        await workflow.submitSampleBankAssignment({ mode: 'existing', bankObjectId: bank.objectId });

        expect(startSampleBankAssignment).toHaveBeenCalledExactlyOnceWith(7, {
            partitionIndex: 0,
            volumeName: 'Samples',
            sampleBankName: 'Existing Bank',
            sampleNames: ['Later'],
        });
        expect(startSampleBankCreation).not.toHaveBeenCalled();
        expect(startObjectFormatConversion).not.toHaveBeenCalled();
        expect(bank.object.sampleFormat).toEqual(metadata('A3000_188'));
    });

    it('inspects capacity inline on open, blocks refusal until target switch, and forwards capacityPolicy on submit', async () => {
        const inspectImportCapacity = vi.fn(
            async (_sessionId, _input, policy: { target: 'A3000' | 'A4000_A5000' }) => ({
                target: policy.target,
                allowed: policy.target === 'A4000_A5000',
                reports: [],
            }),
        );
        const startSampleBankCreation = vi.fn().mockResolvedValue({ jobId: 1, status: 'queued' });
        const startSampleBankAssignment = vi.fn().mockResolvedValue({ jobId: 2, status: 'queued' });
        const bank = sample('__axk_cap_0', 'A3000_188');
        bank.objectType = 'SBAC';
        bank.object.objectType = 'SBAC';
        bank.object.categoryName = 'SBAC';
        const catalog = {
            sampleBanks: [bank],
            programs: [],
            relationships: [],
            membersForBank: () => [],
            selectedBankId: '',
            inspectorObjectId: '',
            editorObjectIds: { 'sample-banks': '' },
        };
        const workflow = new MutationWorkflow({
            transport: {
                inspectImportCapacity,
                startSampleBankCreation,
                startSampleBankAssignment,
            } as unknown as ImageTransport,
            jobs: {
                run: async (start: () => Promise<unknown>) => {
                    await start();
                    return { status: 'completed' };
                },
            } as never,
            catalog: catalog as never,
            audition: { invalidateSession: vi.fn().mockResolvedValue(undefined) } as never,
            sessionId: () => 7,
            imageOpen: () => true,
            workspaceView: () => 'samples',
            setWorkspaceView: vi.fn(),
            clearSelection: vi.fn(),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            reportTiming: vi.fn(),
            preferredASeriesGeneration: () => 'A3000',
        });
        workflow.setCapabilities({
            volumeMutationsAvailable: true,
            partitionMutationsAvailable: true,
            objectRenameAvailable: true,
        });

        workflow.requestSampleBankAssignment([sample('S1', 'A3000_188')]);
        await vi.waitFor(() => expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('ready'));
        // Capacity preview avoided collision with existing '__axk_cap_0'.
        expect(inspectImportCapacity).toHaveBeenCalledWith(
            7,
            expect.objectContaining({
                kind: 'SAMPLE_BANK_CREATE',
                creation: expect.objectContaining({ sampleBankName: '__axk_cap_1' }),
            }),
            { target: 'A3000' },
        );
        expect(workflow.sampleBankAssignmentRequest?.capacityAdmission?.allowed).toBe(false);

        // Refused admission blocks submit without invoking startSampleBankCreation.
        await workflow.submitSampleBankAssignment({ mode: 'new', name: 'foo', sampleFormat: 'A3000_188' });
        expect(startSampleBankCreation).not.toHaveBeenCalled();

        // Switching load target inline to A4000_A5000 allows immediate 1-step submit with explicit policy.
        await workflow.inspectSampleBankAssignmentCapacity({ mode: 'new', sampleFormat: 'A3000_188' }, 'A4000_A5000');
        expect(workflow.sampleBankAssignmentRequest?.capacityAdmission?.allowed).toBe(true);
        await workflow.submitSampleBankAssignment({ mode: 'new', name: 'foo', sampleFormat: 'A3000_188' });
        expect(startSampleBankCreation).toHaveBeenCalledExactlyOnceWith(
            7,
            {
                partitionIndex: 0,
                volumeName: 'Samples',
                sampleBankName: 'foo',
                sampleFormat: 'A3000_188',
                sampleNames: ['S1'],
            },
            { target: 'A4000_A5000' },
        );
    });

    it('discards stale capacity responses, serializes concurrent submits, and handles target mismatch / forced retry', async () => {
        const resolvers: Array<(value: { target: 'A3000' | 'A4000_A5000'; allowed: boolean; reports: [] }) => void> =
            [];
        let failNext = false;
        const inspectImportCapacity = vi.fn(
            (_sessionId, _input, policy: { target: 'A3000' | 'A4000_A5000' }) =>
                new Promise<{ target: 'A3000' | 'A4000_A5000'; allowed: boolean; reports: [] }>((resolve, reject) => {
                    if (failNext) {
                        failNext = false;
                        reject(new Error('Transient failure'));
                        return;
                    }
                    resolvers.push(resolve);
                    void policy;
                }),
        );
        const startSampleBankCreation = vi.fn().mockResolvedValue({ jobId: 1, status: 'queued' });
        const workflow = new MutationWorkflow({
            transport: {
                inspectImportCapacity,
                startSampleBankCreation,
                startSampleBankAssignment: vi.fn(),
            } as unknown as ImageTransport,
            jobs: {
                run: async (start: () => Promise<unknown>) => {
                    await start();
                    return { status: 'completed' };
                },
            } as never,
            catalog: {
                sampleBanks: [],
                programs: [],
                relationships: [],
                membersForBank: () => [],
                selectedBankId: '',
                inspectorObjectId: '',
                editorObjectIds: { 'sample-banks': '' },
            } as never,
            audition: { invalidateSession: vi.fn().mockResolvedValue(undefined) } as never,
            sessionId: () => 7,
            imageOpen: () => true,
            workspaceView: () => 'samples',
            setWorkspaceView: vi.fn(),
            clearSelection: vi.fn(),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            reportTiming: vi.fn(),
            preferredASeriesGeneration: () => 'A3000',
        });
        workflow.setCapabilities({
            volumeMutationsAvailable: true,
            partitionMutationsAvailable: true,
            objectRenameAvailable: true,
        });

        workflow.requestSampleBankAssignment([sample('S1', 'A3000_188')]);
        expect(resolvers).toHaveLength(1);
        const resolveSlowA3k = resolvers.shift()!;

        // Switch target to A4000_A5000 before A3000 resolves.
        const fastCheck = workflow.inspectSampleBankAssignmentCapacity(
            { mode: 'new', sampleFormat: 'A3000_188' },
            'A4000_A5000',
        );
        expect(resolvers).toHaveLength(1);
        const resolveFastA4k = resolvers.shift()!;
        resolveFastA4k({ target: 'A4000_A5000', allowed: true, reports: [] });
        await fastCheck;
        // Stale A3000 response arrives late and must be ignored.
        resolveSlowA3k({ target: 'A3000', allowed: false, reports: [] });
        await Promise.resolve();
        expect(workflow.sampleBankAssignmentRequest?.capacityTarget).toBe('A4000_A5000');
        expect(workflow.sampleBankAssignmentRequest?.capacityAdmission?.allowed).toBe(true);

        // Error on new key is not automatically re-fetched without force, while force retries cleanly.
        failNext = true;
        await workflow.inspectSampleBankAssignmentCapacity({ mode: 'new', sampleFormat: 'A4000_A5000_224' });
        expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('error');
        const callsAfterError = inspectImportCapacity.mock.calls.length;
        await workflow.inspectSampleBankAssignmentCapacity({ mode: 'new', sampleFormat: 'A4000_A5000_224' });
        expect(inspectImportCapacity).toHaveBeenCalledTimes(callsAfterError);
        const retryPromise = workflow.inspectSampleBankAssignmentCapacity(
            { mode: 'new', sampleFormat: 'A4000_A5000_224' },
            'A4000_A5000',
            { force: true },
        );
        expect(inspectImportCapacity).toHaveBeenCalledTimes(callsAfterError + 1);
        // Target mismatch produces error status.
        resolvers.shift()!({ target: 'A3000', allowed: true, reports: [] });
        await retryPromise;
        expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('error');

        // Two concurrent submit() calls during an in-flight forced inspection must issue only one write.
        const inFlight = workflow.inspectSampleBankAssignmentCapacity(
            { mode: 'new', sampleFormat: 'A4000_A5000_224' },
            'A4000_A5000',
            { force: true },
        );
        const s1 = workflow.submitSampleBankAssignment({
            mode: 'new',
            name: 'Layered',
            sampleFormat: 'A4000_A5000_224',
        });
        const s2 = workflow.submitSampleBankAssignment({
            mode: 'new',
            name: 'Layered',
            sampleFormat: 'A4000_A5000_224',
        });
        resolvers.shift()!({ target: 'A4000_A5000', allowed: true, reports: [] });
        await Promise.all([inFlight, s1, s2]);
        expect(startSampleBankCreation).toHaveBeenCalledTimes(1);
    });

    it('inspects existing bank assignments, skips ineligible targets, and invalidates cached capacity after write failure', async () => {
        const inspectImportCapacity = vi.fn(
            async (_sessionId, _input, policy: { target: 'A3000' | 'A4000_A5000' }) => ({
                target: policy.target,
                allowed: true,
                reports: [],
            }),
        );
        let failWriteOnce = true;
        const startSampleBankAssignment = vi.fn(async () => {
            if (failWriteOnce) {
                failWriteOnce = false;
                throw new Error('Revision conflict');
            }
            return { jobId: 2, status: 'queued' };
        });
        const eligibleBank = sample('Target Bank', 'A3000_188');
        eligibleBank.objectType = 'SBAC';
        eligibleBank.object.objectType = 'SBAC';
        eligibleBank.object.categoryName = 'SBAC';
        const alreadyMemberBank = sample('Already Here', 'A3000_188');
        alreadyMemberBank.objectType = 'SBAC';
        alreadyMemberBank.object.objectType = 'SBAC';
        alreadyMemberBank.object.categoryName = 'SBAC';
        const s1 = sample('S1', 'A3000_188');
        const workflow = new MutationWorkflow({
            transport: {
                inspectImportCapacity,
                startSampleBankCreation: vi.fn(),
                startSampleBankAssignment,
            } as unknown as ImageTransport,
            jobs: {
                run: async (start: () => Promise<unknown>) => {
                    await start();
                    return { status: 'completed' };
                },
            } as never,
            catalog: {
                sampleBanks: [eligibleBank, alreadyMemberBank],
                programs: [],
                relationships: [],
                membersForBank: (id: string) => (id === alreadyMemberBank.objectId ? [s1] : []),
                selectedBankId: '',
                inspectorObjectId: '',
                editorObjectIds: { 'sample-banks': '' },
            } as never,
            audition: { invalidateSession: vi.fn().mockResolvedValue(undefined) } as never,
            sessionId: () => 7,
            imageOpen: () => true,
            workspaceView: () => 'samples',
            setWorkspaceView: vi.fn(),
            clearSelection: vi.fn(),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            reportTiming: vi.fn(),
            preferredASeriesGeneration: () => 'A4000_A5000',
        });
        workflow.setCapabilities({
            volumeMutationsAvailable: true,
            partitionMutationsAvailable: true,
            objectRenameAvailable: true,
        });

        workflow.requestSampleBankAssignment([s1]);
        await vi.waitFor(() => expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('ready'));

        // Selecting a bank with movedSampleCount === 0 skips inspection and resets capacity state to idle.
        const callsBeforeIneligible = inspectImportCapacity.mock.calls.length;
        await workflow.inspectSampleBankAssignmentCapacity({
            mode: 'existing',
            bankObjectId: alreadyMemberBank.objectId,
        });
        expect(inspectImportCapacity).toHaveBeenCalledTimes(callsBeforeIneligible);
        expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('idle');
        expect(workflow.sampleBankAssignmentRequest?.capacityAdmission).toBeNull();

        // Eligible existing bank sends SAMPLE_BANK_ASSIGN.
        await workflow.inspectSampleBankAssignmentCapacity({ mode: 'existing', bankObjectId: eligibleBank.objectId });
        expect(inspectImportCapacity).toHaveBeenLastCalledWith(
            7,
            {
                kind: 'SAMPLE_BANK_ASSIGN',
                assignment: {
                    partitionIndex: 0,
                    volumeName: 'Samples',
                    sampleBankName: 'Target Bank',
                    sampleNames: ['S1'],
                },
            },
            { target: 'A4000_A5000' },
        );

        // Write failure invalidates cached capacity state so the next submit re-inspects before writing.
        await workflow.submitSampleBankAssignment({ mode: 'existing', bankObjectId: eligibleBank.objectId });
        expect(workflow.sampleBankAssignmentRequest?.error).toBe('Revision conflict');
        expect(workflow.sampleBankAssignmentRequest?.capacityStatus).toBe('idle');
        expect(workflow.sampleBankAssignmentRequest?.capacityAdmission).toBeNull();
        expect(workflow.sampleBankAssignmentRequest?.capacityKey).toBe('');

        const callsBeforeRetrySubmit = inspectImportCapacity.mock.calls.length;
        await workflow.submitSampleBankAssignment({ mode: 'existing', bankObjectId: eligibleBank.objectId });
        expect(inspectImportCapacity).toHaveBeenCalledTimes(callsBeforeRetrySubmit + 1);
        expect(startSampleBankAssignment).toHaveBeenCalledTimes(2);
        expect(workflow.sampleBankAssignmentRequest).toBeNull();
    });
});
