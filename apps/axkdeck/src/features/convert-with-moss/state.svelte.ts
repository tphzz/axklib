import { getContext, setContext } from 'svelte';
import {
    groupConvertWithMossFormats,
    isConvertWithMossExportReady,
    isConvertWithMossImportReady,
    type ConvertWithMossFormatDescriptor,
    type ConvertWithMossFormatGroup,
    type ConvertWithMossSettings,
} from '../../lib/convertWithMoss';
import type { ImageTransport } from '../../lib/transport';
import type { DiskTreeItem, PackageExportObject } from '../../lib/types';
import { userFacingMessage } from '../../lib/userFacingMessage';

export const convertWithMossContextKey = Symbol('axkdeck.convertWithMoss');

export class ConvertWithMossState {
    settings = $state<ConvertWithMossSettings | null>(null);
    loading = $state(false);
    loaded = $state(false);
    error = $state('');
    private generation = 0;

    constructor(private readonly transport: ImageTransport) {}

    readonly available = $derived(this.settings?.status === 'AVAILABLE');
    readonly supportsImport = $derived(isConvertWithMossImportReady(this.settings));
    readonly supportsExport = $derived(isConvertWithMossExportReady(this.settings));
    readonly configurationEditable = $derived(this.settings?.configurationEditable ?? false);
    readonly importGroups = $derived<ConvertWithMossFormatGroup[]>(
        this.supportsImport && this.settings ? groupConvertWithMossFormats(this.settings.importSourceFormats) : [],
    );
    readonly exportGroups = $derived<ConvertWithMossFormatGroup[]>(
        this.supportsExport && this.settings ? groupConvertWithMossFormats(this.settings.exportDestinationFormats) : [],
    );

    async load(): Promise<ConvertWithMossSettings | null> {
        if (this.transport.connectionMode === 'unavailable') return null;
        const generation = ++this.generation;
        this.loading = true;
        this.error = '';
        try {
            const settings = await this.transport.convertWithMossSettings();
            if (generation !== this.generation) return null;
            this.settings = settings;
            this.loaded = true;
            return settings;
        } catch (reason) {
            if (generation !== this.generation) return null;
            this.error = userFacingMessage(reason);
            return null;
        } finally {
            if (generation === this.generation) this.loading = false;
        }
    }

    async refresh(): Promise<ConvertWithMossSettings | null> {
        if (this.transport.connectionMode === 'unavailable') return null;
        const generation = ++this.generation;
        this.loading = true;
        this.error = '';
        try {
            const settings = await this.transport.refreshConvertWithMossSettings();
            if (generation !== this.generation) return null;
            this.settings = settings;
            this.loaded = true;
            return settings;
        } catch (reason) {
            if (generation !== this.generation) return null;
            this.error = userFacingMessage(reason);
            return null;
        } finally {
            if (generation === this.generation) this.loading = false;
        }
    }

    applySettings(next: ConvertWithMossSettings): void {
        ++this.generation;
        this.settings = next;
        this.loaded = true;
        this.loading = false;
        this.error = '';
    }
}

export interface ConvertWithMossContext {
    readonly state: ConvertWithMossState;
    readonly isDesktop: boolean;
    readonly transport: ImageTransport;
    startImport: (format: ConvertWithMossFormatDescriptor, target: DiskTreeItem | null) => void;
    startTreeExport: (format: ConvertWithMossFormatDescriptor, item: DiskTreeItem) => void;
    startObjectExport: (format: ConvertWithMossFormatDescriptor, objects: PackageExportObject[]) => void;
}

export function provideConvertWithMoss(context: ConvertWithMossContext): ConvertWithMossContext {
    return setContext(convertWithMossContextKey, context);
}

export function useConvertWithMoss(): ConvertWithMossContext | null {
    return getContext<ConvertWithMossContext | undefined>(convertWithMossContextKey) ?? null;
}
