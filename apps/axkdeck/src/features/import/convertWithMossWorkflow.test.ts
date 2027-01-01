import { beforeEach, describe, expect, it, vi } from 'vitest';

import type { ConvertWithMossFormatDescriptor, ConvertWithMossImportResult } from '../../lib/convertWithMoss';
import type { ImageTransport, JobState } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import { ConvertWithMossImportWorkflow } from './convertWithMossWorkflow.svelte';
import type { PackageBatchImportWorkflow } from './packageBatchWorkflow.svelte';

vi.mock('../../lib/nativeConvertWithMoss', () => ({
    selectLocalConvertWithMossImportFiles: vi.fn(),
    selectLocalConvertWithMossImportFolder: vi.fn(),
    startLocalConvertWithMossImport: vi.fn(),
}));

import {
    selectLocalConvertWithMossImportFiles,
    selectLocalConvertWithMossImportFolder,
    startLocalConvertWithMossImport,
} from '../../lib/nativeConvertWithMoss';

const sf2Format: ConvertWithMossFormatDescriptor = {
    id: 'sf2',
    label: 'SoundFont 2',
    group: 'Open Standards',
};

const partitionItem = {
    id: 'partition-1',
    kind: 'partition',
    name: 'Partition 1',
    partitionIndex: 0,
} as DiskTreeItem;

const sampleResult: ConvertWithMossImportResult = {
    stagedImportId: 'staged-cwm-1',
    expiresInSeconds: 1800,
    sourceFormat: 'sf2',
    libraryName: 'Piano Lib',
    volumes: [
        {
            stagedItemId: 'vol-1',
            sourceImageIndex: 0,
            sourceFilename: 'Piano Lib.hds',
            packageKind: 'VOLUME',
            rootKind: 'VOLUME',
            displayName: 'Grand Piano',
            sourceVolumeName: 'Grand Piano',
            parentVolumeItemId: null,
            objectCount: 14,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 6, waveData: 6, sequences: 0 },
            totalPayloadBytes: 65536,
            valid: true,
            issues: [],
        },
    ],
    items: [
        {
            stagedItemId: 'prog-1',
            sourceImageIndex: 0,
            sourceFilename: 'Piano Lib.hds',
            packageKind: 'PROGRAM',
            rootKind: 'PROG',
            displayName: 'Grand Piano 1',
            sourceVolumeName: 'Grand Piano',
            parentVolumeItemId: 'vol-1',
            objectCount: 14,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 6, waveData: 6, sequences: 0 },
            totalPayloadBytes: 65536,
            valid: true,
            issues: [],
        },
    ],
    warnings: ['Rounded 1 loop boundary'],
};

describe('ConvertWithMossImportWorkflow', () => {
    beforeEach(() => {
        vi.clearAllMocks();
    });

    it('runs desktop-local native picker, adopts server job, tracks progress, and hands off into PackageBatchImportWorkflow', async () => {
        const adoptedJob: JobState = { jobId: 77, kind: 'convert_with_moss.import', status: 'running' };
        const transport = {
            connectionMode: 'local',
            adoptServerJob: vi.fn().mockReturnValue(adoptedJob),
            startConvertWithMossImport: vi.fn(),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;

        const jobs = {
            run: vi.fn(async (start, onProgress, onStarted) => {
                const started = await start();
                await onStarted?.(started);
                onProgress?.({
                    ...started,
                    progress: { completed: 50, total: 100, label: 'Converting GrandPiano.sf2' },
                    outputLines: [{ lineNumber: 1, stream: 'STDOUT', text: 'Analyzing: GrandPiano.sf2' }],
                });
                return { ...started, status: 'completed', result: sampleResult };
            }),
            cancel: vi.fn().mockResolvedValue(undefined),
        } as unknown as JobController;

        const openStagedConvertWithMoss = vi.fn();
        const packageBatchImport = { openStagedConvertWithMoss } as unknown as PackageBatchImportWorkflow;
        const setStatus = vi.fn();
        const picker = new PickerController(() => undefined);

        vi.mocked(selectLocalConvertWithMossImportFiles).mockResolvedValueOnce({
            candidateId: 'cand-1',
            displayName: 'GrandPiano.sf2',
            isDirectory: false,
            entryCount: 1,
        });
        vi.mocked(startLocalConvertWithMossImport).mockResolvedValueOnce({ jobId: 'job-cwm-1' });

        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker,
            packageBatchImport,
            isDesktop: true,
            setStatus,
        });

        workflow.open(sf2Format, partitionItem, 'HD00.hds · Partition 1');
        expect(workflow.hasSource()).toBe(false);

        await workflow.chooseFiles();
        expect(workflow.hasSource()).toBe(true);
        expect(workflow.selectedSourceLabel()).toBe('GrandPiano.sf2');
        expect(workflow.request?.libraryName).toBe('GrandPiano');
        expect(workflow.request?.libraryNameAutoFilled).toBe(true);

        workflow.setSampleOutput('EFFECT1');
        workflow.setLibraryName('Piano Lib');
        expect(workflow.request?.libraryNameAutoFilled).toBe(false);
        await workflow.start();

        expect(startLocalConvertWithMossImport).toHaveBeenCalledWith({
            candidateId: 'cand-1',
            sourceFormat: 'sf2',
            sampleOutput: 'EFFECT1',
            libraryName: 'Piano Lib',
        });
        expect(transport.adoptServerJob).toHaveBeenCalledWith('job-cwm-1', 'convert_with_moss.import');
        expect(workflow.request).toBeNull();
        expect(openStagedConvertWithMoss).toHaveBeenCalledWith({
            stagedImportId: 'staged-cwm-1',
            sourceFormatLabel: 'SoundFont 2',
            libraryName: 'Piano Lib',
            volumes: sampleResult.volumes,
            items: sampleResult.items,
            warnings: ['Rounded 1 loop boundary'],
            target: partitionItem,
        });
    });

    it('uses workspace picker and HTTP startConvertWithMossImport on remote/browser sessions', async () => {
        const startedJob: JobState = { jobId: 88, kind: 'convert_with_moss.import', status: 'running' };
        const transport = {
            connectionMode: 'remote',
            startConvertWithMossImport: vi.fn().mockResolvedValue(startedJob),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start) => {
                const job = await start();
                return { ...job, status: 'completed', result: sampleResult };
            }),
            cancel: vi.fn(),
        } as unknown as JobController;
        const openStagedConvertWithMoss = vi.fn();
        const picker = new PickerController((req) => {
            if (req) {
                picker.finish({
                    kind: 'server-directory',
                    displayName: 'SF2 Folder',
                    reference: { rootId: 'ws-1', relativePath: 'libs/sf2' },
                });
            }
        });

        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker,
            packageBatchImport: { openStagedConvertWithMoss } as unknown as PackageBatchImportWorkflow,
            isDesktop: false,
            setStatus: vi.fn(),
        });

        workflow.open(sf2Format, null, 'HD00.hds');
        await workflow.chooseFolder();
        expect(workflow.selectedSourceLabel()).toBe('SF2 Folder (folder)');

        await workflow.start();
        expect(transport.startConvertWithMossImport).toHaveBeenCalledWith({
            sourceFormat: 'sf2',
            source: { kind: 'WORKSPACE_DIRECTORY', directoryRef: { rootId: 'ws-1', relativePath: 'libs/sf2' } },
            sampleOutput: 'STEREO',
            libraryName: 'SF2 Folder',
        });
        expect(openStagedConvertWithMoss).toHaveBeenCalledOnce();
    });

    it('retains selection on failure and cancels immediately if cancelled before jobId arrives', async () => {
        let resolveStart: (job: JobState) => void = () => undefined;
        const transport = {
            connectionMode: 'local',
            adoptServerJob: vi.fn(),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start, _onProgress, onStarted) => {
                const job = await start();
                await onStarted?.(job);
                return { ...job, status: 'cancelled' };
            }),
            cancel: vi.fn().mockResolvedValue(undefined),
        } as unknown as JobController;

        vi.mocked(selectLocalConvertWithMossImportFolder).mockResolvedValueOnce({
            candidateId: 'cand-folder',
            displayName: 'Pads',
            isDirectory: true,
            entryCount: 3,
        });
        vi.mocked(startLocalConvertWithMossImport).mockImplementationOnce(
            () =>
                new Promise((resolve) => {
                    resolveStart = () => resolve({ jobId: 'job-late-1' });
                }),
        );
        vi.mocked(transport.adoptServerJob).mockReturnValue({
            jobId: 91,
            kind: 'convert_with_moss.import',
            status: 'running',
        });

        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker: new PickerController(() => undefined),
            packageBatchImport: { openStagedConvertWithMoss: vi.fn() } as unknown as PackageBatchImportWorkflow,
            isDesktop: true,
            setStatus: vi.fn(),
        });

        workflow.open(sf2Format, partitionItem, 'HD00.hds · Partition 1');
        await workflow.chooseFolder();

        const runPromise = workflow.start();
        expect(workflow.request?.phase).toBe('running');
        expect(workflow.request?.jobId).toBeNull();

        await workflow.cancel();
        expect(workflow.request?.cancelling).toBe(true);
        resolveStart({ jobId: 91, kind: 'convert_with_moss.import', status: 'running' });
        await runPromise;

        expect(jobs.cancel).toHaveBeenCalledWith(91);
        expect(workflow.request).toBeNull();
    });

    it('releases staged import automatically if a stale job finishes after dispose', async () => {
        let finishJob: (state: JobState) => void = () => undefined;
        const transport = {
            connectionMode: 'remote',
            startConvertWithMossImport: vi.fn().mockResolvedValue({
                jobId: 99,
                operation: 'convert_with_moss.import',
                status: 'running',
            }),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(
                () =>
                    new Promise<JobState>((resolve) => {
                        finishJob = resolve;
                    }),
            ),
            cancel: vi.fn().mockResolvedValue(undefined),
        } as unknown as JobController;
        const picker = new PickerController((req) => {
            if (req) {
                picker.finish({
                    kind: 'server-file',
                    displayName: 'Lead.sf2',
                    reference: { rootId: 'ws-1', relativePath: 'Lead.sf2' },
                });
            }
        });
        const openStagedConvertWithMoss = vi.fn();

        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker,
            packageBatchImport: { openStagedConvertWithMoss } as unknown as PackageBatchImportWorkflow,
            isDesktop: false,
            setStatus: vi.fn(),
        });

        workflow.open(sf2Format, null, 'HD00.hds');
        await workflow.chooseFiles();
        const promise = workflow.start();
        workflow.dispose();
        finishJob({
            jobId: 99,
            kind: 'convert_with_moss.import',
            status: 'completed',
            result: sampleResult,
        });
        await promise;

        expect(openStagedConvertWithMoss).not.toHaveBeenCalled();
        expect(transport.releaseConvertWithMossStagedImport).toHaveBeenCalledWith('staged-cwm-1');
    });

    it('preserves live and terminal snapshot console output when conversion fails', async () => {
        const transport = {
            connectionMode: 'remote',
            startConvertWithMossImport: vi.fn().mockResolvedValue({
                jobId: 101,
                kind: 'convert_with_moss.import',
                status: 'running',
            }),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start, onProgress) => {
                const job = await start();
                onProgress?.({
                    ...job,
                    outputLines: [{ lineNumber: 1, stream: 'STDOUT', text: 'Analyzing: Akai.iso' }],
                });
                return {
                    ...job,
                    status: 'failed',
                    error: 'Corrupt Akai sector',
                    output: {
                        lines: [
                            { lineNumber: 1, stream: 'STDOUT', text: 'Analyzing: Akai.iso' },
                            { lineNumber: 2, stream: 'STDERR', text: 'IOException: corrupt sector' },
                        ],
                        totalLineCount: 2,
                        truncated: false,
                    },
                };
            }),
            cancel: vi.fn(),
        } as unknown as JobController;
        const picker = new PickerController((req) => {
            if (req) {
                picker.finish({
                    kind: 'server-file',
                    displayName: 'Akai.iso',
                    reference: { rootId: 'ws-1', relativePath: 'Akai.iso' },
                });
            }
        });
        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker,
            packageBatchImport: { openStagedConvertWithMoss: vi.fn() } as unknown as PackageBatchImportWorkflow,
            isDesktop: false,
            setStatus: vi.fn(),
        });

        workflow.open(sf2Format, null, 'HD00.hds');
        await workflow.chooseFiles();
        await workflow.start();

        expect(workflow.request?.phase).toBe('error');
        expect(workflow.request?.stagingCleanedUp).toBe(true);
        expect(workflow.request?.consoleLines.map((line) => line.text)).toEqual([
            'Analyzing: Akai.iso',
            'IOException: corrupt sector',
        ]);
    });

    it('surfaces handoff failures in error phase with retained console and releases staging', async () => {
        const transport = {
            connectionMode: 'remote',
            startConvertWithMossImport: vi.fn().mockResolvedValue({
                jobId: 102,
                kind: 'convert_with_moss.import',
                status: 'running',
            }),
            releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
        } as unknown as ImageTransport;
        const jobs = {
            run: vi.fn(async (start) => {
                const job = await start();
                return {
                    ...job,
                    status: 'completed',
                    result: sampleResult,
                    output: {
                        lines: [{ lineNumber: 1, stream: 'STDOUT', text: 'Done converting' }],
                        totalLineCount: 1,
                        truncated: false,
                    },
                };
            }),
            cancel: vi.fn(),
        } as unknown as JobController;
        const picker = new PickerController((req) => {
            if (req) {
                picker.finish({
                    kind: 'server-file',
                    displayName: 'Synth.sf2',
                    reference: { rootId: 'ws-1', relativePath: 'Synth.sf2' },
                });
            }
        });
        const setStatus = vi.fn();
        const workflow = new ConvertWithMossImportWorkflow({
            transport,
            jobs,
            picker,
            packageBatchImport: {
                openStagedConvertWithMoss: vi.fn(() => {
                    throw new Error('Target image closed');
                }),
            } as unknown as PackageBatchImportWorkflow,
            isDesktop: false,
            setStatus,
        });

        workflow.open(sf2Format, null, 'HD00.hds');
        await workflow.chooseFiles();
        await workflow.start();

        expect(workflow.request?.phase).toBe('error');
        expect(workflow.request?.error).toBe('Target image closed');
        expect(workflow.request?.stagingCleanedUp).toBe(true);
        expect(workflow.request?.consoleLines.map((line) => line.text)).toEqual(['Done converting']);
        expect(transport.releaseConvertWithMossStagedImport).toHaveBeenCalledWith('staged-cwm-1');
        expect(setStatus).toHaveBeenCalledWith('Target image closed');
    });
});
