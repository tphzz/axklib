import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { ImageTransport } from '../../lib/transport';
import { MediaExportWorkflow } from './mediaWorkflow.svelte';

vi.mock('../../lib/nativeMediaExports', () => ({
    selectLocalMediaDestination: vi.fn(),
    saveRetainedMedia: vi.fn(),
}));

vi.mock('../../lib/nativeExportReveal', () => ({
    revealLocalExport: vi.fn(),
    releaseLocalExportReveal: vi.fn(),
}));

import { releaseLocalExportReveal, revealLocalExport } from '../../lib/nativeExportReveal';
import { saveRetainedMedia, selectLocalMediaDestination } from '../../lib/nativeMediaExports';

describe('MediaExportWorkflow', () => {
    beforeEach(() => {
        vi.clearAllMocks();
        vi.mocked(revealLocalExport).mockResolvedValue(undefined);
        vi.mocked(releaseLocalExportReveal).mockResolvedValue(undefined);
    });
    it('inspects partitions as CD-ROMs and stable volume directory IDs as floppies', async () => {
        const inspectImageMediaConversion = vi.fn().mockImplementation(async (_sessionId, selection) => ({
            imageId: 'image-one',
            revision: 1,
            format: selection.format,
            scope: selection.format === 'ISO9660' ? 'PARTITION' : 'VOLUME',
            artifactKind: 'IMAGE',
            outputExtension: selection.format === 'ISO9660' ? '.iso' : '.ima',
            floppyImageCount: selection.format === 'ISO9660' ? 0 : 1,
            partitionIndex: selection.partitionIndex,
            partitionName: 'PARTITION 1',
            canExport: true,
            objectCount: 1,
            payloadBytes: 128,
            projectedOutputBytes: 1_474_560,
            capacityBytes: 1_457_664,
            volumes: [],
            issues: [],
            defaultFilename: selection.format === 'ISO9660' ? 'disk_p00_PARTITION_1.iso' : 'disk_p00_KIT.ima',
        }));
        const workflow = new MediaExportWorkflow({
            transport: { inspectImageMediaConversion } as unknown as ImageTransport,
            jobs: {} as never,
            picker: {} as never,
            isDesktop: false,
            sessionId: () => 9,
            setStatus: vi.fn(),
        });

        await workflow.open({
            id: 'partition',
            name: 'PARTITION 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        });
        expect(inspectImageMediaConversion).toHaveBeenLastCalledWith(9, {
            format: 'ISO9660',
            partitionIndex: 0,
        });

        await workflow.open({
            id: 'volume',
            name: 'KIT',
            kind: 'volume',
            childCount: 1,
            partitionIndex: 0,
            volumeDirectoryId: 41,
        });
        expect(inspectImageMediaConversion).toHaveBeenLastCalledWith(9, {
            format: 'FAT12_FLOPPY',
            partitionIndex: 0,
            volumeDirectoryId: 41,
        });
        expect(workflow.request?.inspection?.defaultFilename).toBe('disk_p00_KIT.ima');
    });

    it('uses the inspected ZIP artifact for a multi-floppy workspace destination', async () => {
        const chooseLocation = vi.fn().mockResolvedValue(null);
        const workflow = new MediaExportWorkflow({
            transport: {
                inspectImageMediaConversion: vi.fn().mockResolvedValue({
                    imageId: 'image-one',
                    revision: 1,
                    format: 'FAT12_FLOPPY',
                    scope: 'VOLUME',
                    artifactKind: 'FLOPPY_DISK_SET',
                    outputExtension: '.zip',
                    floppyImageCount: 2,
                    partitionIndex: 0,
                    partitionName: 'PARTITION 1',
                    canExport: true,
                    objectCount: 335,
                    payloadBytes: 268_000,
                    projectedOutputBytes: 2_950_000,
                    capacityBytes: 47_185_920,
                    volumes: [],
                    issues: [],
                    defaultFilename: 'disk_p00_Analog_Update.zip',
                }),
            } as unknown as ImageTransport,
            jobs: {} as never,
            picker: { chooseLocation } as never,
            isDesktop: false,
            sessionId: () => 9,
            setStatus: vi.fn(),
        });

        await workflow.open({
            id: 'volume',
            name: 'Analog Update',
            kind: 'volume',
            childCount: 335,
            partitionIndex: 0,
            volumeDirectoryId: 41,
        });
        await workflow.toWorkspace();

        expect(chooseLocation).toHaveBeenCalledWith(
            'save-file',
            'Export floppy disk set',
            ['zip'],
            'disk_p00_Analog_Update.zip',
            expect.any(Object),
        );
    });

    it('tracks progress, surfaces non-blocking warnings, reveals saved media, and releases token on close', async () => {
        const setStatus = vi.fn();
        const deleteRetainedPackage = vi.fn().mockResolvedValue(undefined);
        vi.mocked(selectLocalMediaDestination).mockResolvedValueOnce({
            candidateId: 'media-cand-1',
            filename: 'disk_p00_KIT.iso',
        });
        vi.mocked(saveRetainedMedia).mockResolvedValueOnce({ revealToken: 'reveal-media-1' });
        const run = vi.fn(async (start, onProgress, onStarted) => {
            const job = await start();
            await onStarted?.(job);
            onProgress?.({ ...job, progress: { completed: 3, total: 4, label: 'Writing ISO sectors' } });
            return {
                ...job,
                status: 'completed',
                result: {
                    imageId: 'image-one',
                    revision: 1,
                    format: 'ISO9660',
                    scope: 'PARTITION',
                    artifactKind: 'IMAGE',
                    outputExtension: '.iso',
                    floppyImageCount: 0,
                    destination: 'DOWNLOAD',
                    output: null,
                    download: {
                        archiveId: 'media-dl-1',
                        filename: 'disk_p00_KIT.iso',
                        sizeBytes: 65_536,
                        expiresInSeconds: 300,
                        contentPath: '/api/v1/downloads/media-dl-1/content',
                    },
                    sizeBytes: 65_536,
                    issues: [
                        {
                            code: 'MEDIA_CONVERSION_RETAINED_DISABLED_PROGRAM_ROWS',
                            message: 'Retained 2 disabled Program rows.',
                            blocking: false,
                            measurement: null,
                        },
                    ],
                },
            };
        });
        const workflow = new MediaExportWorkflow({
            transport: {
                inspectImageMediaConversion: vi.fn().mockResolvedValue({
                    imageId: 'image-one',
                    revision: 1,
                    format: 'ISO9660',
                    scope: 'PARTITION',
                    artifactKind: 'IMAGE',
                    outputExtension: '.iso',
                    floppyImageCount: 0,
                    partitionIndex: 0,
                    partitionName: 'DRUMS',
                    canExport: true,
                    objectCount: 5,
                    payloadBytes: 2048,
                    projectedOutputBytes: 65_536,
                    capacityBytes: 700_000_000,
                    volumes: [],
                    issues: [],
                    defaultFilename: 'disk_p00_KIT.iso',
                }),
                startImageMediaConversion: vi.fn().mockResolvedValue({ jobId: 77, status: 'running' }),
                deleteRetainedPackage,
            } as unknown as ImageTransport,
            jobs: { run, cancel: vi.fn() } as never,
            picker: {} as never,
            isDesktop: true,
            sessionId: () => 9,
            setStatus,
        });

        await workflow.open({
            id: 'partition',
            name: 'DRUMS',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        });
        await workflow.toComputer();

        expect(workflow.request?.completion?.headline).toBe('CD-ROM image saved');
        expect(workflow.request?.completion?.revealKind).toBe('file');
        expect(workflow.request?.completion?.revealToken).toBe('reveal-media-1');
        expect(workflow.request?.completion?.warnings).toEqual(['Retained 2 disabled Program rows.']);
        expect(deleteRetainedPackage).toHaveBeenCalledOnce();

        vi.mocked(revealLocalExport).mockRejectedValueOnce(new Error('File manager unavailable'));
        await workflow.reveal();
        expect(workflow.request?.completion?.revealError).toContain('File manager unavailable');

        vi.mocked(revealLocalExport).mockResolvedValueOnce(undefined);
        await workflow.reveal();
        expect(workflow.request?.completion?.revealError).toBe('');

        workflow.cancel();
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-media-1');
        expect(workflow.request).toBeNull();
    });
});
