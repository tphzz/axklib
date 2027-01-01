import type { WaveformPreviewQueue } from '../../lib/audio/waveformPreviewQueue';
import type { SelectionReadScheduler } from '../../lib/audio/selectionReadScheduler';
import type { ImageTransport } from '../../lib/transport';
import type { SampleStructureItem, WaveDataItem } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { CatalogWorkflow } from '../catalog/workflow.svelte';

export type PreviewTarget =
    { kind: 'wave-data'; objectId: string; itemId: string } | { kind: 'sample'; objectId: string };

export class AuditionPreviewLoader {
    private readonly pending = new Set<string>();
    private readonly failed = new Set<string>();

    constructor(
        private readonly queue: WaveformPreviewQueue,
        private readonly selectionReads: SelectionReadScheduler,
        private readonly transport: ImageTransport,
        private readonly catalog: CatalogWorkflow,
        private readonly sessionId: () => number | null,
        private readonly setStatus: (status: string) => void,
    ) {}

    reset(): void {
        this.queue.reset();
        this.pending.clear();
        this.failed.clear();
        this.catalog.samplePreviewStates = {};
    }

    requestWaveData(item: WaveDataItem, bins = 1024, intent: 'SELECTED' | 'REFINEMENT' = 'REFINEMENT'): void {
        const requestKey = `${item.objectKey}/${bins}`;
        if (
            this.sessionId() === null ||
            (item.previewState === 'ready' && item.waveform.length >= Math.min(bins, item.object.storedFrameCount)) ||
            this.pending.has(requestKey) ||
            this.failed.has(item.objectKey)
        ) {
            return;
        }
        this.pending.add(requestKey);
        this.catalog.waveData = this.catalog.waveData.map((candidate) =>
            candidate.id === item.id && candidate.previewState !== 'ready'
                ? { ...candidate, previewState: 'loading' }
                : candidate,
        );
        this.load({ kind: 'wave-data', objectId: item.objectKey, itemId: item.id }, bins, intent);
    }

    requestSample(item: SampleStructureItem): void {
        const state = this.catalog.samplePreviewStates[item.objectId];
        if (
            this.sessionId() === null ||
            state?.previewState === 'ready' ||
            this.pending.has(item.objectId) ||
            this.failed.has(item.objectId)
        ) {
            return;
        }
        this.pending.add(item.objectId);
        this.catalog.samplePreviewStates = {
            ...this.catalog.samplePreviewStates,
            [item.objectId]: { preview: null, previewState: 'loading' },
        };
        this.load({ kind: 'sample', objectId: item.objectId }, 1024);
    }

    private load(target: PreviewTarget, bins: number, intent: 'SELECTED' | 'REFINEMENT' = 'SELECTED'): void {
        const sessionId = this.sessionId();
        if (sessionId === null) return;
        const identity = this.transport.audioIdentity(sessionId);
        const key = target.kind === 'wave-data' ? `${target.objectId}/${bins}` : target.objectId;
        this.queue.request(
            sessionId,
            target.objectId,
            bins,
            (preview) => {
                this.pending.delete(key);
                this.selectionReads.previewReady(sessionId, target.objectId, preview);
                if (target.kind === 'wave-data') {
                    const lane = preview.lanes[0];
                    if (!lane || lane.sourceObjectId !== target.objectId)
                        throw new Error('Wave Data preview did not return its physical waveform lane');
                    this.catalog.waveData = this.catalog.waveData.map((candidate) =>
                        candidate.id === target.itemId && candidate.waveform.length <= lane.bins.length
                            ? { ...candidate, waveform: lane.bins, previewState: 'ready' }
                            : candidate,
                    );
                } else {
                    this.catalog.samplePreviewStates = {
                        ...this.catalog.samplePreviewStates,
                        [target.objectId]: { preview, previewState: 'ready' },
                    };
                }
            },
            (error) => {
                this.pending.delete(key);
                this.selectionReads.previewReady(sessionId, target.objectId, identity);
                this.failed.add(target.objectId);
                if (target.kind === 'wave-data') {
                    this.catalog.waveData = this.catalog.waveData.map((candidate) =>
                        candidate.id === target.itemId && candidate.previewState !== 'ready'
                            ? { ...candidate, previewState: 'failed' }
                            : candidate,
                    );
                } else {
                    this.catalog.samplePreviewStates = {
                        ...this.catalog.samplePreviewStates,
                        [target.objectId]: { preview: null, previewState: 'failed' },
                    };
                }
                this.setStatus(userFacingMessage(error));
            },
            { intent, cancelled: () => this.pending.delete(key) },
        );
    }
}
