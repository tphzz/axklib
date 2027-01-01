<script lang="ts">
    import { tick, untrack } from 'svelte';
    import WorkspaceShell from '../../workspace/WorkspaceShell.svelte';
    import DocumentSelector from '../../workspace/DocumentSelector.svelte';
    import ImageSelector from '../../workspace/ImageSelector.svelte';
    import { sourceLabels } from '../../workspace/sourceLabels';
    import ASeriesPresentation from '../../devices/a-series/Presentation.svelte';
    import Tx16wPresentation from '../../devices/tx16w/Presentation.svelte';
    import type { DevicePresentationState, WorkspaceMode, WorkspacePresentation } from '../../workspace/contracts';
    import type { WorkspaceProps } from './workspaceProps';
    import { FilesController, type FilesContext } from '../../files/controller.svelte';
    import FilesView from './AxklibFilesView.svelte';
    import FilesNavigation from '../../files/FilesNavigation.svelte';
    import FilesInspector from '../../files/FilesInspector.svelte';
    import FilesExportCoordinator from '../../files/FilesExportCoordinator.svelte';
    import ImageActions from '../../../lib/components/ImageActions.svelte';
    import DocumentConverter from '../../conversion/DocumentConverter.svelte';
    import AboutDialog from '../../../lib/components/AboutDialog.svelte';
    import { desktopBuildInfo, type DesktopBuildInfoState } from '../../../lib/desktopBuildInfo';
    import type { FilesystemEntry, FilesystemBinding } from '../../../lib/filesystem';
    import { userFacingMessage } from '../../../lib/userFacingMessage';
    import type { DiskTreeItem } from '../../../lib/types';
    import { ViewMemory, shellViewState } from '../../workspace/viewMemory';
    import { useDevices } from '../../physical-devices/workflow.svelte';
    import { objectEditors } from '../../object-editor/context';
    import { useLowerZone } from '../../lower-zone/context';

    let { mode = $bindable('files'), inspectorOpen = $bindable(true), ...workspace }: WorkspaceProps = $props();
    const devices = useDevices();
    const editors = objectEditors();
    const lowerZone = useLowerZone();
    const document = $derived(workspace.documents.find((item) => item.id === workspace.documentId));
    const source = $derived(workspace.sources.find((item) => item.id === workspace.activeSourceMemberId));
    const documentsForImage = $derived(
        workspace.documents.filter((item) => item.sourceMemberIds.includes(workspace.activeSourceMemberId ?? '')),
    );
    const discoveryForImage = $derived({
        ...workspace.discovery,
        candidates: workspace.discovery.candidates.filter((item) =>
            item.sourceMemberIds.includes(workspace.activeSourceMemberId ?? ''),
        ),
    });
    const imageLabels = $derived(sourceLabels(workspace.sources, workspace.imageLocation?.displayName));
    const filesDriver = $derived(
        workspace.sessionId !== null ? workspace.filesMutations?.(workspace.sessionId) : undefined,
    );
    const exportDriver = $derived(
        workspace.sessionId !== null ? workspace.filesExports?.(workspace.sessionId) : undefined,
    );
    const importDriver = $derived(
        workspace.sessionId !== null ? workspace.filesImports?.(workspace.sessionId) : undefined,
    );
    let files = $state<FilesController | null>(null);
    let previousSession: number | null = null;
    let previousMember: string | null = null;
    const fileContexts = new Map<string, FilesContext>();
    let filesReady: Promise<void> = Promise.resolve();
    let fileExporter = $state<FilesExportCoordinator>();
    let converter = $state<DocumentConverter>();
    let fileView = $state<{
        importRoot(root: FilesystemEntry): void;
        importCommands(root: FilesystemEntry): { label: string; action: () => void }[];
        isBusy(): boolean;
    }>();
    let activePresentation = $state<{
        showObject(id: string): Promise<void>;
        contentScopeId?(): string;
        showScope?(id: string): void;
    }>();
    let revealEntry = $state<FilesystemEntry | null>(null);
    const fileMappings = new Map<string, FilesystemEntry | null>();
    let about = $state<DesktopBuildInfoState | null>(null);
    let buildInfo: ReturnType<typeof desktopBuildInfo> | undefined;
    let mappingGeneration = 0;
    let modeGeneration = 0;
    let previousDocument: string | null = null;
    let viewSource: string | null = null;
    let viewSession: number | null = null;
    const modes = new Map<string, WorkspaceMode>();
    const visitedFilesMembers = new Set<string>();
    const memory = new ViewMemory();
    const remember = $derived(memory.forDocument(workspace.sessionId, workspace.documentId));
    const rememberFiles = $derived(memory.forSource(workspace.sessionId, workspace.activeSourceMemberId));
    const switchBlocked = $derived(
        Boolean(
            workspace.documentSwitchBlocked ||
            workspace.switchingDocument ||
            workspace.imageOpening ||
            fileView?.isBusy() ||
            fileExporter?.isOpen() ||
            converter?.isOpen(),
        ),
    );
    const exportFiles = (entries: FilesystemEntry[]) => fileExporter?.open(files?.revision ?? 0, entries);
    const fileDiagnostics = $derived(source?.diagnostics ?? []);

    $effect(() => {
        if (!lowerZone?.setWorkspaceMeta) return;
        const imageName =
            workspace.imageLocation?.kind === 'device'
                ? workspace.imageLocation.displayName
                : (workspace.imageLocation?.displayName.split(/[\\/]/).at(-1) ?? '');
        const liveUsbAccess = workspace.imageLocation?.kind === 'device' ? (devices?.live.access ?? 'read-only') : null;
        lowerZone.setWorkspaceMeta({
            mode,
            documentFormatId: document?.formatId ?? null,
            workspaceView: workspace.workspaceView,
            imageName,
            volumeName: workspace.selectedSource?.name ?? '',
            liveUsbAccess,
            selection: workspace.editorSelection,
        });
    });

    $effect(() => {
        const location = workspace.imageLocation;
        void workspace.revision;
        void devices?.live.sync(location);
    });
    let lastCapabilityVersion = 0;
    $effect(() => {
        const version = devices?.live.capabilityVersion ?? 0;
        if (version > lastCapabilityVersion) {
            lastCapabilityVersion = version;
            untrack(() => editors?.clear());
        }
    });
    $effect(() => {
        const sessionId = workspace.sessionId;
        const revision = workspace.revision;
        void devices?.live.capabilityVersion;
        const member = source;
        workspace.documentId;
        ++modeGeneration;
        if (sessionId === null || !revision || !member) {
            files = null;
            previousSession = null;
            previousMember = null;
            fileContexts.clear();
            return;
        }
        const context = untrack(() => {
            if (previousSession !== sessionId) {
                fileContexts.clear();
                fileMappings.clear();
            } else if (previousMember && files?.initialized) fileContexts.set(previousMember, files.capture());
            return fileContexts.get(member.id);
        });
        previousSession = sessionId;
        previousMember = member.id;
        const controller = new FilesController(
            {
                inspect: (query) => workspace.transport.filesystem(sessionId, query),
            },
            { sourceMemberId: member.id, filesystemName: member.format },
        );
        files = controller;
        filesReady = controller.initialize(context);
        return () => controller.dispose();
    });
    $effect(() => {
        const id = workspace.documentId;
        const memberId = workspace.activeSourceMemberId;
        const sessionId = workspace.sessionId;
        untrack(() => {
            if (sessionId !== viewSession) {
                modes.clear();
                visitedFilesMembers.clear();
                viewSource = null;
                viewSession = sessionId;
            }
            if (memberId !== viewSource) {
                if (viewSource) modes.set(viewSource, mode);
                viewSource = memberId;
                mode = (memberId ? modes.get(memberId) : undefined) ?? (id ? 'device' : 'files');
            } else if (id && !previousDocument) mode = 'device';
            if (!id) mode = 'files';
            previousDocument = id;
            ++modeGeneration;
        });
    });
    $effect(() => {
        const controller = files;
        const session = workspace.sessionId;
        const documentId = workspace.documentId;
        const objectId = workspace.catalog.inspectorObjectId;
        const revision = workspace.revision;
        const token = ++mappingGeneration;
        revealEntry = null;
        if (!controller?.initialized || !documentId || !objectId || document?.formatId !== 'yamaha.a-series') return;
        const key = JSON.stringify([session, documentId, revision, objectId]);
        if (fileMappings.has(key)) {
            revealEntry = fileMappings.get(key) ?? null;
            return;
        }
        return workspace.audition.selectionReads.afterForeground(() => {
            void locateFile(objectId, documentId)
                .then((entry) => {
                    if (
                        token === mappingGeneration &&
                        workspace.sessionId === session &&
                        controller === files &&
                        workspace.revision === revision
                    ) {
                        revealEntry = entry;
                        if (fileMappings.size >= 256) fileMappings.delete(fileMappings.keys().next().value!);
                        fileMappings.set(key, entry);
                    }
                })
                .catch(() => undefined);
        });
    });
    async function locateFile(objectId: string, documentId: string): Promise<FilesystemEntry | null> {
        if (workspace.sessionId === null) return null;
        const page = await workspace.transport.filesystem(workspace.sessionId, { objectId, documentId, limit: 2 });
        return page.totalCount === 1 ? (page.items[0] ?? null) : null;
    }
    async function resolveFormats(formats: string[]): Promise<void> {
        const otherFormats = workspace.documents
            .filter((item) => !item.sourceMemberIds.includes(workspace.activeSourceMemberId ?? ''))
            .map((item) => item.formatId);
        await workspace.resolveDocuments([...new Set([...otherFormats, ...formats])]);
    }
    async function changeMode(next: WorkspaceMode, synchronizeRoot = true): Promise<void> {
        if (next === mode || (next === 'device' && !document)) return;
        const controller = files;
        const token = ++modeGeneration;
        const documentId = workspace.documentId;
        const memberId = workspace.activeSourceMemberId;
        if (next === 'files') {
            const firstFilesVisit = Boolean(memberId && !visitedFilesMembers.has(memberId));
            const scope = activePresentation?.contentScopeId?.();
            if (synchronizeRoot && firstFilesVisit && scope && documentId && controller) {
                if (!controller.initialized) await filesReady;
                if (token !== modeGeneration || controller !== files || documentId !== workspace.documentId) return;
                if (controller.initialized) {
                    const entry = await controller.lookup({ contentScopeId: scope, documentId }).catch(() => null);
                    if (token !== modeGeneration || controller !== files) return;
                    if (entry) await controller.chooseRoot(entry.rootId);
                }
            }
            await workspace.audition.stop();
            if (token !== modeGeneration || documentId !== workspace.documentId) return;
            if (memberId) visitedFilesMembers.add(memberId);
            workspace.clearSelection();
        }
        mode = next;
    }
    async function revealInFiles(objectId?: string): Promise<void> {
        if (switchBlocked) return;
        const sessionId = workspace.sessionId;
        const documentId = workspace.documentId;
        let token = ++modeGeneration;
        if (!files || !documentId) return;
        const currentObject = objectId ?? workspace.catalog.inspectorObjectId;
        const entry = currentObject ? await locateFile(currentObject, documentId).catch(() => null) : null;
        if (token !== modeGeneration || workspace.documentId !== documentId) return;
        if (!entry) {
            workspace.setStatus('No unique file location is available for this object');
            return;
        }
        if (entry.sourceMemberId !== workspace.activeSourceMemberId) {
            await workspace.selectDocument(documentId, entry.sourceMemberId);
            await tick();
            token = modeGeneration;
        }
        const controller = files;
        await filesReady;
        if (
            !controller ||
            token !== modeGeneration ||
            workspace.sessionId !== sessionId ||
            workspace.documentId !== documentId ||
            workspace.activeSourceMemberId !== entry.sourceMemberId ||
            controller !== files
        )
            return;
        if ((await controller.reveal(entry)) && token === modeGeneration && workspace.documentId === documentId)
            await changeMode('files', false);
    }
    async function showInDevice(binding: FilesystemBinding): Promise<void> {
        if (workspace.documentSwitchBlocked || fileView?.isBusy() || fileExporter?.isOpen()) return;
        const session = workspace.sessionId;
        const token = ++modeGeneration;
        try {
            await workspace.selectDocument(binding.documentId);
            if (
                token !== modeGeneration ||
                workspace.sessionId !== session ||
                workspace.documentId !== binding.documentId
            )
                return;
            mode = 'device';
            await tick();
            if (
                token !== modeGeneration ||
                workspace.sessionId !== session ||
                workspace.documentId !== binding.documentId
            )
                return;
            if (binding.contentScopeId && binding.contentScopeId !== activePresentation?.contentScopeId?.()) {
                activePresentation?.showScope?.(binding.contentScopeId);
                await tick();
                if (
                    token !== modeGeneration ||
                    workspace.sessionId !== session ||
                    workspace.documentId !== binding.documentId
                )
                    return;
            }
            if (binding.objectId) await activePresentation?.showObject(binding.objectId);
            else if (binding.contentScopeId) activePresentation?.showScope?.(binding.contentScopeId);
        } catch (reason) {
            workspace.setStatus(userFacingMessage(reason));
        }
    }
    async function openAbout(): Promise<void> {
        about = { status: 'loading' };
        try {
            const info = await (buildInfo ??= desktopBuildInfo());
            if (about) about = { status: 'ready', buildInfo: info };
        } catch {
            if (about) about = { status: 'error' };
        }
    }
    function convertWaves(item?: DiskTreeItem) {
        const ids = workspace.packageSelection.items.filter((i) => i.kind === 'SMPL').map((i) => i.objectId);
        if (!ids.length && workspace.inspectorSelection?.kind === 'wave-data')
            ids.push(workspace.inspectorSelection.waveData.objectKey);
        void converter?.open(ids, item);
    }
</script>

{#snippet imageActions()}
    <ImageActions
        image={workspace.imageLocation}
        sourceNames={imageLabels.map((item) => item.path)}
        opening={workspace.imageOpening || switchBlocked}
        storageLocationsAvailable={workspace.transport.storageMode === 'server'}
        onopen={workspace.openImage}
        oncreate={workspace.createImage}
        onclose={workspace.closeImage}
        onintegrity={workspace.showImageIntegrity}
        onconvert={converter?.available() ? () => convertWaves() : undefined}
        onmanagelocations={workspace.manageLocations}
    />
{/snippet}
{#snippet documents()}
    <ImageSelector
        sources={workspace.sources}
        selected={workspace.activeSourceMemberId}
        disabled={switchBlocked}
        deviceLabel={workspace.imageLocation?.displayName}
        onselect={workspace.selectImage}
        onerror={workspace.setStatus}
    />
    <DocumentSelector
        documents={documentsForImage}
        selected={workspace.documentId}
        discovery={discoveryForImage}
        disabled={switchBlocked}
        onselect={workspace.selectDocument}
        onresolve={resolveFormats}
    />
{/snippet}
{#snippet fileNavigation()}
    {#if files}<FilesNavigation
            controller={files}
            onexport={exportDriver ? exportFiles : undefined}
            onimport={importDriver ? (root) => fileView?.importRoot(root) : undefined}
            additionalImports={(root) => fileView?.importCommands(root) ?? []}
            exportBlocked={fileExporter?.isOpen() || fileView?.isBusy()}
        />{/if}
{/snippet}
{#snippet fileContent()}
    {#if files}{#key `${workspace.sessionId}:${workspace.activeSourceMemberId}`}<FilesView
                bind:this={fileView}
                controller={files}
                sessionId={workspace.sessionId!}
                documentId={workspace.documentId}
                driver={filesDriver}
                imports={importDriver}
                exports={exportDriver}
                onexport={exportDriver ? exportFiles : undefined}
                exportBlocked={fileExporter?.isOpen()}
                setStatus={workspace.setStatus}
            />{/key}
    {:else}<p class="empty-copy">No source set open</p>{/if}
{/snippet}
{#snippet fileInspector()}
    {#if files}<FilesInspector
            entry={files.selected ?? files.root}
            documents={workspace.documents}
            diagnostics={fileDiagnostics}
            onshowdevice={(binding) => void showInDevice(binding)}
        />{/if}
{/snippet}
{#snippet emptyDevice()}
    <p class="empty-copy">No native document selected</p>
{/snippet}
{#snippet shell(presentation: WorkspacePresentation, state: DevicePresentationState)}
    {#key mode === 'files' ? `files:${workspace.activeSourceMemberId}` : 'device'}
        <WorkspaceShell
            {mode}
            {imageActions}
            documentSelector={documents}
            viewState={(mode === 'files' ? rememberFiles : remember)('shell', shellViewState)}
            isDesktop={workspace.isDesktop}
            bind:inspectorOpen
            lowerOpen={state.lowerOpen}
            onlowerchange={state.setLowerOpen}
            imageName={workspace.imageLocation?.kind === 'device'
                ? workspace.imageLocation.displayName
                : (workspace.imageLocation?.displayName.split(/[\\/]/).at(-1) ?? '')}
            deviceBadge={workspace.imageLocation?.kind === 'device' ? (devices?.live.access ?? 'read-only') : null}
            context={document?.name ?? `${workspace.sources.length} sources`}
            status={workspace.switchingDocument
                ? 'Opening native document'
                : mode === 'device'
                  ? workspace.sourceStatus
                  : files?.error || (files?.busy ? 'Reading filesystem' : 'Files')}
            count={mode === 'device' ? `${document?.objectCount ?? 0} objects` : `${files?.rows.length ?? 0} entries`}
            deviceAvailable={Boolean(document)}
            filesAvailable={Boolean(files?.available || files?.error)}
            onmodechange={(value) => void changeMode(value)}
            onabout={openAbout}
            onsettings={workspace.openSettings}
            presentation={mode === 'device'
                ? presentation
                : { navigation: fileNavigation, content: fileContent, inspector: fileInspector }}
        />
    {/key}
{/snippet}

{#key `${workspace.sessionId}:${workspace.documentId}`}
    {#if document?.formatId === 'yamaha.a-series'}
        <ASeriesPresentation
            bind:this={activePresentation}
            onconvert={converter?.available() && !switchBlocked ? convertWaves : undefined}
            {workspace}
            {remember}
            canRevealFiles={Boolean(revealEntry)}
            onrevealFiles={() => void revealInFiles()}
            children={shell}
        />
    {:else if document?.formatId === 'yamaha.tx16w' || document?.formatId === 'nuedge.typhoon'}
        <Tx16wPresentation
            bind:this={activePresentation}
            transport={workspace.transport}
            sessionId={workspace.sessionId!}
            revision={workspace.revision ?? 0}
            {document}
            {remember}
            sources={workspace.sources}
            onrevealFiles={(id) => void revealInFiles(id)}
            onconvert={workspace.convertDocument}
            visible={mode === 'device'}
            children={shell}
        />
    {:else}
        {@render shell(
            { navigation: emptyDevice, content: emptyDevice },
            { lowerOpen: false, setLowerOpen: () => undefined, showObject: async () => undefined },
        )}
    {/if}
{/key}
{#if about}<AboutDialog state={about} onclose={() => (about = null)} />{/if}
{#if document && workspace.sessionId !== null && workspace.revision !== undefined && document.formatId === 'yamaha.a-series'}
    {#key `${workspace.sessionId}:${document.id}:${workspace.revision}`}
        <DocumentConverter
            bind:this={converter}
            transport={workspace.transport}
            sessionId={workspace.sessionId}
            documentId={document.id}
            revision={workspace.revision}
            sourceFormat={document.formatId}
            sourceName={workspace.imageLocation?.displayName ?? document.name}
            isDesktop={workspace.isDesktop}
            setStatus={workspace.setStatus}
            manageLocations={workspace.manageLocations}
        />
    {/key}
{/if}
{#if exportDriver}{#key workspace.sessionId}<FilesExportCoordinator
            driver={exportDriver}
            setStatus={workspace.setStatus}
            bind:this={fileExporter}
        />{/key}{/if}
