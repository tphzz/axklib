import { beforeEach, describe, expect, it, vi } from 'vitest';

import type { ConvertWithMossExportResult, ConvertWithMossFormatDescriptor } from '../../lib/convertWithMoss';
import type { ImageTransport, JobState } from '../../lib/transport';
import type { DiskTreeItem, PackageExportObject } from '../../lib/types';
import { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import { ConvertWithMossExportWorkflow } from './convertWithMossWorkflow.svelte';

vi.mock('../../lib/nativeDirectoryExports', () => ({
    selectLocalDirectoryExportDestination: vi.fn(),
    saveRetainedDirectoryExport: vi.fn(),
    cancelRetainedDirectoryExport: vi.fn(),
}));

vi.mock('../../lib/nativeExportReveal', () => ({
    revealLocalExport: vi.fn(),
    releaseLocalExportReveal: vi.fn(),
}));

import {
    cancelRetainedDirectoryExport,
    saveRetainedDirectoryExport,
    selectLocalDirectoryExportDestination,
} from '../../lib/nativeDirectoryExports';
import { releaseLocalExportReveal, revealLocalExport } from '../../lib/nativeExportReveal';

const sfzFormat: ConvertWithMossFormatDescriptor = {
    id: 'sfz',
    label: 'SFZ',
    group: 'Open Standards',
};

const volumeItem = {
    id: 'vol-1',
    kind: 'volume',
    name: 'Warm Strings',
    partitionIndex: 0,
} as DiskTreeItem;

const sampleObject: PackageExportObject = {
    kind: 'SBNK',
    objectId: 'sbnk-1',
    name: 'Piano Bank',
    typeLabel: 'Sample Bank',
    partitionIndex: 0,
    partitionName: 'Partition 1',
    volumeName: 'Warm Strings',
};

describe('ConvertWithMossExportWorkflow', () => {
    beforeEach(() => {
        vi.clearAllMocks();
        vi.mocked(saveRetainedDirectoryExport).mockResolvedValue({
            revealToken: 'reveal-cwm-default',
        });
        vi.mocked(cancelRetainedDirectoryExport).mockResolvedValue(undefined);
    });

    it('exports on desktop-local via native folder picker, extracts retained archive, and cleans up retained download', async () => {
        const exportResult: ConvertWithMossExportResult = {
            destinationFormat: 'sfz',
            destination: 'DOWNLOAD',
            output: null,
            download: {
                archiveId: 'pkg-1',
                filename: 'Warm Strings.tar',
                sizeBytes: 12345,
                expiresInSeconds: 600,
                contentPath: '/api/v1/downloads/pkg-1',
            },
            fileCount: 7,
            imageId: 'image-5',
            revision: 2,
            warnings: ['Clipped notes below MIDI 21'],
        };
        const transport = {
            connectionMode: 'local',
            startImageConvertWithMossExport: vi.fn().mockResolvedValue({
                jobId: 41,
                operation: 'convert_with_moss.export',
                status: 'running',
            }),
            deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start, onProgress, onStarted) => {
                const job = await start();
                await onStarted?.(job);
                onProgress?.({ ...job, progress: { completed: 55, total: 100, label: 'Writing SFZ files' } });
                return { ...job, status: 'completed', result: exportResult };
            }),
            cancel: vi.fn().mockResolvedValue(undefined),
        } as unknown as JobController;
        const setStatus = vi.fn();

        vi.mocked(selectLocalDirectoryExportDestination).mockResolvedValueOnce({
            candidateId: 'dir-cand-1',
            directoryName: 'Warm Strings',
        });

        const workflow = new ConvertWithMossExportWorkflow({
            transport,
            jobs,
            picker: new PickerController(() => undefined),
            isDesktop: true,
            session: () => ({ sessionId: 5, documentId: 'doc-1', revision: 2 }),
            setStatus,
        });

        vi.mocked(saveRetainedDirectoryExport).mockResolvedValueOnce({ revealToken: 'reveal-cwm-1' });
        await workflow.startForTreeItem(sfzFormat, volumeItem);

        expect(selectLocalDirectoryExportDestination).toHaveBeenCalledWith('Warm Strings', 'ConvertWithMoss');
        expect(transport.startImageConvertWithMossExport).toHaveBeenCalledWith(
            5,
            'sfz',
            [{ kind: 'VOLUME', contentId: 'vol-1' }],
            { kind: 'DOWNLOAD', directoryName: 'Warm Strings' },
        );
        expect(saveRetainedDirectoryExport).toHaveBeenCalledWith('dir-cand-1', '/api/v1/downloads/pkg-1', 12345);
        expect(transport.deleteRetainedPackage).toHaveBeenCalledWith(exportResult.download);
        expect(workflow.request?.phase).toBe('completed');
        expect(workflow.request?.completion?.warnings).toEqual(['Clipped notes below MIDI 21']);
        expect(workflow.request?.completion?.revealToken).toBe('reveal-cwm-1');
        expect(workflow.request?.completion?.revealKind).toBe('directory');
        expect(setStatus).toHaveBeenLastCalledWith('Exported 7 files to SFZ');
        vi.mocked(revealLocalExport).mockResolvedValueOnce(undefined);
        await workflow.reveal();
        expect(revealLocalExport).toHaveBeenCalledWith('reveal-cwm-1');
        vi.mocked(releaseLocalExportReveal).mockResolvedValueOnce(undefined);
        await workflow.cancel();
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-cwm-1');
        expect(workflow.request).toBeNull();
    });

    it('pauses on destination chooser for desktop-remote and writes directly to chosen server workspace', async () => {
        const exportResult: ConvertWithMossExportResult = {
            destinationFormat: 'sfz',
            destination: 'WORKSPACE',
            output: { rootId: 'ws-1', relativePath: 'exports/Piano Bank' },
            download: null,
            fileCount: 1,
            imageId: 'image-5',
            revision: 2,
            warnings: [],
        };
        const transport = {
            connectionMode: 'remote',
            startImageConvertWithMossExport: vi.fn().mockResolvedValue({
                jobId: 42,
                operation: 'convert_with_moss.export',
                status: 'running',
            }),
            deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start) => ({ ...(await start()), status: 'completed', result: exportResult })),
            cancel: vi.fn(),
        } as unknown as JobController;
        const picker = new PickerController((req) => {
            if (req) {
                picker.finish({
                    kind: 'server-directory',
                    displayName: 'exports/Piano Bank',
                    reference: { rootId: 'ws-1', relativePath: 'exports/Piano Bank' },
                });
            }
        });
        const setStatus = vi.fn();

        const workflow = new ConvertWithMossExportWorkflow({
            transport,
            jobs,
            picker,
            isDesktop: true,
            session: () => ({ sessionId: 5, documentId: 'doc-1', revision: 2 }),
            setStatus,
        });

        await workflow.startForObjects(sfzFormat, [sampleObject]);
        expect(workflow.request?.phase).toBe('choosing-destination');

        await workflow.chooseWorkspace();
        expect(transport.startImageConvertWithMossExport).toHaveBeenCalledWith(
            5,
            'sfz',
            [{ kind: 'SBNK', objectId: 'sbnk-1' }],
            { kind: 'WORKSPACE', output: { rootId: 'ws-1', relativePath: 'exports/Piano Bank' }, overwrite: false },
        );
        expect(workflow.request?.phase).toBe('completed');
        expect(workflow.request?.completion?.revealToken).toBeNull();
        expect(setStatus).toHaveBeenLastCalledWith('Exported 1 file to SFZ');
        await workflow.cancel();
        expect(workflow.request).toBeNull();
    });

    it('cleans up native candidate on failure and exposes error recovery state', async () => {
        const transport = {
            connectionMode: 'local',
            startImageConvertWithMossExport: vi.fn().mockResolvedValue({
                jobId: 43,
                operation: 'convert_with_moss.export',
                status: 'running',
            }),
            deleteRetainedPackage: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start, onProgress): Promise<JobState> => {
                const job = await start();
                onProgress?.({
                    ...job,
                    outputLines: [{ lineNumber: 1, stream: 'STDOUT', text: '[axklib] Running ConvertWithMoss' }],
                });
                return {
                    ...job,
                    status: 'failed',
                    error: 'Disk full during ConvertWithMoss export',
                    output: {
                        lines: [
                            { lineNumber: 1, stream: 'STDOUT', text: '[axklib] Running ConvertWithMoss' },
                            { lineNumber: 2, stream: 'STDERR', text: 'No space left on device' },
                        ],
                        totalLineCount: 2,
                        truncated: false,
                    },
                };
            }),
            cancel: vi.fn(),
        } as unknown as JobController;

        vi.mocked(selectLocalDirectoryExportDestination).mockResolvedValueOnce({
            candidateId: 'dir-cand-fail',
            directoryName: 'Warm Strings',
        });

        const workflow = new ConvertWithMossExportWorkflow({
            transport,
            jobs,
            picker: new PickerController(() => undefined),
            isDesktop: true,
            session: () => ({ sessionId: 5, documentId: 'doc-1', revision: 2 }),
            setStatus: vi.fn(),
        });

        await workflow.startForTreeItem(sfzFormat, volumeItem);
        expect(cancelRetainedDirectoryExport).toHaveBeenCalledWith('dir-cand-fail');
        expect(workflow.request?.phase).toBe('error');
        expect(workflow.request?.error).toContain('Disk full during ConvertWithMoss export');
        expect(workflow.request?.consoleLines.map((line) => line.text)).toEqual([
            '[axklib] Running ConvertWithMoss',
            'No space left on device',
        ]);
    });
});
