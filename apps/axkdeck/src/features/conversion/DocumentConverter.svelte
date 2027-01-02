<script lang="ts">
    import { untrack } from 'svelte';
    import type { ImageTransport } from '../../lib/transport';
    import type { ConversionProfile } from '../../lib/conversions';
    import { saveClientDownload } from '../../lib/clientFiles';
    import { saveRetainedMedia, selectLocalMediaDestination } from '../../lib/nativeMediaExports';
    import {
        cancelRetainedDirectoryExport,
        saveRetainedDirectoryExport,
        selectLocalDirectoryExportDestination,
    } from '../../lib/nativeDirectoryExports';
    import { PickerController, type PickerRequest } from '../dialogs/picker';
    import PickerDialogHost from '../dialogs/PickerDialogHost.svelte';
    import { waveDiskRoutes, WaveDiskWorkflow } from './waveDiskWorkflow.svelte';
    import { isDiskSetProfile } from './waveDiskHelpers';
    import { waveSourceScope } from './waveSourceScope';
    import type { DiskTreeItem } from '../../lib/types';
    let {
        transport,
        sessionId,
        documentId,
        revision,
        sourceFormat,
        sourceName,
        isDesktop,
        setStatus,
        manageLocations,
    }: {
        transport: ImageTransport;
        sessionId: number;
        documentId: string;
        revision: number;
        sourceFormat: string;
        sourceName: string;
        isDesktop: boolean;
        setStatus: (value: string) => void;
        manageLocations: () => void;
    } = $props();
    let profiles = $state<ConversionProfile[]>([]);
    let pickerRequest = $state<PickerRequest | null>(null);
    const picker = new PickerController((r) => (pickerRequest = r));
    const workflow = new WaveDiskWorkflow(
        untrack(() => transport),
        async (download, name, kind) => {
            if (kind === 'set') {
                if (isDesktop) {
                    const destination = await selectLocalDirectoryExportDestination(name, 'Floppies');
                    if (!destination) return { saved: false };
                    try {
                        const saved = await saveRetainedDirectoryExport(
                            destination.candidateId,
                            download.contentPath,
                            download.sizeBytes,
                        );
                        return {
                            saved: true,
                            revealToken: saved?.revealToken,
                            destinationLabel: destination.directoryName,
                        };
                    } catch (error) {
                        void cancelRetainedDirectoryExport(destination.candidateId).catch(() => undefined);
                        throw error;
                    }
                }
                const archiveName = name.toLowerCase().endsWith('.tar') ? name : `${name}.tar`;
                saveClientDownload({
                    filename: archiveName,
                    blob: await transport.readConversionDownload(download),
                });
                return { saved: true, destinationLabel: archiveName };
            }
            if (isDesktop) {
                const destination = await selectLocalMediaDestination(name);
                if (!destination) return { saved: false };
                const saved = await saveRetainedMedia(
                    destination.candidateId,
                    download.contentPath,
                    download.sizeBytes,
                );
                return {
                    saved: true,
                    revealToken: saved?.revealToken,
                    destinationLabel: destination.filename,
                };
            }
            saveClientDownload({ filename: name, blob: await transport.readConversionDownload(download) });
            return { saved: true, destinationLabel: name };
        },
        (status) => setStatus(status),
    );
    $effect(() => {
        const current = transport;
        let active = true;
        void (async () => {
            try {
                const all = await current.conversionProfiles();
                if (active) profiles = all;
            } catch {
                if (active) profiles = [];
            }
        })();
        return () => {
            active = false;
            picker.dispose();
            workflow.dispose();
        };
    });
    export function available() {
        return waveDiskRoutes(profiles, sourceFormat).length > 0;
    }
    export function isOpen() {
        return !!workflow.request;
    }
    export function open(initial: string[], item?: DiskTreeItem) {
        return workflow.open(
            { kind: 'DOCUMENT', sessionId, documentId, expectedRevision: revision },
            sourceName,
            sourceFormat,
            profiles,
            initial,
            waveSourceScope(transport, sessionId, item),
        );
    }
    async function browse() {
        const request = workflow.request;
        if (!request || workflow.locked || request.phase === 'inspecting') return;
        const expectedSource = request.source;
        const expectedProfileId = request.profile?.id;
        if (isDiskSetProfile(request.profile)) {
            const current = request.delivery.kind === 'server' ? request.delivery.directory?.reference : null;
            const parts = current?.relativePath ? current.relativePath.split('/').filter(Boolean) : [];
            const suggestedName = parts.pop() || 'TX16W Waves';
            const initialDirectory = current ? { rootId: current.rootId, relativePath: parts.join('/') } : null;
            const directory = await picker.chooseLocation(
                'save-directory',
                'Create Yamaha Wave disk set',
                [],
                suggestedName,
                {
                    parentDialog: 'conversion-destination',
                    requireWritableDirectory: true,
                    initialDirectory,
                },
            );
            if (
                directory?.kind === 'server-directory' &&
                workflow.request?.source === expectedSource &&
                workflow.request?.profile?.id === expectedProfileId
            )
                workflow.change({ delivery: { kind: 'server', directory } });
            return;
        }
        const file = await picker.chooseLocation('save-file', 'Create Yamaha Wave disk', ['img'], 'Waves.img', {
            parentDialog: 'conversion-destination',
            requireWritableDirectory: true,
            initialFile: request.delivery.kind === 'server' ? request.delivery.file?.reference : null,
        });
        if (
            file?.kind === 'server-file' &&
            workflow.request?.source === expectedSource &&
            workflow.request?.profile?.id === expectedProfileId
        )
            workflow.change({ delivery: { kind: 'server', file } });
    }
</script>

{#if workflow.request}
    {#await import('./WaveDiskDialog.svelte') then dialog}
        <dialog.default {workflow} request={workflow.request} {browse} />
    {/await}
{/if}
<PickerDialogHost
    {transport}
    request={pickerRequest}
    finish={(selection) => picker.finish(selection)}
    {manageLocations}
/>
