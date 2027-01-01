import { beforeEach, describe, expect, it, vi } from 'vitest';
import { HttpDevices } from './httpDevices';
import { DeviceWriteTracking } from './deviceWriteTracking';
import { AxklibApiError, type AxklibHttpApiClient } from './httpApiClient';
import { HttpJobController } from './httpJobController';

beforeEach(() => localStorage.clear());
function setup(state = 'NO_WRITE') {
    const deviceWrites = new DeviceWriteTracking(localStorage);
    deviceWrites.bind('image', {
        kind: 'device',
        reference: { sessionId: 'owned', targetId: 'disk' },
        displayName: 'Test',
    });
    deviceWrites.begin('image', 'images.alter', 'known-request');
    const operation = {
        operationId: 'known-request',
        state,
        model: 'Test',
        serial: '1',
        targetLabel: 'Disk',
        targetSize: 1024,
    };
    const invoke = vi.fn(async (name: string) =>
        name === 'devices.resolve' ? operation : { operations: [operation] },
    );
    const request = vi.fn();
    const client = { invoke, request, deviceWrites } as unknown as AxklibHttpApiClient;
    return { service: new HttpDevices(client, new HttpJobController(client)), deviceWrites, invoke, request };
}
describe('device status reconciliation', () => {
    it('fences an unacknowledged request before accepting a no-write outcome', async () => {
        const { service, invoke, deviceWrites } = setup();
        await service.operations();
        expect(invoke).toHaveBeenCalledWith('devices.resolve', { operationId: 'known-request' });
        expect(deviceWrites.pending()).toHaveLength(0);
    });
    it('keeps a prepared operation unresolved and never resubmits it', async () => {
        const { service, invoke, deviceWrites } = setup('PREPARED');
        const result = await service.operations();
        expect(result.uncertain).toHaveLength(1);
        expect(deviceWrites.pending()).toHaveLength(1);
        expect(invoke.mock.calls.map(([operation]) => operation)).toEqual(['devices.operations', 'devices.resolve']);
    });
    it('uses durable status when an acknowledged job is no longer retained', async () => {
        const { service, request, deviceWrites } = setup('COMMITTED');
        deviceWrites.acknowledge('known-request', 'old-job');
        request.mockRejectedValue(new AxklibApiError('job_not_found', 'expired', 404));
        await service.operations();
        expect(deviceWrites.pending()).toHaveLength(0);
    });
    it('does not infer a terminal outcome from a failed status request', async () => {
        const { service, request, deviceWrites } = setup('COMMITTED');
        deviceWrites.acknowledge('known-request', 'job');
        request.mockRejectedValue(new Error('Offline'));
        await expect(service.operations()).rejects.toThrow('Offline');
        expect(deviceWrites.pending()).toHaveLength(1);
    });
    it('resolves terminal format jobs instead of clearing their durable recovery ownership', async () => {
        const { service, invoke, request, deviceWrites } = setup();
        deviceWrites.reconcile('known-request');
        deviceWrites.beginTarget('Carrier', 'devices.sfs.format', 'format-request');
        deviceWrites.acknowledge('format-request', 'format-job');
        const operation = {
            operationId: 'format-request',
            kind: 'FORMAT',
            state: 'RECOVERY_REQUIRED',
            model: 'Test',
            serial: '1',
            targetLabel: 'Disk',
            targetSize: 1024,
        };
        invoke.mockImplementation(async (name) =>
            name === 'devices.resolve' ? operation : { operations: [operation] },
        );
        request.mockResolvedValue({ jobId: 'format-job', state: 'FAILED' });
        expect((await service.operations()).uncertain).toHaveLength(1);
        expect(invoke).toHaveBeenCalledWith('devices.resolve', { operationId: 'format-request' });
        operation.state = 'ROLLED_BACK';
        expect((await service.operations()).uncertain).toHaveLength(0);
    });
    it('does not clear a format request using a mismatched terminal operation response', async () => {
        const { service, invoke, request, deviceWrites } = setup();
        deviceWrites.reconcile('known-request');
        deviceWrites.beginTarget('Carrier', 'devices.sfs.format', 'format-request');
        deviceWrites.acknowledge('format-request', 'format-job');
        request.mockResolvedValue({ jobId: 'format-job', state: 'COMPLETED' });
        invoke.mockImplementation(async (name) =>
            name === 'devices.resolve'
                ? ({ operationId: 'other-request', kind: 'FORMAT', state: 'COMMITTED' } as never)
                : { operations: [] },
        );
        await expect(service.operations()).rejects.toThrow('identity');
        expect(deviceWrites.pending()).toHaveLength(1);
    });
});

describe('device XML inspection', () => {
    it('requires all local device operations without listing or connecting devices', async () => {
        const operations = ['devices.list', 'devices.connect', 'devices.contents.inspect', 'devices.xml.inspect'].map(
            (id) => ({
                id,
                implemented: true,
            }),
        );
        const serverCapabilities = vi.fn(async () => ({ operations }));
        const invoke = vi.fn();
        const client = { serverCapabilities, invoke } as unknown as AxklibHttpApiClient;
        const service = new HttpDevices(client, new HttpJobController(client));
        expect(await service.available()).toBe(true);
        operations[2]!.implemented = false;
        expect(await service.available()).toBe(false);
        operations.pop();
        expect(await service.available()).toBe(false);
        expect(invoke).not.toHaveBeenCalled();
    });
    it('routes validation through the native read operation, not a connection job', async () => {
        const result = { targets: [] };
        const invoke = vi.fn(async () => result);
        const client = { invoke } as unknown as AxklibHttpApiClient;
        const service = new HttpDevices(client, new HttpJobController(client));
        expect(await service.inspectXml('<SCSI2SD/>')).toBe(result);
        expect(invoke).toHaveBeenCalledExactlyOnceWith('devices.xml.inspect', { xml: '<SCSI2SD/>' });
    });
});

it('forwards initial and live write-authorization progress', async () => {
    const { invoke } = setup();
    const initial = { jobId: 'authorization', operationId: 'devices.authorize', state: 'RUNNING' };
    invoke.mockResolvedValue(initial as never);
    const client = { invoke, deviceWrites: new DeviceWriteTracking(localStorage) } as unknown as AxklibHttpApiClient;
    const jobs = new HttpJobController(client);
    const verifying = { phase: 0, completed: 512, total: 1024, label: 'Verifying device metadata' };
    const requesting = { phase: 0, completed: 0, total: undefined, label: 'Requesting write permission' };
    vi.spyOn(jobs, 'map').mockReturnValue({
        jobId: 1,
        kind: 'devices.authorize',
        status: 'running',
        progress: verifying,
    });
    vi.spyOn(jobs, 'wait').mockImplementation(async (_id, onUpdate) => {
        onUpdate({ jobId: 1, kind: 'devices.authorize', status: 'running', progress: requesting });
        return { jobId: 1, kind: 'devices.authorize', status: 'completed' };
    });
    const onProgress = vi.fn();
    await new HttpDevices(client, jobs).authorize('owned', 'disk', onProgress);
    expect(onProgress.mock.calls).toEqual([[verifying], [requesting]]);
});

it('runs read-only device content inspection via the devices.contents.inspect job operation', async () => {
    const inspection = {
        sessionId: 'owned',
        targetId: 'disk',
        openable: true,
        writable: true,
        detectedFormat: 'Yamaha SFS',
        summary: 'Yamaha SFS · 1 partition: PART A (1 volume)',
        partitions: [{ index: 0, name: 'PART A', volumeCount: 1, volumeNames: ['VOL1'] }],
        warnings: [],
    };
    const invoke = vi.fn(async () => ({
        jobId: 'inspect-job',
        operationId: 'devices.contents.inspect',
        state: 'COMPLETED',
    }));
    const client = { invoke, deviceWrites: new DeviceWriteTracking(localStorage) } as unknown as AxklibHttpApiClient;
    const jobs = new HttpJobController(client);
    vi.spyOn(jobs, 'map').mockReturnValue({
        jobId: 1,
        kind: 'devices.contents.inspect',
        status: 'completed',
        result: inspection,
    });
    const result = await new HttpDevices(client, jobs).inspectContents('owned', 'disk');
    expect(result).toEqual(inspection);
    expect(invoke).toHaveBeenCalledWith(
        'devices.contents.inspect',
        { sessionId: 'owned', targetId: 'disk' },
        expect.objectContaining({ idempotencyKey: expect.any(String) }),
    );
});
