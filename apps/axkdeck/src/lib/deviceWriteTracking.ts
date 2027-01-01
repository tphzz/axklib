import type { DeviceLocation } from './storageLocations';

export interface PendingDeviceWrite {
    operationId: string;
    operation: string;
    displayName: string;
    jobId?: string;
}

const storageKey = 'axkdeck.device-operations';

export class DeviceWriteTracking {
    private readonly images = new Map<string, DeviceLocation>();
    private records: PendingDeviceWrite[] = [];
    private storageCorrupt = false;
    constructor(private readonly storage?: Storage) {
        let text: string | null | undefined;
        try {
            text = storage?.getItem(storageKey);
        } catch {
            this.storageCorrupt = true;
            return;
        }
        if (text) {
            try {
                const parsed: unknown = JSON.parse(text);
                if (
                    !Array.isArray(parsed) ||
                    parsed.length > 4096 ||
                    parsed.some(
                        (item) =>
                            !item ||
                            typeof item !== 'object' ||
                            typeof item.operationId !== 'string' ||
                            typeof item.operation !== 'string' ||
                            typeof item.displayName !== 'string' ||
                            (item.jobId !== undefined && typeof item.jobId !== 'string'),
                    )
                ) {
                    this.storageCorrupt = true;
                    return;
                }
                this.records = parsed;
            } catch {
                // Quarantine malformed localStorage rather than crashing application startup;
                // writes remain blocked until Device operation status reconciles with the server.
                this.storageCorrupt = true;
            }
        }
    }
    hasCorruptStorage(): boolean {
        return this.storageCorrupt;
    }
    clearCorruptStorage(): void {
        if (!this.storageCorrupt) return;
        this.persist(this.records);
        this.storageCorrupt = false;
    }
    bind(imageId: string, location: DeviceLocation): void {
        this.images.set(imageId, location);
    }
    unbind(imageId: string): void {
        this.images.delete(imageId);
    }
    pending(): PendingDeviceWrite[] {
        return this.records.map((record) => ({ ...record }));
    }
    begin(imageId: unknown, operation: string, operationId?: string): string | undefined {
        const location = typeof imageId === 'string' ? this.images.get(imageId) : undefined;
        if (!location) return undefined;
        return this.beginTarget(location.displayName, operation, operationId);
    }
    beginTarget(displayName: string, operation: string, operationId?: string): string {
        if (!this.storage)
            throw new Error('Durable local operation tracking is unavailable. Device writing is disabled.');
        if (this.storageCorrupt)
            throw new Error(
                'Saved device operation tracking data is unreadable. Check device operation status before submitting another write.',
            );
        if (!operationId) throw new Error('Device mutations require a known operation identity before submission.');
        if (this.records.some((record) => record.operation === 'devices.sfs.format'))
            throw new Error('Resolve the pending device format before submitting another write.');
        if (this.records.some((record) => !record.jobId))
            throw new Error(
                'A device write has an uncertain outcome. Check device operation status before submitting another write.',
            );
        if (this.records.length >= 4096) throw new Error('Device operation tracking capacity is exhausted.');
        const next = [...this.records, { operationId, operation, displayName }];
        this.persist(next);
        this.records = next;
        return operationId;
    }
    acknowledge(operationId: string | undefined, jobId: string): void {
        if (!operationId || !this.records.some((item) => item.operationId === operationId)) return;
        const next = this.records.map((item) => (item.operationId === operationId ? { ...item, jobId } : item));
        this.persist(next);
        this.records = next;
    }
    terminal(jobId: string): void {
        if (!this.records.some((record) => record.jobId === jobId && record.operation !== 'devices.sfs.format')) return;
        const next = this.records.filter(
            (record) => record.jobId !== jobId || record.operation === 'devices.sfs.format',
        );
        this.persist(next);
        this.records = next;
    }
    reconcile(operationId: string): void {
        const next = this.records.filter((record) => record.operationId !== operationId);
        this.persist(next);
        this.records = next;
    }
    private persist(records: PendingDeviceWrite[]): void {
        this.storage?.setItem(storageKey, JSON.stringify(records));
    }
}
