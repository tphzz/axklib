import { afterEach, describe, expect, it, vi } from 'vitest';

import { AxklibApiError, AxklibHttpApiClient, type OperationCapability } from './httpApiClient';

class ProtocolWebSocket {
    static readonly instances: ProtocolWebSocket[] = [];
    readonly close = vi.fn();
    private readonly listeners = new Map<string, EventListener[]>();

    constructor() {
        ProtocolWebSocket.instances.push(this);
        setTimeout(() => this.dispatch('open', new Event('open')), 0);
    }

    addEventListener(type: string, listener: EventListenerOrEventListenerObject): void {
        const callback = typeof listener === 'function' ? listener : listener.handleEvent.bind(listener);
        this.listeners.set(type, [...(this.listeners.get(type) ?? []), callback]);
    }

    message(data: unknown): void {
        this.dispatch('message', new MessageEvent('message', { data }));
    }

    private dispatch(type: string, event: Event): void {
        for (const listener of this.listeners.get(type) ?? []) listener(event);
    }
}

function operation(overrides: Partial<OperationCapability>): OperationCapability {
    return {
        id: 'report.info',
        method: 'POST',
        route: '/api/v1/reports/info',
        mode: 'JOB',
        operationClass: 'READ',
        requiresIdempotency: false,
        cliParity: true,
        variant: null,
        requestSchema: 'InfoRequest',
        resultSchema: 'InfoResult',
        implemented: true,
        ...overrides,
    };
}

function jsonResponse(body: unknown, status = 200): Response {
    return new Response(JSON.stringify(body), {
        status,
        headers: { 'Content-Type': 'application/json' },
    });
}

afterEach(() => vi.restoreAllMocks());

describe('AxklibHttpApiClient', () => {
    it('discovers registry operations and dispatches a single-route operation without duplicating its id', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({
                    data: { apiVersion: 'v1', operations: [operation({})], limits: {} },
                }),
            )
            .mockResolvedValueOnce(jsonResponse({ data: { jobId: 'job-1', state: 'QUEUED' } }, 202));
        const client = new AxklibHttpApiClient({
            baseUrl: 'http://127.0.0.1:7331/api/v1/',
            bearerToken: 'secret-token',
        });

        await client.invoke('report.info', { sources: [] });

        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://127.0.0.1:7331/api/v1/reports/info',
            expect.objectContaining({
                body: JSON.stringify({ sources: [] }),
                headers: expect.objectContaining({ Authorization: 'Bearer secret-token' }),
            }),
        );
    });

    it('omits request bodies for registry GET operations', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        apiVersion: 'v1',
                        operations: [
                            operation({
                                id: 'create.hds.profiles',
                                method: 'GET',
                                route: '/api/v1/hard-disk-creation-profiles',
                                mode: 'REQUEST',
                                requestSchema: 'EmptyRequest',
                                resultSchema: 'HardDiskCreationProfiles',
                            }),
                        ],
                        limits: {},
                    },
                }),
            )
            .mockResolvedValueOnce(jsonResponse({ data: { schemaVersion: '1.0', profiles: [] } }));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        await client.invoke('create.hds.profiles');

        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/hard-disk-creation-profiles',
            expect.objectContaining({ method: 'GET', body: undefined }),
        );
        await expect(client.invoke('create.hds.profiles', { unexpected: true })).rejects.toMatchObject({
            code: 'invalid_operation_input',
        });
    });

    it('adds operationId only when several registry operations share one Crow route', async () => {
        const operations = [
            operation({ id: 'extract.wav', route: '/api/v1/extractions', variant: 'WAV' }),
            operation({ id: 'extract.sfz', route: '/api/v1/extractions', variant: 'SFZ' }),
        ];
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(jsonResponse({ data: { apiVersion: 'v1', operations, limits: {} } }))
            .mockResolvedValueOnce(jsonResponse({ data: { jobId: 'job-2', state: 'QUEUED' } }, 202));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        await client.invoke('extract.sfz', { sources: [] }, { idempotencyKey: 'request-7' });

        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/extractions',
            expect.objectContaining({
                body: JSON.stringify({ sources: [], operationId: 'extract.sfz' }),
                headers: expect.objectContaining({ 'Idempotency-Key': 'request-7' }),
            }),
        );
    });

    it('maps stable server errors without exposing transport-specific response handling', async () => {
        vi.spyOn(globalThis, 'fetch').mockResolvedValueOnce(
            jsonResponse(
                {
                    error: {
                        code: 'path_outside_root',
                        message: 'path is outside the configured root',
                        context: { relativePath: 'outside/image.hds' },
                        requestId: 'request-9',
                        retryable: false,
                    },
                },
                422,
            ),
        );
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        const error = await client.request('POST', '/files/metadata', {}).catch((reason: unknown) => reason);

        expect(error).toBeInstanceOf(AxklibApiError);
        expect(error).toMatchObject({
            code: 'path_outside_root',
            status: 422,
            requestId: 'request-9',
            context: { relativePath: 'outside/image.hds' },
            retryable: false,
        });
    });

    it('browses server-local roots without exposing absolute server paths', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({ data: { roots: [{ id: 'workspace', displayName: 'Workspace', writable: true }] } }),
            )
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        directory: { rootId: 'workspace', relativePath: '' },
                        entries: [
                            {
                                name: 'disks',
                                relativePath: 'disks',
                                kind: 'DIRECTORY',
                                size: null,
                            },
                        ],
                        truncated: false,
                        nextCursor: null,
                    },
                }),
            );
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        await expect(client.roots()).resolves.toEqual([{ id: 'workspace', displayName: 'Workspace', writable: true }]);
        await expect(client.listDirectory({ rootId: 'workspace', relativePath: '' })).resolves.toMatchObject({
            entries: [{ relativePath: 'disks', kind: 'DIRECTORY' }],
        });
        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/files/list',
            expect.objectContaining({
                body: JSON.stringify({
                    directory: { rootId: 'workspace', relativePath: '' },
                    limit: 200,
                    cursor: null,
                }),
            }),
        );
    });

    it('inspects one selected directory as a media source', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(jsonResponse({ data: { mediaSourceKind: 'DIRECTORY' } }));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });
        const directory = { rootId: 'workspace', relativePath: 'objects' };

        await expect(client.inspectMediaSource(directory)).resolves.toBe('DIRECTORY');
        expect(fetchMock).toHaveBeenCalledWith(
            'http://localhost/api/v1/files/media-source/inspect',
            expect.objectContaining({ body: JSON.stringify({ directory }) }),
        );
    });

    it('uses typed sandbox references for directory and entry mutations', async () => {
        const metadata = {
            rootId: 'workspace',
            relativePath: 'Imports',
            kind: 'DIRECTORY',
            size: null,
            writable: true,
        };
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(jsonResponse({ data: metadata }, 201))
            .mockResolvedValueOnce(jsonResponse({ data: { ...metadata, relativePath: 'Renamed' } }))
            .mockResolvedValueOnce(jsonResponse({ data: { deleted: true } }));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        await client.createDirectory({ rootId: 'workspace', relativePath: '' }, 'Imports');
        await client.renameEntry({ rootId: 'workspace', relativePath: 'Imports' }, 'Renamed');
        await client.deleteEntry({ rootId: 'workspace', relativePath: 'Renamed' });

        expect(fetchMock).toHaveBeenNthCalledWith(
            1,
            'http://localhost/api/v1/filesystem/directories',
            expect.objectContaining({
                method: 'POST',
                body: JSON.stringify({
                    parent: { rootId: 'workspace', relativePath: '' },
                    name: 'Imports',
                }),
            }),
        );
        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/filesystem/entries',
            expect.objectContaining({
                method: 'PATCH',
                body: JSON.stringify({
                    entry: { rootId: 'workspace', relativePath: 'Imports' },
                    name: 'Renamed',
                }),
            }),
        );
        expect(fetchMock).toHaveBeenNthCalledWith(
            3,
            'http://localhost/api/v1/filesystem/entries?rootId=workspace&relativePath=Renamed',
            expect.objectContaining({ method: 'DELETE', body: undefined }),
        );
    });

    it('manages persisted workspaces with revision-controlled requests', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        state: 'NO_AVAILABLE_WORKSPACE',
                        revision: 0,
                        workspaces: [],
                        configurationIssue: null,
                    },
                }),
            )
            .mockResolvedValueOnce(
                jsonResponse(
                    {
                        data: {
                            id: 'workspace-a',
                            displayName: 'Samples',
                            path: '/srv/samples',
                            writable: true,
                            effectiveWritable: true,
                            status: 'AVAILABLE',
                            issue: null,
                        },
                    },
                    201,
                ),
            )
            .mockResolvedValueOnce(new Response(null, { status: 204 }));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        await expect(client.workspaces()).resolves.toMatchObject({ state: 'NO_AVAILABLE_WORKSPACE', revision: 0 });
        await client.createWorkspace({ displayName: 'Samples', path: '/srv/samples', writable: true, revision: 0 });
        await client.removeWorkspace('workspace-a', 1);

        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/workspaces',
            expect.objectContaining({
                method: 'POST',
                body: JSON.stringify({ displayName: 'Samples', path: '/srv/samples', writable: true, revision: 0 }),
            }),
        );
        expect(fetchMock).toHaveBeenNthCalledWith(
            3,
            'http://localhost/api/v1/workspaces/workspace-a',
            expect.objectContaining({
                method: 'DELETE',
                body: JSON.stringify({ revision: 1 }),
            }),
        );
    });

    it('coalesces concurrent workspace snapshots without retaining stale results', async () => {
        let resolveFirst!: (response: Response) => void;
        const firstResponse = new Promise<Response>((resolve) => {
            resolveFirst = resolve;
        });
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockReturnValueOnce(firstResponse)
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        state: 'READY',
                        revision: 2,
                        workspaces: [],
                        configurationIssue: null,
                    },
                }),
            );
        const connection = { baseUrl: 'http://localhost/api/v1', bearerToken: 'coalescing-token' };
        const firstClient = new AxklibHttpApiClient(connection);
        const secondClient = new AxklibHttpApiClient(connection);

        const first = firstClient.workspaces();
        const second = secondClient.workspaces();
        expect(fetchMock).toHaveBeenCalledTimes(1);
        resolveFirst(
            jsonResponse({
                data: {
                    state: 'READY',
                    revision: 1,
                    workspaces: [],
                    configurationIssue: null,
                },
            }),
        );

        await expect(Promise.all([first, second])).resolves.toEqual([
            expect.objectContaining({ revision: 1 }),
            expect.objectContaining({ revision: 1 }),
        ]);
        await expect(firstClient.workspaces()).resolves.toMatchObject({ revision: 2 });
        expect(fetchMock).toHaveBeenCalledTimes(2);
    });

    it('uploads admitted client files in bounded chunks and completes the temporary UploadRef', async () => {
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse(
                    {
                        data: {
                            uploadId: 'upload-1',
                            filename: 'sample.wav',
                            kind: 'AUDIO',
                            mediaType: 'audio/wav',
                            declaredSize: 5,
                            receivedSize: 0,
                            state: 'RECEIVING',
                            expiresInSeconds: 600,
                        },
                    },
                    201,
                ),
            )
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        uploadId: 'upload-1',
                        filename: 'sample.wav',
                        kind: 'AUDIO',
                        mediaType: 'audio/wav',
                        declaredSize: 5,
                        receivedSize: 3,
                        state: 'RECEIVING',
                        expiresInSeconds: 600,
                    },
                }),
            )
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        uploadId: 'upload-1',
                        filename: 'sample.wav',
                        kind: 'AUDIO',
                        mediaType: 'audio/wav',
                        declaredSize: 5,
                        receivedSize: 5,
                        state: 'RECEIVING',
                        expiresInSeconds: 600,
                    },
                }),
            )
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        uploadId: 'upload-1',
                        filename: 'sample.wav',
                        kind: 'AUDIO',
                        mediaType: 'audio/wav',
                        declaredSize: 5,
                        receivedSize: 5,
                        state: 'READY',
                        expiresInSeconds: 600,
                    },
                }),
            );
        const progress = vi.fn();
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        const result = await client.uploadBlob(
            new Blob(['12345'], { type: 'audio/wav' }),
            {
                filename: 'sample.wav',
                kind: 'AUDIO',
            },
            { chunkBytes: 3, onProgress: progress },
        );

        expect(result).toMatchObject({ uploadId: 'upload-1', state: 'READY' });
        expect(progress.mock.calls).toEqual([
            [3, 5],
            [5, 5],
        ]);
        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/uploads/upload-1',
            expect.objectContaining({
                body: expect.any(Blob),
                headers: expect.objectContaining({ 'Upload-Offset': '0', 'Content-Type': 'application/octet-stream' }),
            }),
        );
    });

    it('binds ranged downloads to the revision returned by HEAD', async () => {
        const response = new Response('bytes', {
            status: 206,
            headers: { 'Content-Range': 'bytes 2-6/10', ETag: '"revision-1"' },
        });
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                new Response(null, { status: 200, headers: { 'Content-Length': '10', ETag: '"revision-1"' } }),
            )
            .mockResolvedValueOnce(response);
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        const metadata = await client.inspectDownload({
            rootId: 'workspace',
            relativePath: 'exports/out.wav',
        });
        const opened = await client.openDownload(
            { rootId: 'workspace', relativePath: 'exports/out.wav' },
            {
                start: 2,
                end: 6,
            },
            metadata.revision,
        );

        expect(metadata).toEqual({ size: 10, revision: '"revision-1"' });
        expect(opened.body).not.toBeNull();
        expect(fetchMock).toHaveBeenNthCalledWith(
            1,
            'http://localhost/api/v1/files/content?rootId=workspace&relativePath=exports%2Fout.wav',
            expect.objectContaining({
                method: 'HEAD',
                headers: expect.objectContaining({ Authorization: 'Bearer token' }),
            }),
        );
        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/files/content?rootId=workspace&relativePath=exports%2Fout.wav',
            expect.objectContaining({
                headers: expect.objectContaining({
                    Authorization: 'Bearer token',
                    Range: 'bytes=2-6',
                    'If-Match': '"revision-1"',
                }),
            }),
        );
    });

    it('streams and explicitly deletes a bounded directory archive', async () => {
        const snapshot = {
            archiveId: 'archive-1',
            filename: 'sfz-export.tar',
            sizeBytes: 2048,
            entryCount: 2,
            expiresInSeconds: 300,
            contentPath: '/api/v1/download-archives/archive-1/content',
        };
        const fetchMock = vi
            .spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                new Response('tar-bytes', { status: 200, headers: { 'Content-Type': 'application/x-tar' } }),
            )
            .mockResolvedValueOnce(new Response(null, { status: 204 }));
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        const opened = await client.openDirectoryArchive(snapshot);
        await client.deleteDirectoryArchive(snapshot);

        expect(await opened.text()).toBe('tar-bytes');
        expect(fetchMock).toHaveBeenNthCalledWith(
            1,
            'http://localhost/api/v1/download-archives/archive-1/content',
            expect.objectContaining({ headers: expect.objectContaining({ Authorization: 'Bearer token' }) }),
        );
        expect(fetchMock).toHaveBeenNthCalledWith(
            2,
            'http://localhost/api/v1/download-archives/archive-1/content',
            expect.objectContaining({ method: 'DELETE' }),
        );
    });

    it.each([
        ['invalid JSON', '{'],
        ['binary data', new Blob(['event'])],
        [
            'invalid sequence',
            JSON.stringify({
                schemaVersion: '1',
                eventId: 'event-1',
                sequence: 0,
                jobId: 'job-1',
                operationId: 'create.hds',
                type: 'progress',
                timestampUnixMs: 1,
                state: 'RUNNING',
                progress: null,
                outputLines: [],
                jobUrl: '/api/v1/jobs/job-1',
            }),
        ],
        [
            'malformed terminal event',
            JSON.stringify({
                schemaVersion: '1',
                sequence: 1,
                jobId: 'job-1',
                operationId: 'create.hds',
                type: 'completed',
                timestampUnixMs: 1,
                state: 'COMPLETED',
                progress: null,
                outputLines: [],
                jobUrl: '/api/v1/jobs/job-1',
            }),
        ],
        [
            'invalid outputLines stream',
            JSON.stringify({
                schemaVersion: '1',
                eventId: 'event-3',
                sequence: 1,
                jobId: 'job-1',
                operationId: 'create.hds',
                type: 'output',
                timestampUnixMs: 1,
                state: 'RUNNING',
                progress: null,
                outputLines: [{ lineNumber: 1, stream: 'INVALID', text: 'bad' }],
                jobUrl: '/api/v1/jobs/job-1',
            }),
        ],
    ])('closes the event socket on %s', async (_, payload) => {
        ProtocolWebSocket.instances.length = 0;
        vi.stubGlobal('WebSocket', ProtocolWebSocket as unknown as typeof WebSocket);
        vi.spyOn(globalThis, 'fetch').mockResolvedValueOnce(
            jsonResponse({
                data: {
                    ticket: 'ticket-1',
                    websocketUrl: '/api/v1/events',
                    subprotocol: 'axklib.events.v1',
                },
            }),
        );
        const client = new AxklibHttpApiClient({ baseUrl: 'http://localhost/api/v1', bearerToken: 'token' });

        const connection = await client.connectEvents(() => undefined);
        await connection.opened;
        const socket = ProtocolWebSocket.instances[0]!;
        socket.message(payload);

        expect(socket.close).toHaveBeenCalledWith(1002, 'Invalid job event');
    });

    it('tracks physical device writes via options.trackedImageId when request input omits imageId', async () => {
        vi.spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        apiVersion: 'v1',
                        operations: [
                            {
                                id: 'images.package_import',
                                method: 'POST',
                                route: '/api/v1/image-session-package-imports',
                                operationClass: 'WRITE',
                                implemented: true,
                            },
                        ],
                    },
                }),
            )
            .mockResolvedValueOnce(jsonResponse({ data: { jobId: 'job-usb-1' } }, 202));
        const client = new AxklibHttpApiClient(
            { baseUrl: 'http://localhost/api/v1', bearerToken: 'token' },
            localStorage,
        );
        client.deviceWrites.bind('usb-image-1', {
            kind: 'device',
            reference: { sessionId: 'dev-1', targetId: 'target-1' },
            displayName: 'USB Disk',
        });

        await client.invoke(
            'images.package_import',
            { planToken: 'plan-1' },
            { idempotencyKey: 'idem-usb-1', trackedImageId: 'usb-image-1' },
        );

        expect(client.deviceWrites.pending()).toEqual([
            expect.objectContaining({
                operationId: 'idem-usb-1',
                operation: 'images.package_import',
                jobId: 'job-usb-1',
            }),
        ]);
        client.deviceWrites.terminal('job-usb-1');
    });

    it('reconciles device write tracking on definite HTTP 4xx refusals so subsequent writes stay unblocked', async () => {
        vi.spyOn(globalThis, 'fetch')
            .mockResolvedValueOnce(
                jsonResponse({
                    data: {
                        apiVersion: 'v1',
                        operations: [
                            {
                                id: 'images.package_import',
                                method: 'POST',
                                route: '/api/v1/image-session-package-imports',
                                operationClass: 'WRITE',
                                implemented: true,
                            },
                        ],
                    },
                }),
            )
            .mockResolvedValueOnce(
                jsonResponse({ error: { code: 'revision_conflict', message: 'Stale revision' } }, 409),
            )
            .mockResolvedValueOnce(jsonResponse({ data: { jobId: 'job-usb-2' } }, 202));
        const client = new AxklibHttpApiClient(
            { baseUrl: 'http://localhost/api/v1', bearerToken: 'token' },
            localStorage,
        );
        client.deviceWrites.bind('usb-image-1', {
            kind: 'device',
            reference: { sessionId: 'dev-1', targetId: 'target-1' },
            displayName: 'USB Disk',
        });

        await expect(
            client.invoke(
                'images.package_import',
                { planToken: 'plan-stale' },
                { idempotencyKey: 'idem-409', trackedImageId: 'usb-image-1' },
            ),
        ).rejects.toMatchObject({ code: 'revision_conflict', status: 409 });
        expect(client.deviceWrites.pending()).toEqual([]);

        await client.invoke(
            'images.package_import',
            { planToken: 'plan-fresh' },
            { idempotencyKey: 'idem-ok', trackedImageId: 'usb-image-1' },
        );
        expect(client.deviceWrites.pending()).toHaveLength(1);
        client.deviceWrites.terminal('job-usb-2');
    });
});
