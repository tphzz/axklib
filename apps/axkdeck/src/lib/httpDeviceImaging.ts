import type { components } from './generated/axklibApiV1';
import type { AxklibHttpApiClient } from './httpApiClient';
import type { HttpJobController } from './httpJobController';
import { AxklibApiError, definiteDeviceRefusal } from './httpErrors';
import { randomIdempotencyKey } from './httpTransportWire';
import type { FileRef } from './storageLocations';
import type { JobState } from './transport';
import { inspectLocalDeviceWrite, startLocalDeviceBackup } from './nativeDeviceImaging';

export type DeviceBackupScope = components['schemas']['DeviceBackupScope'];
export type DeviceBackupInspection = components['schemas']['DeviceBackupInspection'];
export type DeviceBackupResult = components['schemas']['DeviceBackupResult'];
export type DeviceImageLocation = components['schemas']['DeviceImageLocation'];
export type DeviceWriteImageInspection = components['schemas']['DeviceWriteImageInspection'];
export type DeviceWriteImagePlan = components['schemas']['DeviceWriteImagePlan'];
export type DeviceWriteImageStartRequest = components['schemas']['DeviceWriteImageStartRequest'];
export type DeviceWriteImageResult = components['schemas']['DeviceWriteImageResult'];

export interface DeviceBackupWorkspaceStartInput {
    sessionId: string;
    targetId: string;
    scope: DeviceBackupScope;
    file: FileRef;
    overwrite: boolean;
    computeSha256: boolean;
}

export interface DeviceBackupLocalStartInput {
    candidateId: string;
    sessionId: string;
    targetId: string;
    scope: DeviceBackupScope;
    overwrite: boolean;
    computeSha256: boolean;
}

export interface DeviceImagingService {
    available(): Promise<boolean>;
    inspectBackup(
        sessionId: string,
        targetId: string,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceBackupInspection>;
    startWorkspaceBackup(input: DeviceBackupWorkspaceStartInput): Promise<JobState>;
    startLocalBackup(input: DeviceBackupLocalStartInput): Promise<{ job: JobState; revealToken: string }>;
    inspectWorkspaceWrite(
        sessionId: string,
        targetId: string,
        file: FileRef,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceWriteImageInspection>;
    inspectLocalWrite(
        candidateId: string,
        sessionId: string,
        targetId: string,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceWriteImageInspection>;
    planWrite(sessionId: string, inspectionToken: string, verifyReadback: boolean): Promise<DeviceWriteImagePlan>;
    startWrite(input: DeviceWriteImageStartRequest, operationId: string, displayName: string): Promise<JobState>;
    wait(jobId: number, update: (job: JobState) => void): Promise<JobState>;
    status(jobId: number): Promise<JobState>;
    cancel(jobId: number): Promise<void>;
    resolveWrite(operationId: string): Promise<components['schemas']['DeviceOperation']>;
}

const TERMINAL_WRITE_STATES = new Set([
    'NO_WRITE',
    'COMMITTED',
    'ROLLED_BACK',
    'ABANDONED',
    'CANCELLED_PARTIAL',
    'FAILED_PARTIAL',
]);

export class HttpDeviceImaging implements DeviceImagingService {
    constructor(
        private readonly client: AxklibHttpApiClient,
        private readonly jobs: HttpJobController,
    ) {}

    async available(): Promise<boolean> {
        const capabilities = await this.client.serverCapabilities();
        return [
            'devices.backup.inspect',
            'devices.backup.start',
            'devices.write_image.inspect',
            'devices.write_image.plan',
            'devices.write_image.start',
        ].every((id) => capabilities.operations.some((entry) => entry.id === id && entry.implemented));
    }

    inspectBackup(
        sessionId: string,
        targetId: string,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceBackupInspection> {
        return this.runRead('devices.backup.inspect', { sessionId, targetId }, onProgress);
    }

    async startWorkspaceBackup(input: DeviceBackupWorkspaceStartInput): Promise<JobState> {
        const submitted = await this.client.invoke(
            'devices.backup.start',
            {
                sessionId: input.sessionId,
                targetId: input.targetId,
                scope: input.scope,
                overwrite: input.overwrite,
                computeSha256: input.computeSha256,
                destination: { kind: 'WORKSPACE_FILE', file: input.file },
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(submitted)) throw new Error('Backup submission did not return a job');
        return this.jobs.map(submitted);
    }

    async startLocalBackup(input: DeviceBackupLocalStartInput): Promise<{ job: JobState; revealToken: string }> {
        const started = await startLocalDeviceBackup({
            candidateId: input.candidateId,
            sessionId: input.sessionId,
            targetId: input.targetId,
            scope: input.scope,
            overwrite: input.overwrite,
            computeSha256: input.computeSha256,
            idempotencyKey: randomIdempotencyKey(),
        });
        return { job: this.jobs.map(started.job), revealToken: started.revealToken };
    }

    inspectWorkspaceWrite(
        sessionId: string,
        targetId: string,
        file: FileRef,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceWriteImageInspection> {
        return this.runRead(
            'devices.write_image.inspect',
            { sessionId, targetId, source: { kind: 'WORKSPACE_FILE', file } },
            onProgress,
        );
    }

    async inspectLocalWrite(
        candidateId: string,
        sessionId: string,
        targetId: string,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<DeviceWriteImageInspection> {
        const submitted = await inspectLocalDeviceWrite({ candidateId, sessionId, targetId });
        return this.waitRead(this.jobs.map(submitted), onProgress);
    }

    planWrite(sessionId: string, inspectionToken: string, verifyReadback: boolean): Promise<DeviceWriteImagePlan> {
        return this.runRead('devices.write_image.plan', { sessionId, inspectionToken, verifyReadback });
    }

    async startWrite(input: DeviceWriteImageStartRequest, operationId: string, displayName: string): Promise<JobState> {
        this.client.deviceWrites.beginTarget(displayName, 'devices.write_image.start', operationId);
        let acknowledged = false;
        try {
            const submitted = await this.client.invoke('devices.write_image.start', input, {
                idempotencyKey: operationId,
            });
            if (!this.jobs.isJob(submitted)) throw new Error('Image write submission did not return a job');
            this.client.deviceWrites.acknowledge(operationId, submitted.jobId);
            acknowledged = true;
            return this.jobs.map(submitted);
        } catch (error) {
            if (!acknowledged && definiteDeviceRefusal(error)) this.client.deviceWrites.reconcile(operationId);
            throw error;
        }
    }

    async wait(jobId: number, update: (job: JobState) => void): Promise<JobState> {
        const job = await this.jobs.wait(jobId, update);
        if (['completed', 'failed', 'cancelled'].includes(job.status)) {
            this.reconcileFinishedWrite(job);
        }
        return job;
    }

    async status(jobId: number): Promise<JobState> {
        const job = await this.jobs.status(jobId);
        if (['completed', 'failed', 'cancelled'].includes(job.status)) {
            this.reconcileFinishedWrite(job);
        }
        return job;
    }

    cancel(jobId: number): Promise<void> {
        return this.jobs.cancel(jobId);
    }

    async resolveWrite(operationId: string): Promise<components['schemas']['DeviceOperation']> {
        const result = await this.client.invoke<components['schemas']['DeviceOperation']>('devices.resolve', {
            operationId,
        });
        if (this.jobs.isJob(result)) throw new Error('Unexpected asynchronous operation status');
        if (TERMINAL_WRITE_STATES.has(result.state)) this.client.deviceWrites.reconcile(operationId);
        return result;
    }

    private reconcileFinishedWrite(job: JobState): void {
        const retained = this.client.deviceWrites
            .pending()
            .find((record) => record.jobId === job.serverJobId && record.operation === 'devices.write_image.start');
        if (retained) this.client.deviceWrites.reconcile(retained.operationId);
    }

    private async runRead<T>(
        operation: string,
        input: Record<string, unknown>,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<T> {
        const submitted = await this.client.invoke(operation, input, { idempotencyKey: randomIdempotencyKey() });
        if (!this.jobs.isJob(submitted)) throw new Error(`${operation} did not return a job`);
        return this.waitRead(this.jobs.map(submitted), onProgress);
    }

    private async waitRead<T>(
        initial: JobState,
        onProgress?: (progress: NonNullable<JobState['progress']>) => void,
    ): Promise<T> {
        let job = initial;
        const update = (value: JobState) => {
            if (value.progress) onProgress?.(value.progress);
        };
        update(job);
        if (!['completed', 'failed', 'cancelled'].includes(job.status)) job = await this.jobs.wait(job.jobId, update);
        if (job.status !== 'completed') {
            throw new AxklibApiError(
                job.errorCode ?? 'device_imaging_failed',
                job.error ?? 'Device imaging inspection failed',
                422,
            );
        }
        return job.result as T;
    }
}
