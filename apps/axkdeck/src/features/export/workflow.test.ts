import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { ImageTransport } from '../../lib/transport';
import { ExportWorkflow } from './workflow.svelte';

vi.mock('../../lib/nativeDirectoryExports', () => ({
    selectLocalDirectoryExportDestination: vi.fn(),
    saveRetainedDirectoryExport: vi.fn(),
    cancelRetainedDirectoryExport: vi.fn(),
}));

vi.mock('../../lib/nativePackages', () => ({
    selectLocalPackageDestination: vi.fn(),
    saveRetainedPackage: vi.fn(),
}));

vi.mock('../../lib/nativeExportReveal', () => ({
    revealLocalExport: vi.fn(),
    releaseLocalExportReveal: vi.fn(),
}));

import { cancelRetainedDirectoryExport, saveRetainedDirectoryExport } from '../../lib/nativeDirectoryExports';
import { releaseLocalExportReveal, revealLocalExport } from '../../lib/nativeExportReveal';
import { saveRetainedPackage } from '../../lib/nativePackages';

describe('ExportWorkflow', () => {
    beforeEach(() => {
        vi.clearAllMocks();
        vi.mocked(revealLocalExport).mockResolvedValue(undefined);
        vi.mocked(releaseLocalExportReveal).mockResolvedValue(undefined);
        vi.mocked(cancelRetainedDirectoryExport).mockResolvedValue(undefined);
    });
    it('reports nonfatal package preservation warnings after export', async () => {
        const setStatus = vi.fn();
        const run = vi.fn().mockImplementation(async (begin: () => Promise<unknown>) => {
            await begin();
            return {
                status: 'completed',
                result: {
                    imageId: 'image-one',
                    revision: 4,
                    sourceMediaKind: 'A3K_ARCHIVE',
                    schemaVersion: '1.0',
                    packageId: 'package-one',
                    packageKind: 'VOLUME',
                    requiredExtension: '.axkvol',
                    destination: 'WORKSPACE',
                    output: { rootId: 'workspace', relativePath: 'A3000.axkvol' },
                    download: null,
                    roots: [],
                    objects: [],
                    relationships: [],
                    relationshipCount: 0,
                    totalPayloadBytes: 4096,
                    payloadsVerified: true,
                    valid: true,
                    sizeBytes: 8192,
                    issues: [
                        {
                            code: 'SEQUENCE_PAYLOAD_PRESERVED_OPAQUE',
                            message: "Sequence 'Demo' was preserved byte-for-byte; sampler playability is not verified",
                            fatal: false,
                        },
                    ],
                },
            };
        });
        const workflow = new ExportWorkflow({
            transport: {
                startImagePackageExport: vi.fn().mockResolvedValue({ status: 'queued' }),
                deleteRetainedPackage: vi.fn(),
            } as unknown as ImageTransport,
            jobs: { run } as never,
            picker: {} as never,
            isDesktop: false,
            sessionId: () => 12,
            imageLocation: () => null,
            setStatus,
            requestCompanionDisks: vi.fn(),
        });
        workflow.requestPackage([
            {
                kind: 'VOLUME',
                contentId: 'volume-a3000',
                name: 'A3000',
                partitionIndex: 0,
                volumeName: 'A3000',
                typeLabel: 'Volume',
            },
        ]);

        await workflow.runPackage({
            kind: 'WORKSPACE',
            output: { rootId: 'workspace', relativePath: 'A3000.axkvol' },
            overwrite: false,
        });

        expect(setStatus).toHaveBeenLastCalledWith(
            "Exported A3000; warning: Sequence 'Demo' was preserved byte-for-byte; sampler playability is not verified",
        );
        expect(workflow.packageRequest?.busy).toBe(false);
        expect(workflow.packageRequest?.completion?.headline).toBe('Package exported');
        expect(workflow.packageRequest?.completion?.warnings).toEqual([
            "Sequence 'Demo' was preserved byte-for-byte; sampler playability is not verified",
        ]);
        workflow.closePackage();
        expect(workflow.packageRequest).toBeNull();
    });

    it('surfaces non-fatal audio inspection warnings, reveals folder, and releases token on cancelAudio', async () => {
        vi.mocked(saveRetainedDirectoryExport).mockResolvedValueOnce({ revealToken: 'reveal-audio-1' });
        const run = vi.fn().mockImplementation(async (begin: () => Promise<unknown>) => {
            await begin();
            return {
                status: 'completed',
                result: {
                    imageId: 'image-one',
                    revision: 4,
                    format: 'SFZ',
                    destination: 'DOWNLOAD',
                    output: null,
                    download: {
                        archiveId: 'audio-dl-1',
                        filename: 'Piano.tar',
                        sizeBytes: 4096,
                        expiresInSeconds: 300,
                        contentPath: '/api/v1/downloads/audio-dl-1/content',
                    },
                    fileCount: 6,
                },
            };
        });
        const workflow = new ExportWorkflow({
            transport: {
                inspectImageAudioExport: vi.fn().mockResolvedValue({
                    imageId: 'image-one',
                    revision: 4,
                    selectionMode: 'DEPENDENCY_CLOSURE',
                    sfzEligible: true,
                    programCount: 1,
                    sampleBankCount: 0,
                    sampleCount: 4,
                    waveDataCount: 4,
                    defaultDirectoryName: 'Piano',
                    issues: [
                        {
                            code: 'unconfirmed_relationship_excluded',
                            relationshipType: 'PROG_ASSIGNMENT_TO_SAMPLE',
                            message: 'Excluded unconfirmed row',
                            fatal: false,
                        },
                    ],
                }),
                startImageAudioExport: vi.fn().mockResolvedValue({ jobId: 21, status: 'running' }),
                deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run, cancel: vi.fn() } as never,
            picker: {} as never,
            isDesktop: true,
            sessionId: () => 12,
            imageLocation: () => null,
            setStatus: vi.fn(),
            requestCompanionDisks: vi.fn(),
        });

        await workflow.requestAudio([
            {
                kind: 'PROGRAM',
                objectId: 'prog-1',
                name: 'Piano',
                partitionIndex: 0,
                partitionName: 'Partition 1',
                volumeName: 'Grand',
                typeLabel: 'Program',
            },
        ]);
        await workflow.runAudio({ kind: 'DOWNLOAD', directoryName: 'Piano' }, 'SFZ', { candidateId: 'audio-cand-1' });

        expect(workflow.audioRequest?.completion?.headline).toBe('SFZ export saved');
        expect(workflow.audioRequest?.completion?.warnings).toEqual([
            '1 unconfirmed Program assignment was excluded from SFZ export.',
        ]);
        expect(workflow.audioRequest?.completion?.revealToken).toBe('reveal-audio-1');

        await workflow.revealAudio();
        expect(revealLocalExport).toHaveBeenCalledWith('reveal-audio-1');

        workflow.cancelAudio();
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-audio-1');
        expect(workflow.audioRequest).toBeNull();
    });

    it('cancels local directory extraction during audio saving without transitioning to completed', async () => {
        let rejectSave!: (reason?: unknown) => void;
        vi.mocked(saveRetainedDirectoryExport).mockImplementationOnce(
            () =>
                new Promise((_resolve, reject) => {
                    rejectSave = reject;
                }),
        );
        const setStatus = vi.fn();
        const run = vi.fn().mockImplementation(async (begin: () => Promise<unknown>, _p, onStarted) => {
            const job = await begin();
            await onStarted?.(job);
            return {
                status: 'completed',
                result: {
                    imageId: 'image-one',
                    revision: 4,
                    format: 'WAV',
                    destination: 'DOWNLOAD',
                    output: null,
                    download: {
                        archiveId: 'audio-dl-2',
                        filename: 'Kick.tar',
                        sizeBytes: 2048,
                        expiresInSeconds: 300,
                        contentPath: '/api/v1/downloads/audio-dl-2/content',
                    },
                    fileCount: 1,
                },
            };
        });
        const workflow = new ExportWorkflow({
            transport: {
                inspectImageAudioExport: vi.fn().mockResolvedValue({
                    imageId: 'image-one',
                    revision: 4,
                    selectionMode: 'SELECTED_AUDIO_OBJECTS',
                    sfzEligible: false,
                    programCount: 0,
                    sampleBankCount: 0,
                    sampleCount: 1,
                    waveDataCount: 1,
                    defaultDirectoryName: 'Kick',
                    issues: [],
                }),
                startImageAudioExport: vi.fn().mockResolvedValue({ jobId: 22, status: 'running' }),
                deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run, cancel: vi.fn() } as never,
            picker: {} as never,
            isDesktop: true,
            sessionId: () => 12,
            imageLocation: () => null,
            setStatus,
            requestCompanionDisks: vi.fn(),
        });

        await workflow.requestWav([
            {
                kind: 'SBNK',
                objectId: 'sbnk-1',
                name: 'Kick',
                partitionIndex: 0,
                partitionName: 'Partition 1',
                volumeName: 'Drums',
                typeLabel: 'Sample',
            },
        ]);
        const pending = workflow.runAudio({ kind: 'DOWNLOAD', directoryName: 'Kick' }, 'WAV', {
            candidateId: 'audio-cand-cancel',
        });
        await vi.waitFor(() => expect(saveRetainedDirectoryExport).toHaveBeenCalledOnce());
        workflow.cancelAudio();
        expect(cancelRetainedDirectoryExport).toHaveBeenCalledWith('audio-cand-cancel');
        rejectSave(new Error('Directory export cancelled'));
        await pending;
        expect(workflow.audioRequest).toBeNull();
        expect(setStatus).toHaveBeenLastCalledWith('Audio export cancelled');
    });

    it('completes local sequence and package exports with reveal tokens and releases them on dispose', async () => {
        vi.mocked(saveRetainedPackage).mockResolvedValueOnce({ revealToken: 'reveal-pkg-1' });
        vi.mocked(saveRetainedDirectoryExport).mockResolvedValueOnce({ revealToken: 'reveal-seq-1' });
        const run = vi.fn().mockImplementation(async (begin: () => Promise<unknown>) => {
            const job = (await begin()) as { kind: string };
            if (job.kind === 'package') {
                return {
                    status: 'completed',
                    result: {
                        imageId: 'image-one',
                        revision: 4,
                        sourceMediaKind: 'A4K_ARCHIVE',
                        schemaVersion: '1.0',
                        packageId: 'pkg-1',
                        packageKind: 'SAMPLE',
                        requiredExtension: '.axkpkg',
                        destination: 'DOWNLOAD',
                        output: null,
                        download: {
                            archiveId: 'pkg-dl-1',
                            filename: 'Kick.axkpkg',
                            sizeBytes: 1024,
                            expiresInSeconds: 300,
                            contentPath: '/api/v1/downloads/pkg-dl-1/content',
                        },
                        roots: [],
                        objects: [],
                        relationships: [],
                        relationshipCount: 0,
                        totalPayloadBytes: 512,
                        payloadsVerified: true,
                        valid: true,
                        sizeBytes: 1024,
                        issues: [],
                    },
                };
            }
            return {
                status: 'completed',
                result: {
                    imageId: 'image-one',
                    revision: 4,
                    destination: 'DOWNLOAD',
                    output: null,
                    download: {
                        archiveId: 'seq-dl-1',
                        filename: 'Demo.tar',
                        sizeBytes: 512,
                        expiresInSeconds: 300,
                        contentPath: '/api/v1/downloads/seq-dl-1/content',
                    },
                    fileCount: 1,
                },
            };
        });
        const workflow = new ExportWorkflow({
            transport: {
                startImagePackageExport: vi.fn().mockResolvedValue({ kind: 'package' }),
                startImageSequenceExport: vi.fn().mockResolvedValue({ kind: 'sequence', jobId: 33 }),
                deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run, cancel: vi.fn() } as never,
            picker: {} as never,
            isDesktop: true,
            sessionId: () => 12,
            imageLocation: () => null,
            setStatus: vi.fn(),
            requestCompanionDisks: vi.fn(),
        });

        workflow.requestPackage([
            {
                kind: 'SBNK',
                objectId: 'sbnk-1',
                name: 'Kick',
                partitionIndex: 0,
                partitionName: 'Partition 1',
                volumeName: 'Drums',
                typeLabel: 'Sample',
            },
        ]);
        await workflow.runPackage({ kind: 'DOWNLOAD', filename: 'Kick.axkpkg' }, { candidateId: 'pkg-cand-1' });
        expect(workflow.packageRequest?.completion?.revealKind).toBe('file');
        expect(workflow.packageRequest?.completion?.revealToken).toBe('reveal-pkg-1');

        workflow.requestSequence([
            {
                kind: 'SEQU',
                objectId: 'sequ-1',
                name: 'Demo',
                partitionIndex: 0,
                partitionName: 'Partition 1',
                volumeName: 'Songs',
                typeLabel: 'Sequence',
            },
        ]);
        await workflow.runSequence({ kind: 'DOWNLOAD', directoryName: 'Demo' }, { candidateId: 'seq-cand-1' });
        expect(workflow.sequenceRequest?.completion?.revealKind).toBe('directory');
        expect(workflow.sequenceRequest?.completion?.revealToken).toBe('reveal-seq-1');

        workflow.dispose();
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-pkg-1');
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-seq-1');
    });
});
