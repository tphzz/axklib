import { AxklibApiError } from '../../lib/httpErrors';
import { CapacityWriteRejected } from '../../lib/httpCapacityGate';
import { jobProgressPercent, type TransferCompletionSummary } from '../../lib/exportCompletion';
import type { ImageTransport, JobState } from '../../lib/transport';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { JobController } from '../jobs/actions';
import type { components } from '../../lib/generated/axklibApiV1';
import { ImportCapacityReview } from './importCapacityReview.svelte';

export class ImportCompletion {
    readonly capacity = new ImportCapacityReview();
    phase = $state<
        'idle' | 'importing' | 'checking' | 'refreshing' | 'unconfirmed' | 'refresh-failed' | 'warnings' | 'completed'
    >('idle');
    message = $state('');
    progressLabel = $state('');
    progressPercent = $state<number | null>(null);
    summary = $state<TransferCompletionSummary | null>(null);
    failure = $state<JobState | null>(null);
    warnings = $state<string[]>([]);
    private reviewedWarnings: readonly string[] = [];
    private jobId: number | null = null;
    private completed: JobState | null = null;
    private finish: ((job: JobState) => Promise<void>) | null = null;
    private buildSummary: ((job: JobState, warnings: readonly string[]) => TransferCompletionSummary) | null = null;
    private onUpdate: (job: JobState) => void = () => undefined;
    private resolveSubmission: (() => Promise<JobState | null>) | null = null;

    constructor(
        private readonly transport: Pick<ImageTransport, 'waitForJob'>,
        private readonly jobs: JobController,
    ) {}

    get busy(): boolean {
        return this.capacity.busy || ['importing', 'checking', 'refreshing'].includes(this.phase);
    }
    get locked(): boolean {
        return this.capacity.busy || this.phase !== 'idle';
    }
    get canCheck(): boolean {
        return this.phase === 'unconfirmed' && (this.jobId !== null || this.resolveSubmission !== null);
    }
    get isDone(): boolean {
        return this.phase === 'warnings' || this.phase === 'completed';
    }
    get displaySummary(): TransferCompletionSummary {
        return (
            this.summary ?? {
                headline: 'Import complete',
                detail: this.message || 'The imported items were saved to the image.',
                rows: [],
                warnings: [...this.warnings],
            }
        );
    }
    get canDismiss(): boolean {
        return !this.capacity.busy && ['idle', 'refresh-failed', 'warnings', 'completed'].includes(this.phase);
    }

    reset(): void {
        if (this.busy || this.phase === 'unconfirmed') return;
        this.phase = 'idle';
        this.capacity.reset();
        this.message = '';
        this.progressLabel = '';
        this.progressPercent = null;
        this.summary = null;
        this.failure = null;
        this.warnings = [];
        this.jobId = null;
        this.completed = null;
        this.finish = null;
        this.buildSummary = null;
        this.resolveSubmission = null;
    }

    async run(
        start: () => Promise<JobState>,
        finish: (job: JobState) => Promise<void>,
        onUpdate: (job: JobState) => void = () => undefined,
        reviewedWarnings: readonly string[] = [],
        resolveSubmission: (() => Promise<JobState | null>) | null = null,
        buildSummary: ((job: JobState, warnings: readonly string[]) => TransferCompletionSummary) | null = null,
    ): Promise<boolean> {
        if (this.locked) return false;
        this.phase = 'importing';
        this.message = 'Importing';
        this.progressLabel = 'Importing';
        this.progressPercent = null;
        this.summary = null;
        this.failure = null;
        this.warnings = [];
        this.reviewedWarnings = reviewedWarnings;
        this.finish = finish;
        this.buildSummary = buildSummary;
        this.resolveSubmission = resolveSubmission;
        this.onUpdate = (update) => {
            if (update.progress?.label) this.progressLabel = update.progress.label;
            this.progressPercent = jobProgressPercent(update.progress);
            onUpdate(update);
        };
        try {
            const job = await this.jobs.run(async () => {
                const started = await start();
                this.jobId = started.jobId;
                return started;
            }, this.onUpdate);
            return await this.accept(job);
        } catch (error) {
            if (
                this.jobId === null &&
                (error instanceof CapacityWriteRejected ||
                    (error instanceof AxklibApiError &&
                        error.status >= 400 &&
                        error.status < 500 &&
                        error.status !== 408))
            ) {
                this.phase = 'idle';
                this.progressLabel = '';
                this.progressPercent = null;
                this.message = userFacingMessage(error);
            } else {
                this.unconfirmed(error);
            }
            return false;
        }
    }

    async recover(): Promise<boolean> {
        if (this.phase === 'refresh-failed' && this.completed) return this.refresh();
        if (!this.canCheck) return false;
        this.phase = 'checking';
        this.message = 'Checking import status';
        this.progressLabel = 'Checking import status';
        this.progressPercent = null;
        try {
            if (this.jobId === null && this.resolveSubmission) {
                const accepted = await this.resolveSubmission();
                if (!accepted) throw new Error('No accepted execution is visible yet; do not repeat the import');
                this.jobId = accepted.jobId;
            }
            if (this.jobId === null) throw new Error('No execution identity is available');
            return await this.accept(await this.transport.waitForJob(this.jobId, this.onUpdate));
        } catch (error) {
            this.unconfirmed(error);
            return false;
        }
    }

    private async accept(job: JobState): Promise<boolean> {
        if (job.status !== 'completed') {
            if (job.status === 'failed' || job.status === 'cancelled') {
                this.failure = job;
                this.phase = 'idle';
                this.progressLabel = '';
                this.progressPercent = null;
                this.jobId = null;
                this.message = job.error ?? 'Import did not complete';
            } else this.unconfirmed(new Error('The job has not completed'));
            return false;
        }
        this.completed = job;
        this.warnings = completionWarnings(job, this.reviewedWarnings);
        return this.refresh();
    }

    private async refresh(): Promise<boolean> {
        if (!this.finish || !this.completed) return false;
        this.phase = 'refreshing';
        this.message = 'Import saved; refreshing workspace';
        this.progressLabel = 'Import saved; refreshing workspace';
        this.progressPercent = 100;
        try {
            await this.finish(this.completed);
            this.summary = this.buildSummary
                ? this.buildSummary(this.completed, this.warnings)
                : {
                      headline: 'Import complete',
                      detail: 'The imported items were saved to the image.',
                      rows: [],
                      warnings: [...this.warnings],
                  };
            this.warnings = [...this.summary.warnings];
            this.phase = this.warnings.length ? 'warnings' : 'completed';
            this.progressLabel = '';
            this.progressPercent = 100;
            this.message = this.warnings.length
                ? `Imported with ${this.warnings.length} warning${this.warnings.length === 1 ? '' : 's'}`
                : 'Import complete';
            return this.warnings.length === 0;
        } catch (error) {
            this.phase = 'refresh-failed';
            this.progressLabel = '';
            this.progressPercent = null;
            this.message = `Import saved; refresh failed: ${userFacingMessage(error)}`;
            return false;
        }
    }

    private unconfirmed(error: unknown): void {
        this.phase = 'unconfirmed';
        this.progressLabel = '';
        this.progressPercent = null;
        this.message = `Import outcome unconfirmed${this.jobId === null ? '; no job reference was received. Do not repeat the import' : ''}: ${userFacingMessage(error)}`;
    }
}

function completionWarnings(job: JobState, reviewed: readonly string[]): string[] {
    const value = job.result;
    if (job.kind === 'conversions.execute') {
        const result = value as components['schemas']['ConversionResult'];
        if (!result || !('applied' in result)) return [];
        return [
            ...result.warnings.filter((message) => !reviewed.includes(message)),
            ...(result.cleanupPending ? ['Conversion saved; journal cleanup is pending. Retain recovery data.'] : []),
        ];
    }
    if (!value || typeof value !== 'object' || !('kind' in value) || value.kind !== 'ALTERATION') return [];
    const result = value as components['schemas']['ImageSessionAlterationResult'];
    const warnings = (result.warnings ?? [])
        .map((warning) => warning.message)
        .filter((message) => !reviewed.includes(message));
    for (const operation of result.operations ?? []) {
        const clipped = operation.audioImport?.clippedSamples ?? 0;
        if (clipped > 0)
            warnings.push(
                `${operation.objectName}: ${clipped} audio sample value${clipped === 1 ? '' : 's'} exceeded full scale during conversion`,
            );
    }
    return [...new Set(warnings)];
}
