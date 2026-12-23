import { describe, expect, it, vi } from 'vitest';

import { clientUploadLocation, serverFileLocation } from './storageLocations';
import {
    HttpImportOperations,
    audioImportRequest,
    sampleBankAssignmentRequest,
    sampleBankCreationRequest,
    sequenceImportRequest,
} from './httpImportOperations';
import { HttpCapacityGate } from './httpCapacityGate';
import { fitsCapacity } from '../test/samplerCapacityFixture';

describe('audioImportRequest', () => {
    it('creates a new volume and imports its audio in one alteration manifest', () => {
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'audio/Tone.wav' });

        const result = audioImportRequest(
            { imageId: 'image-1', documentId: 'document-a-series-source-1' },
            8,
            { kind: 'CREATE_VOLUME', partitionIndex: 1, volumeName: 'Imported' },
            [
                {
                    source,
                    sampleName: 'Tone',
                    waveformNames: ['Tone Wave'],
                    rootKey: 60,
                    fineTuneCents: 0,
                    keyLow: 0,
                    keyHigh: 127,
                    velocityLow: 0,
                    velocityHigh: 127,
                    loopMode: 4,
                    loopStartFrame: 0,
                    loopLengthFrames: 0,
                    targetSampleRate: 44_100,
                },
            ],
            { sampleFormat: 'A3000_188', grouping: { kind: 'SAMPLES' } },
        );

        expect(result.manifest.inline.operations.map((operation) => operation.type)).toEqual([
            'insert_volume',
            'insert_waveform',
            'insert_sbnk',
        ]);
        expect(result.manifest.inline.operations[0]).toEqual({
            id: 'volume-audio-import',
            type: 'insert_volume',
            partition_index: 1,
            volume: { name: 'Imported', waveforms: [], samples: [] },
        });
        expect(result.inputBindings).toEqual([
            {
                manifestPath: 'audio/import-0',
                input: { fileRef: { rootId: 'workspace', relativePath: 'audio/Tone.wav' } },
            },
        ]);
    });
});

describe('sequenceImportRequest', () => {
    it('creates a new volume and imports its Sequences in one alteration manifest', () => {
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'midi/Pattern.mid' });

        const result = sequenceImportRequest(
            { imageId: 'image-1', documentId: 'document-a-series-source-1' },
            8,
            { kind: 'CREATE_VOLUME', partitionIndex: 1, volumeName: 'Imported' },
            [{ source, sequenceName: 'Pattern' }],
            'exclude',
        );

        expect(result.manifest.inline.operations).toEqual([
            {
                id: 'volume-midi-import',
                type: 'insert_volume',
                partition_index: 1,
                volume: { name: 'Imported', waveforms: [], samples: [] },
            },
            {
                id: 'sequence-0',
                type: 'insert_sequence',
                partition_index: 1,
                volume_name: 'Imported',
                sequence: {
                    name: 'Pattern',
                    midi_path: 'sequence/import-0.mid',
                    system_exclusive_policy: 'exclude',
                },
            },
        ]);
        expect(result.inputBindings).toEqual([
            {
                manifestPath: 'sequence/import-0.mid',
                input: { fileRef: { rootId: 'workspace', relativePath: 'midi/Pattern.mid' } },
            },
        ]);
    });
});

describe('sampleBankCreationRequest', () => {
    it.each([
        { sampleFormat: 'A3000_188' as const, storedFormat: 'a3000_188' },
        { sampleFormat: 'A4000_A5000_224' as const, storedFormat: 'a4000_a5000_224' },
    ])('creates an explicit $storedFormat Sample Bank without input bindings', ({ sampleFormat, storedFormat }) => {
        expect(
            sampleBankCreationRequest({ imageId: 'image-1', documentId: 'document-a-series-source-1' }, 4, {
                partitionIndex: 2,
                volumeName: 'Keys',
                sampleBankName: 'Layered Keys',
                sampleNames: ['Piano 2', 'Piano 10'],
                sampleFormat,
            }),
        ).toEqual({
            documentId: 'document-a-series-source-1',
            imageId: 'image-1',
            expectedRevision: 4,
            manifest: {
                inline: {
                    schema_version: '1.0',
                    operations: [
                        {
                            id: 'sample-bank',
                            type: 'insert_sbac',
                            partition_index: 2,
                            volume_name: 'Keys',
                            sample_bank: {
                                name: 'Layered Keys',
                                member_samples: ['Piano 2', 'Piano 10'],
                                storage_format: storedFormat,
                            },
                        },
                    ],
                },
            },
            inputBindings: [],
        });
    });
});

describe('sampleBankAssignmentRequest', () => {
    it('assigns selected Samples to one existing Sample Bank in request order', () => {
        expect(
            sampleBankAssignmentRequest({ imageId: 'image-1', documentId: 'document-a-series-source-1' }, 5, {
                partitionIndex: 2,
                volumeName: 'Keys',
                sampleBankName: 'Existing Bank',
                sampleNames: ['Piano 2', 'Piano 10'],
            }),
        ).toEqual({
            documentId: 'document-a-series-source-1',
            imageId: 'image-1',
            expectedRevision: 5,
            manifest: {
                inline: {
                    schema_version: '1.0',
                    operations: [
                        {
                            id: 'sample-bank-assignment',
                            type: 'assign_sbac_members',
                            partition_index: 2,
                            volume_name: 'Keys',
                            sample_bank_name: 'Existing Bank',
                            sample_names: ['Piano 2', 'Piano 10'],
                        },
                    ],
                },
            },
            inputBindings: [],
        });
    });
});

describe('HttpImportOperations sample bank capacity inspection and policy forwarding', () => {
    it('inspects SAMPLE_BANK_CREATE and SAMPLE_BANK_ASSIGN via images.alter.inspect and forwards explicit policy without invoking MutationCapacityWorkflow', async () => {
        const invoke = vi.fn();
        const jobs = { isJob: (value: { jobId?: number }) => typeof value?.jobId === 'number', map: (v: unknown) => v };
        const reviewer = vi.fn();
        const gate = new HttpCapacityGate({ invoke } as never, jobs as never, reviewer);
        const sessions = {
            get: () => ({
                remoteId: 'image-1',
                documentId: 'document-a-series-source-1',
                revision: 7,
                summary: { documents: [{ id: 'document-a-series-source-1' }] },
            }),
            mutations: gate,
        };
        const operations = new HttpImportOperations({ invoke } as never, jobs as never, sessions as never);

        invoke.mockResolvedValueOnce({ capacity: { ...fitsCapacity, target: 'A4000_A5000' } });
        const created = await operations.inspectCapacity(
            1,
            {
                kind: 'SAMPLE_BANK_CREATE',
                creation: {
                    partitionIndex: 0,
                    volumeName: 'test',
                    sampleBankName: '__axk_cap_0',
                    sampleFormat: 'A4000_A5000_224',
                    sampleNames: ['S1'],
                },
            },
            { target: 'A4000_A5000' },
        );
        expect(created.allowed).toBe(true);
        expect(invoke).toHaveBeenLastCalledWith(
            'images.alter.inspect',
            expect.objectContaining({
                capacityPolicy: { target: 'A4000_A5000' },
            }),
        );

        invoke.mockResolvedValueOnce({ capacity: { ...fitsCapacity, target: 'A3000' } });
        const assigned = await operations.inspectCapacity(
            1,
            {
                kind: 'SAMPLE_BANK_ASSIGN',
                assignment: {
                    partitionIndex: 0,
                    volumeName: 'test',
                    sampleBankName: 'Existing',
                    sampleNames: ['S1'],
                },
            },
            { target: 'A3000' },
        );
        expect(assigned.target).toBe('A3000');

        invoke.mockResolvedValueOnce({ jobId: 11, status: 'queued' });
        await operations.startSampleBankCreation(
            1,
            {
                partitionIndex: 0,
                volumeName: 'test',
                sampleBankName: 'foo',
                sampleFormat: 'A4000_A5000_224',
                sampleNames: ['S1'],
            },
            { target: 'A4000_A5000' },
        );
        invoke.mockResolvedValueOnce({ jobId: 12, status: 'queued' });
        await operations.startSampleBankAssignment(
            1,
            {
                partitionIndex: 0,
                volumeName: 'test',
                sampleBankName: 'Existing',
                sampleNames: ['S1'],
            },
            { target: 'A3000' },
        );
        expect(reviewer).not.toHaveBeenCalled();
        expect(invoke.mock.calls[2][1].capacityPolicy).toEqual({ target: 'A4000_A5000' });
        expect(invoke.mock.calls[3][1].capacityPolicy).toEqual({ target: 'A3000' });
    });
});
