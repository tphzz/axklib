import type {
    ConvertWithMossExportDestination,
    ConvertWithMossImportRequest,
    ConvertWithMossSettings,
    ConvertWithMossSettingsUpdateRequest,
    ImageSessionConvertWithMossExportRoot,
} from './convertWithMoss';
import type { AxklibHttpApiClient } from './httpApiClient';
import type { HttpImageSessions } from './httpImageSessions';
import type { HttpJobController } from './httpJobController';
import { documentTarget } from './httpNativeDocuments';
import { randomIdempotencyKey } from './httpTransportWire';
import type { JobState } from './transport';

export class HttpConvertWithMossOperations {
    constructor(
        private readonly client: AxklibHttpApiClient,
        private readonly jobs: HttpJobController,
        private readonly imageSessions: HttpImageSessions,
    ) {}

    settings(): Promise<ConvertWithMossSettings> {
        return this.client.request<ConvertWithMossSettings>('GET', '/external-tools/convert-with-moss');
    }

    updateSettings(input: ConvertWithMossSettingsUpdateRequest): Promise<ConvertWithMossSettings> {
        return this.client.request<ConvertWithMossSettings>('PUT', '/external-tools/convert-with-moss', input);
    }

    refreshSettings(): Promise<ConvertWithMossSettings> {
        return this.client.request<ConvertWithMossSettings>('POST', '/external-tools/convert-with-moss/refresh', {});
    }

    async startImport(request: ConvertWithMossImportRequest): Promise<JobState> {
        const job = await this.client.invoke<never>(
            'convert_with_moss.import',
            request as unknown as Record<string, unknown>,
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('convert_with_moss.import did not return a job');
        return this.jobs.map(job);
    }

    async releaseStagedImport(stagedImportId: string): Promise<void> {
        await this.client.request<void>(
            'DELETE',
            `/convert-with-moss/staged-imports/${encodeURIComponent(stagedImportId)}`,
        );
    }

    async startImageExport(
        sessionId: number,
        destinationFormat: string,
        roots: ImageSessionConvertWithMossExportRoot[],
        destination: ConvertWithMossExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.convert_with_moss_export',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                destinationFormat,
                roots,
                destination,
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.convert_with_moss_export did not return a job');
        return this.jobs.map(job);
    }

    adoptServerJob(serverJobId: string, operationId: string): JobState {
        return this.jobs.adopt(serverJobId, operationId);
    }
}
