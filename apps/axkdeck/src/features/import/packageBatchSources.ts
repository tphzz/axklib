import type { ClientUploadSource } from '../../lib/clientUploadSource';
import type { StagedConvertWithMossPackage } from '../../lib/convertWithMoss';
import { nativeFileSource } from '../../lib/nativeFileSource';
import { packageImportExtensionSetCopy, packageImportUploadKind } from '../../lib/packageImportMedia';
import {
    stagedConvertWithMossPackageLocation,
    type ClientUploadLocation,
    type InputFileLocation,
} from '../../lib/storageLocations';
import type { ImageTransport } from '../../lib/transport';
import type { BatchPackageItem, PackageBatchImportRequest } from './packageBatchTypes';
import type { DiskTreeItem } from '../../lib/types';
import { initialImportDestination, type ImportDestinations } from './packageDestinations';

export interface BatchPackageSource {
    source: InputFileLocation;
    sourceName: string;
    upload: ClientUploadLocation | null;
    localPath: string | null;
}

export function createInitialPackageBatchRequest(
    item: DiskTreeItem | null,
    destinations: ImportDestinations,
): PackageBatchImportRequest {
    const destination = initialImportDestination(item) ?? {
        mode: 'existing' as const,
        partitionIndex: destinations.partitions[0]?.partitionIndex ?? null,
        volumeName: '',
    };
    return {
        item,
        canChangeSources: true,
        stagedConvertWithMossOrigin: null,
        items: [],
        plan: null,
        destinationStrategy: item?.kind === 'partition' ? 'separate' : 'shared',
        destinationMode: destination.mode,
        destinationPartitionIndex: destination.partitionIndex,
        destinationVolumeName: destination.volumeName,
        volumeNames: {},
        renames: {},
        programSlots: {},
        opaqueSequenceActions: {},
        hasUnvalidatedChanges: false,
        status: 'choosing',
        completedFiles: 0,
        totalFiles: 0,
        progress: 0,
        error: '',
    };
}

export function buildStagedConvertWithMossItems(
    generation: number,
    stagedImportId: string,
    packages: readonly StagedConvertWithMossPackage[],
): BatchPackageItem[] {
    return packages.map((pkg, index) => ({
        id: `cwm-${generation}-${index}`,
        selected: true,
        source: stagedConvertWithMossPackageLocation(stagedImportId, pkg.stagedPackageId, pkg.sourceFilename),
        sourceName: pkg.sourceFilename,
        inspection: pkg.inspection,
        upload: null,
        localPath: null,
    }));
}

interface UploadCallbacks {
    progress: (completedFiles: number, currentProgress: number) => void;
}

export async function uploadLocalPackageSources(
    transport: ImageTransport,
    paths: readonly string[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    const extensions = packageImportExtensionSetCopy();
    const files = await Promise.all(
        paths.map(async (path) => ({
            file: await nativeFileSource(path, extensions, 'application/octet-stream'),
            localPath: path,
        })),
    );
    return uploadPackageSources(transport, files, signal, callbacks);
}

export async function uploadDroppedPackageSources(
    transport: ImageTransport,
    files: readonly ClientUploadSource[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    return uploadPackageSources(
        transport,
        files.map((file) => ({ file, localPath: null })),
        signal,
        callbacks,
    );
}

async function uploadPackageSources(
    transport: ImageTransport,
    files: readonly { file: ClientUploadSource; localPath: string | null }[],
    signal: AbortSignal,
    callbacks: UploadCallbacks,
): Promise<BatchPackageSource[]> {
    const staged: BatchPackageSource[] = [];
    try {
        for (const [index, item] of files.entries()) {
            const uploadKind = packageImportUploadKind(item.file.name);
            if (!uploadKind) throw new Error(`${item.file.name} is not a supported package or A3K archive`);
            const upload = await transport.uploadClientFile(
                item.file,
                uploadKind,
                (sent, total) => callbacks.progress(index, total === 0 ? 0 : sent / total),
                signal,
            );
            staged.push({
                source: upload,
                sourceName: item.file.name,
                upload,
                localPath: item.localPath,
            });
            callbacks.progress(index + 1, 0);
        }
        return staged;
    } catch (error) {
        await Promise.all(staged.map((item) => transport.releaseClientUpload(item.upload!).catch(() => undefined)));
        throw error;
    }
}
