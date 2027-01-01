import type { AxklibHttpApiClient } from './httpApiClient';
import type { components } from './generated/axklibApiV1';
import type { HttpJobController } from './httpJobController';
import type { InputFileLocation } from './storageLocations';
import { randomIdempotencyKey, serverInput } from './httpTransportWire';
import type { JobState } from './transport';
import type { FilesystemEdit, FilesystemImportEntry, FilesystemPage, FilesystemQuery } from './filesystem';
import type {
    FilesystemExportDestination,
    FilesystemExportInspection,
    FilesystemExportLayout,
} from './filesystemExport';

export function filesystemEditWire(edit: FilesystemEdit) {
    return edit.kind === 'PUT_FILE'
        ? {
              ...edit,
              source:
                  edit.source.kind === 'image-entry'
                      ? { imageEntryRef: edit.source.reference }
                      : serverInput(edit.source),
          }
        : edit;
}

export async function inspectFilesystemInputs(
    client: AxklibHttpApiClient,
    jobs: HttpJobController,
    inputs: InputFileLocation[],
): Promise<JobState> {
    if (!inputs.length || inputs.length > 10000) throw new Error('Choose between 1 and 10000 import inputs');
    const job = await client.invoke<never>('filesystem.inputs.inspect', { inputs: inputs.map(serverInput) });
    if (!jobs.isJob(job)) throw new Error('filesystem.inputs.inspect did not return a job');
    return jobs.map(job);
}

export async function inspectFilesystemImage(
    client: AxklibHttpApiClient,
    jobs: HttpJobController,
    source: InputFileLocation,
): Promise<JobState> {
    const job = await client.invoke<never>('filesystem.images.inspect', { source: serverInput(source) });
    if (!jobs.isJob(job)) throw new Error('filesystem.images.inspect did not return a job');
    return jobs.map(job);
}

export async function startFilesystemImportInspectionOp(
    client: AxklibHttpApiClient,
    jobs: HttpJobController,
    imageId: string,
    expectedRevision: number,
    parentEntryId: string,
    entries: FilesystemImportEntry[],
): Promise<JobState> {
    if (!entries.length || entries.length > 10000) throw new Error('Choose between 1 and 10000 import entries');
    const job = await client.invoke<never>('images.filesystem.import.inspect', {
        imageId,
        expectedRevision,
        parentEntryId,
        entries,
    });
    if (!jobs.isJob(job)) throw new Error('images.filesystem.import.inspect did not return a job');
    return jobs.map(job);
}

export async function inspectFilesystemExportOp(
    client: AxklibHttpApiClient,
    jobs: HttpJobController,
    imageId: string,
    expectedRevision: number,
    entryIds: string[],
    layout: FilesystemExportLayout,
): Promise<FilesystemExportInspection> {
    if (!entryIds.length) throw new Error('At least one filesystem entry is required');
    const result = await client.invoke<FilesystemExportInspection>('images.filesystem.export.inspect', {
        imageId,
        expectedRevision,
        entryIds,
        layout,
    });
    if (jobs.isJob(result)) throw new Error('images.filesystem.export.inspect unexpectedly returned a job');
    return result;
}

export async function startFilesystemExportOp(
    client: AxklibHttpApiClient,
    jobs: HttpJobController,
    imageId: string,
    expectedRevision: number,
    entryIds: string[],
    destination: FilesystemExportDestination,
    layout: FilesystemExportLayout,
): Promise<JobState> {
    if (!entryIds.length) throw new Error('At least one filesystem entry is required');
    const job = await client.invoke<never>(
        'images.filesystem.export',
        { imageId, expectedRevision, entryIds, destination, layout },
        { idempotencyKey: randomIdempotencyKey() },
    );
    if (!jobs.isJob(job)) throw new Error('images.filesystem.export did not return a job');
    return jobs.map(job);
}

export async function queryFilesystemPage(
    client: AxklibHttpApiClient,
    imageId: string,
    revision: number,
    documentId: string | undefined,
    filter: FilesystemQuery,
): Promise<FilesystemPage> {
    const query = new URLSearchParams({ expectedRevision: String(revision), limit: '200' });
    if (documentId) query.set('documentId', documentId);
    for (const [key, value] of Object.entries(filter)) {
        if (value !== undefined) query.set(key, String(value));
    }
    const page = await client.request<components['schemas']['ImageFilesystemPage']>(
        'GET',
        `/images/${encodeURIComponent(imageId)}/filesystem?${query}`,
    );
    const kinds = { ROOT: 'root', PARTITION: 'partition', DIRECTORY: 'directory', FILE: 'file' } as const;
    return { ...page, items: page.items.map((entry) => ({ ...entry, kind: kinds[entry.kind] })) };
}
