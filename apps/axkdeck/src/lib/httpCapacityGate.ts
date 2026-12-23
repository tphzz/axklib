import type { AxklibHttpApiClient } from './httpApiClient';
import type { HttpJobController } from './httpJobController';
import type { CapacityAdmission, CapacityPolicy } from './importCapacity';
import { randomIdempotencyKey } from './httpTransportWire';
import type { JobState } from './transport';

export type CapacityReviewHandler = (
    check: (policy: CapacityPolicy) => Promise<CapacityAdmission>,
) => Promise<CapacityPolicy>;

// Raised only before a mutation request has been sent.
export class CapacityWriteRejected extends Error {
    readonly code = 'capacity_review_refused';
}

export class HttpCapacityGate {
    constructor(
        private readonly client: AxklibHttpApiClient,
        private readonly jobs: HttpJobController,
        private readonly reviewer?: CapacityReviewHandler,
    ) {}

    async admit(
        request: Record<string, unknown>,
        inspection = 'images.alter.inspect',
    ): Promise<Record<string, unknown>> {
        const frozen: Record<string, unknown> = JSON.parse(JSON.stringify(request));
        if (!this.reviewer || frozen.capacityPolicy) return frozen;
        try {
            const policy = await this.reviewer(async (capacityPolicy) => {
                const result = await this.client.invoke<{ capacity: CapacityAdmission }>(inspection, {
                    ...frozen,
                    capacityPolicy,
                });
                if (this.jobs.isJob(result)) throw new Error('Capacity inspection unexpectedly returned a job');
                return result.capacity;
            });
            return { ...frozen, capacityPolicy: policy };
        } catch (error) {
            throw new CapacityWriteRejected(error instanceof Error ? error.message : 'Capacity review failed');
        }
    }

    async start(
        request: Record<string, unknown>,
        operation = 'images.alter',
        inspection = 'images.alter.inspect',
    ): Promise<JobState> {
        const admitted = await this.admit(request, inspection);
        const job = await this.client.invoke<never>(operation, admitted, { idempotencyKey: randomIdempotencyKey() });
        if (!this.jobs.isJob(job)) throw new Error(`${operation} did not return a job`);
        return this.jobs.map(job);
    }
}
