import { describe, expect, it, vi } from 'vitest';
import type { JobState } from '../../lib/transport';
import { JobController } from '../jobs/actions';
import { ImportCompletion } from './importCompletion.svelte';
import { AxklibApiError } from '../../lib/httpErrors';
import { packageImportResult } from '../../test/packageImportResultFixture';

const completed = { jobId: 7, status: 'completed' } as JobState;

describe('ImportCompletion', () => {
    it.each(['images.package_import', 'images.floppy_import'])(
        'accepts canonical %s results and recovers without another write',
        async (kind) => {
            const result = packageImportResult(kind === 'images.floppy_import' ? 'FAT12_FLOPPY' : 'SFS');
            const transport = {
                waitForJob: vi
                    .fn()
                    .mockRejectedValueOnce(new Error('Disconnected'))
                    .mockResolvedValue({ ...completed, kind, result }),
                cancelJob: vi.fn(),
            };
            const state = new ImportCompletion(transport, new JobController(transport));
            const start = vi.fn().mockResolvedValue({ ...completed, kind, status: 'queued' });
            const finish = vi.fn().mockResolvedValue(undefined);
            expect(await state.run(start, finish)).toBe(false);
            expect(state.phase).toBe('unconfirmed');
            expect(await state.recover()).toBe(true);
            expect(state.phase).toBe('completed');
            expect(state.canDismiss).toBe(true);
            expect(finish).toHaveBeenCalledOnce();
            expect(start).toHaveBeenCalledOnce();
        },
    );

    it('retains canonical conversion warnings and pending cleanup on completion', async () => {
        const job = {
            ...completed,
            kind: 'conversions.execute',
            result: {
                applied: true,
                cleanupPending: true,
                imageId: 'image-1',
                documentId: 'document-1',
                planId: 'plan-1',
                revision: 2,
                warnings: ['Reviewed', 'New warning'],
            },
        };
        const transport = { waitForJob: vi.fn().mockResolvedValue(job), cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        const finish = vi.fn().mockResolvedValue(undefined);
        expect(await state.run(async () => job, finish, vi.fn(), ['Reviewed'])).toBe(false);
        expect(state.phase).toBe('warnings');
        expect(state.warnings).toEqual([
            'New warning',
            'Conversion saved; journal cleanup is pending. Retain recovery data.',
        ]);
        expect(finish).toHaveBeenCalledOnce();
        expect(state.canDismiss).toBe(true);
    });

    it('retains new completion warnings and clipping but not previously reviewed conversion notices', async () => {
        const result = {
            kind: 'ALTERATION',
            warnings: [{ message: 'Converted to PCM16' }, { message: 'New warning' }],
            operations: [{ objectName: 'Bass', audioImport: { clippedSamples: 2 } }],
        };
        const transport = { waitForJob: vi.fn().mockResolvedValue({ ...completed, result }), cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        const finish = vi.fn(async () => {
            expect(state.warnings).toEqual([
                'New warning',
                'Bass: 2 audio sample values exceeded full scale during conversion',
            ]);
        });
        expect(await state.run(async () => completed, finish, vi.fn(), ['Converted to PCM16'])).toBe(false);
        expect(state.phase).toBe('warnings');
        expect(state.canDismiss).toBe(true);
        expect(state.locked).toBe(true);
        expect(await state.recover()).toBe(false);
        expect(finish).toHaveBeenCalledTimes(1);
    });
    it('does not treat a submission timeout as confirmation that nothing was written', async () => {
        const transport = { waitForJob: vi.fn(), cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        expect(
            await state.run(vi.fn().mockRejectedValue(new AxklibApiError('timeout', 'Timed out', 408)), vi.fn()),
        ).toBe(false);
        expect(state.phase).toBe('unconfirmed');
        expect(state.canCheck).toBe(false);
    });
    it('retries refresh without submitting a committed import again', async () => {
        const waitForJob = vi.fn().mockResolvedValue(completed);
        const start = vi.fn().mockResolvedValue({ jobId: 7, status: 'queued' });
        const finish = vi.fn().mockRejectedValueOnce(new Error('Refresh unavailable')).mockResolvedValue(undefined);
        const transport = { waitForJob, cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        expect(await state.run(start, finish)).toBe(false);
        expect(state.phase).toBe('refresh-failed');
        expect(state.locked).toBe(true);
        expect(await state.run(start, finish)).toBe(false);
        expect(await state.recover()).toBe(true);
        expect(start).toHaveBeenCalledTimes(1);
        expect(finish).toHaveBeenCalledTimes(2);
    });

    it('observes the acknowledged job after a connection loss instead of resubmitting', async () => {
        const waitForJob = vi.fn().mockRejectedValueOnce(new Error('Disconnected')).mockResolvedValue(completed);
        const transport = { waitForJob, cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        const start = vi.fn().mockResolvedValue({ jobId: 7, status: 'queued' });
        const finish = vi.fn().mockResolvedValue(undefined);
        expect(await state.run(start, finish)).toBe(false);
        expect(state.phase).toBe('unconfirmed');
        expect(state.canCheck).toBe(true);
        expect(await state.recover()).toBe(true);
        expect(start).toHaveBeenCalledTimes(1);
        expect(finish).toHaveBeenCalledTimes(1);
    });

    it('does not retry an unacknowledged submission', async () => {
        const transport = { waitForJob: vi.fn(), cancelJob: vi.fn() };
        const state = new ImportCompletion(transport, new JobController(transport));
        const start = vi.fn().mockRejectedValue(new Error('Disconnected'));
        expect(await state.run(start, vi.fn())).toBe(false);
        expect(state.phase).toBe('unconfirmed');
        expect(state.canCheck).toBe(false);
        expect(await state.recover()).toBe(false);
        expect(await state.run(start, vi.fn())).toBe(false);
        expect(start).toHaveBeenCalledTimes(1);
    });

    it('unlocks a confirmed failed job without running completion', async () => {
        const transport = {
            waitForJob: vi.fn().mockResolvedValue({ jobId: 7, status: 'failed', error: 'Rejected' }),
            cancelJob: vi.fn(),
        };
        const state = new ImportCompletion(transport, new JobController(transport));
        const finish = vi.fn();
        expect(await state.run(async () => completed, finish)).toBe(false);
        expect(state.phase).toBe('idle');
        expect(state.message).toBe('Rejected');
        expect(finish).not.toHaveBeenCalled();
    });

    it('tracks determinate job progress and builds completion summary upon refresh', async () => {
        const transport = {
            waitForJob: vi.fn(async (_id: number, onUpdate?: (job: JobState) => void) => {
                onUpdate?.({
                    jobId: 7,
                    kind: 'images.package_import',
                    status: 'running',
                    progress: { phase: 1, completed: 3, total: 4, label: 'Importing objects' },
                });
                return completed;
            }),
            cancelJob: vi.fn(),
        };
        const state = new ImportCompletion(transport, new JobController(transport));
        const seenPercents: Array<number | null> = [];
        const ok = await state.run(
            async () => ({ ...completed, status: 'queued' }),
            async () => undefined,
            () => seenPercents.push(state.progressPercent),
            [],
            null,
            (_job, warnings) => ({
                headline: 'Package imported',
                detail: 'Imported 4 objects into Drums.',
                rows: [{ label: 'Destination', value: 'Drums', mono: true }],
                warnings: [...warnings],
            }),
        );

        expect(ok).toBe(true);
        expect(seenPercents).toContain(75);
        expect(state.isDone).toBe(true);
        expect(state.progressPercent).toBe(100);
        expect(state.summary?.headline).toBe('Package imported');
        expect(state.displaySummary.detail).toBe('Imported 4 objects into Drums.');
        state.reset();
        expect(state.summary).toBeNull();
        expect(state.progressPercent).toBeNull();
    });

    it('synchronizes phase, warnings, and footer status from buildSummary warnings', async () => {
        const transport = {
            waitForJob: vi.fn().mockResolvedValue(completed),
            cancelJob: vi.fn(),
        };
        const state = new ImportCompletion(transport, new JobController(transport));
        const ok = await state.run(
            async () => ({ ...completed, status: 'queued' }),
            async () => undefined,
            () => undefined,
            [],
            null,
            () => ({
                headline: 'Package imported',
                detail: 'Imported 1 program into Drums.',
                rows: [{ label: 'Destination', value: 'Drums', mono: true }],
                warnings: ['Post-import warning'],
            }),
        );

        expect(ok).toBe(false);
        expect(state.phase).toBe('warnings');
        expect(state.warnings).toEqual(['Post-import warning']);
        expect(state.message).toBe('Imported with 1 warning');
    });
});
