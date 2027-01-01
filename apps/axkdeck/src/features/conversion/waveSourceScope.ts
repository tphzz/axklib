import { collectPages } from '../../lib/pagination';
import type { DiskTreeItem } from '../../lib/types';
import type { ImageTransport } from '../../lib/transport';
import { formatWaveSummary } from './waveDiskHelpers';

export interface WaveSourceMeta {
    location: string;
    summary?: string;
}

export interface WaveSourceScope {
    kind: 'image' | 'volume';
    label: string;
    locations(signal: AbortSignal): Promise<Map<string, string>>;
    meta?(signal: AbortSignal): Promise<Map<string, WaveSourceMeta>>;
}

export function waveSourceScope(
    transport: Pick<ImageTransport, 'objectPage'>,
    sessionId: number,
    item?: DiskTreeItem,
): WaveSourceScope {
    const kind = item?.kind === 'volume' ? 'volume' : 'image';
    const scopeId = kind === 'image' ? undefined : item?.id;
    const partition = item?.partitionIndex === undefined ? '' : `Partition ${item.partitionIndex + 1}`;
    const label = kind === 'volume' ? [partition, item?.name].filter(Boolean).join(' / ') : '';

    async function loadMeta(signal: AbortSignal): Promise<Map<string, WaveSourceMeta>> {
        const rows = await collectPages(
            async (offset, limit) => {
                const page = await transport.objectPage(sessionId, offset, limit, { scopeId, objectType: 'SMPL' });
                return { items: page.objects, totalCount: page.totalCount };
            },
            { key: (row) => row.key, pageSize: 200, cancelled: () => signal.aborted },
        );
        signal.throwIfAborted();
        const entries = new Map<string, WaveSourceMeta>(),
            counts = new Map<string, number>();
        for (const row of rows) {
            const loc = [
                row.partitionName || `Partition ${row.partitionIndex + 1}`,
                row.volumeName,
                row.directoryEntryName || row.name,
            ]
                .filter(Boolean)
                .join(' / ');
            const summary = formatWaveSummary(row.sampleRate, row.storedSizeBytes) || undefined;
            entries.set(row.key, { location: loc, summary });
            counts.set(loc, (counts.get(loc) ?? 0) + 1);
        }
        for (const [key, entry] of entries) {
            if (counts.get(entry.location)! > 1) entries.set(key, { ...entry, location: `${entry.location} · ${key}` });
        }
        return entries;
    }

    return {
        kind,
        label,
        meta: loadMeta,
        locations: async (signal) => {
            const meta = await loadMeta(signal);
            return new Map([...meta].map(([key, value]) => [key, value.location]));
        },
    };
}
