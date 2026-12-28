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
    packages: [
        {
            stagedPackageId: 'staged-pkg-0',
            sourceFilename: 'Grand Piano.axkvol',
            inspection: {
                schemaVersion: '1.0',
                packageId: 'cwm-pkg-0',
                packageKind: 'VOLUME',
                requiredExtension: '.axkvol',
                sourceMediaKind: 'SFS',
                valid: true,
                payloadsVerified: true,
                totalPayloadBytes: 65536,
                roots: [{ kind: 'VOLUME', displayName: 'Grand Piano', nodeIds: [] }],
                objects: [],
                relationships: [],
                relationshipCount: 0,
                issues: [],
            },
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

        workflow.setSampleOutput('EFFECT1');
        workflow.setLibraryName('Piano Lib');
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
            packages: sampleResult.packages,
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
});
