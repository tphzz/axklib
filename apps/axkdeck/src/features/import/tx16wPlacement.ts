import type { ClientUploadSource } from '../../lib/clientUploadSource';
import type { FileLocation } from '../../lib/storageLocations';
import { tx16wDiskMediaType } from '../../lib/tx16wImport';
import type { VolumeImportDestination } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { floppyVolumeName } from './floppySelection';
import { importDestination, initialImportDestination, type ImportDestinations } from './packageDestinations';
import { tx16wSourceKey } from './tx16wCompanions';

export type PlacementOptions = Pick<ImportDestinations, 'partitions' | 'volumes'>;

export function admittedTx16wSources(
    files: (ClientUploadSource | FileLocation)[],
): (ClientUploadSource | FileLocation)[] {
    const seen = new Set<string | object>();
    return files.filter((source) => {
        if (tx16wDiskMediaType(tx16wSourceName(source)) === null || seen.has(tx16wSourceKey(source))) return false;
        seen.add(tx16wSourceKey(source));
        return true;
    });
}

export function validateTx16wSources(
    files: (ClientUploadSource | FileLocation)[],
    emptyMessage: string,
): { admitted: (ClientUploadSource | FileLocation)[]; error?: string } {
    const admitted = admittedTx16wSources(files);
    if (files.some((source) => tx16wDiskMediaType(tx16wSourceName(source)) === null) || admitted.length === 0) {
        return { admitted: [], error: emptyMessage };
    }
    if (
        admitted.some(
            (source) =>
                !isTx16wFileLocation(source) &&
                (!Number.isSafeInteger(source.size) || source.size < 0 || source.size > 4 * 1024 * 1024),
        )
    ) {
        return { admitted: [], error: 'Each TX16W disk image must be at most 4 MiB' };
    }
    return { admitted };
}

export function isTx16wFileLocation(source: ClientUploadSource | FileLocation): source is FileLocation {
    return 'kind' in source && source.kind === 'server-file';
}

export function tx16wSourceName(source: ClientUploadSource | FileLocation): string {
    return isTx16wFileLocation(source)
        ? (source.reference.relativePath.split('/').at(-1) ?? source.displayName)
        : source.name;
}

export function suggestedVolume(source: string) {
    return floppyVolumeName('', source.split(' + ')[0], 'file');
}

export function droppedPlacement(item: DiskTreeItem | null, source: string): VolumeImportDestination | null {
    const initial = initialImportDestination(item);
    return (
        initial &&
        importDestination(initial.mode, initial.partitionIndex, initial.volumeName || suggestedVolume(source))
    );
}

export function placementError(
    target: VolumeImportDestination | null,
    { partitions, volumes }: PlacementOptions,
): string {
    if (!target || !partitions.some((p) => p.partitionIndex === target.partitionIndex)) return 'Choose a partition.';
    const exists = volumes.some(
        (v) => v.partitionIndex === target.partitionIndex && v.volumeName === target.volumeName,
    );
    if (target.kind === 'EXISTING_VOLUME') return exists ? '' : 'Choose an existing volume.';
    if (!target.volumeName) return 'Enter a volume name.';
    if (!importDestination('create', target.partitionIndex, target.volumeName))
        return 'Use 1 to 16 printable ASCII characters, without leading or trailing spaces.';
    if (['PRF3', 'sfserrlog', 'sfserram'].includes(target.volumeName)) return 'This name is reserved.';
    return exists ? 'Name already exists in this partition.' : '';
}
