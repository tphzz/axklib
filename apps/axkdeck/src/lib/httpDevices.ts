import type { components } from './generated/axklibApiV1';
import { AxklibHttpApiClient, type AxklibApiConnection } from './httpApiClient';
import { AxklibApiError } from './httpErrors';
import { HttpJobController } from './httpJobController';
import { randomIdempotencyKey } from './httpTransportWire';
import type { PendingDeviceWrite } from './deviceWriteTracking';
import type { JobState } from './transport';
import { HttpDeviceFormatting, type DeviceFormattingService } from './httpDeviceFormatting';
import { HttpDeviceImaging, type DeviceImagingService } from './httpDeviceImaging';

export function createHttpDeviceConnection(connection: AxklibApiConnection & { mode: string }) {
    const enabled = connection.mode === 'local' && '__TAURI_INTERNALS__' in window;
    const client = new AxklibHttpApiClient(connection, enabled ? window.localStorage : undefined);
    const jobs = new HttpJobController(client);
    return { client, jobs, devices: enabled ? new HttpDevices(client, jobs) : undefined };
}

export type DeviceCandidate = components['schemas']['DeviceCandidate'];
export type DeviceHostVolume = components['schemas']['DeviceHostVolume'];
export type DeviceContentPartition = components['schemas']['DeviceContentPartition'];
export type DeviceContentInspection = components['schemas']['DeviceContentInspection'];
export type DeviceSession = components['schemas']['DeviceSession'];
export type DeviceOperation = components['schemas']['DeviceOperation'];
export type DeviceLayout = components['schemas']['DeviceConnectRequest']['layout'];
export type DeviceXmlInspection = components['schemas']['DeviceXmlInspection'];
export type DeviceProgress = NonNullable<JobState['progress']>;
export interface DeviceRecoveryConsent {
    confirmationText?: string;
    dataLossAcknowledged?: true;
    allowTornPatchedSectors?: boolean;
}

export interface DeviceService {
    readonly formatting?: DeviceFormattingService;
    readonly imaging?: DeviceImagingService;
    available(): Promise<boolean>;
    inspectXml(xml: string): Promise<DeviceXmlInspection>;
    list(): Promise<components['schemas']['DeviceCandidateList']>;
    connect(
        candidateId: string,
        layout: DeviceLayout,
        xml?: string,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<DeviceSession>;
    inspectContents(
        sessionId: string,
        targetId: string,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<DeviceContentInspection>;
    status(sessionId: string): Promise<DeviceSession>;
    close(sessionId: string): Promise<void>;
    authorize(sessionId: string, targetId: string, onProgress?: (progress: DeviceProgress) => void): Promise<void>;
    abandon?(operationId: string): Promise<DeviceOperation>;
    recover(
        operationId: string,
        sessionId: string,
        targetId: string,
        consent?: DeviceRecoveryConsent,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<void>;
    operations(): Promise<{ operations: DeviceOperation[]; uncertain: PendingDeviceWrite[] }>;
}

export class HttpDevices implements DeviceService {
    readonly formatting: DeviceFormattingService;
    readonly imaging: DeviceImagingService;
    constructor(
        private readonly client: AxklibHttpApiClient,
        private readonly jobs: HttpJobController,
    ) {
        this.formatting = new HttpDeviceFormatting(client, jobs);
        this.imaging = new HttpDeviceImaging(client, jobs);
    }
    async available(): Promise<boolean> {
        const capabilities = await this.client.serverCapabilities();
        return ['devices.list', 'devices.connect', 'devices.contents.inspect', 'devices.xml.inspect'].every((id) =>
            capabilities.operations.some((operation) => operation.id === id && operation.implemented),
        );
    }
    async inspectXml(xml: string): Promise<DeviceXmlInspection> {
        return (await this.client.invoke<DeviceXmlInspection>('devices.xml.inspect', { xml })) as DeviceXmlInspection;
    }
    async list() {
        return (await this.client.invoke<components['schemas']['DeviceCandidateList']>(
            'devices.list',
        )) as components['schemas']['DeviceCandidateList'];
    }
    async status(sessionId: string): Promise<DeviceSession> {
        return (await this.client.invoke<DeviceSession>('devices.status', { sessionId })) as DeviceSession;
    }
    async close(sessionId: string): Promise<void> {
        await this.client.invoke('devices.close', { sessionId });
    }
    connect(
        candidateId: string,
        layout: DeviceLayout,
        xml?: string,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<DeviceSession> {
        return this.run('devices.connect', { candidateId, layout, ...(xml ? { xml } : {}) }, onProgress);
    }
    inspectContents(
        sessionId: string,
        targetId: string,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<DeviceContentInspection> {
        return this.run('devices.contents.inspect', { sessionId, targetId }, onProgress);
    }
    async authorize(
        sessionId: string,
        targetId: string,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<void> {
        await this.run('devices.authorize', { sessionId, targetId, exclusiveUseAcknowledged: true }, onProgress);
    }
    async abandon(operationId: string): Promise<DeviceOperation> {
        const result = (await this.client.invoke<DeviceOperation>('devices.abandon', {
            operationId,
            dataLossAcknowledged: true,
        })) as DeviceOperation;
        if (result.state === 'ABANDONED') this.client.deviceWrites.reconcile(operationId);
        return result;
    }
    async recover(
        operationId: string,
        sessionId: string,
        targetId: string,
        consent?: DeviceRecoveryConsent,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<void> {
        await this.run(
            'devices.recover',
            {
                operationId,
                sessionId,
                targetId,
                exclusiveUseAcknowledged: true,
                ...consent,
            },
            onProgress,
        );
    }
    async operations() {
        const result = (await this.client.invoke<components['schemas']['DeviceOperationList']>(
            'devices.operations',
        )) as components['schemas']['DeviceOperationList'];
        if (this.client.deviceWrites.hasCorruptStorage()) {
            this.client.deviceWrites.clearCorruptStorage();
        }
        for (const record of this.client.deviceWrites.pending()) {
            if (record.jobId) {
                const job = await this.client
                    .request<components['schemas']['Job']>('GET', `/jobs/${encodeURIComponent(record.jobId)}`)
                    .catch((error: unknown) => {
                        if (error instanceof AxklibApiError && error.code === 'job_not_found') return null;
                        throw error;
                    });
                if (job && ['COMPLETED', 'FAILED', 'CANCELLED'].includes(job.state)) {
                    this.client.deviceWrites.terminal(job.jobId);
                    if (record.operation !== 'devices.sfs.format' && record.operation !== 'devices.write_image.start')
                        continue;
                } else if (job) continue;
            }
            if (record.operation === 'devices.sfs.format') await this.formatting.resolve(record.operationId);
            else if (record.operation === 'devices.write_image.start')
                await this.imaging.resolveWrite(record.operationId);
            else {
                const resolved = (await this.client.invoke<DeviceOperation>('devices.resolve', {
                    operationId: record.operationId,
                })) as DeviceOperation;
                if (
                    [
                        'NO_WRITE',
                        'COMMITTED',
                        'ROLLED_BACK',
                        'ABANDONED',
                        'CANCELLED_PARTIAL',
                        'FAILED_PARTIAL',
                    ].includes(resolved.state)
                )
                    this.client.deviceWrites.reconcile(record.operationId);
            }
        }
        return { ...result, uncertain: this.client.deviceWrites.pending() };
    }
    private async run<T>(
        operation: string,
        input: Record<string, unknown>,
        onProgress?: (progress: DeviceProgress) => void,
    ): Promise<T> {
        const submitted = await this.client.invoke(operation, input, { idempotencyKey: randomIdempotencyKey() });
        if (!this.jobs.isJob(submitted)) throw new Error(`${operation} did not return a job`);
        let job = this.jobs.map(submitted);
        const update = (value: JobState) => {
            if (value.progress) onProgress?.(value.progress);
        };
        update(job);
        if (!['completed', 'failed', 'cancelled'].includes(job.status)) job = await this.jobs.wait(job.jobId, update);
        if (job.status !== 'completed')
            throw new AxklibApiError(
                job.errorCode ?? 'device_operation_failed',
                job.error ?? 'Device operation failed',
                422,
            );
        return job.result as T;
    }
}
