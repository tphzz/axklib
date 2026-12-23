<script lang="ts">
    import { onDestroy, onMount, untrack, type Snippet } from 'svelte';
    import { retainWorkspaceScroll, shellViewState, type ShellViewState } from './viewMemory';
    import Icon from '../../lib/components/Icon.svelte';
    import LayoutControls from '../../lib/components/LayoutControls.svelte';
    import type { WorkspaceMode, WorkspacePresentation } from './contracts';
    import { objectEditors } from '../object-editor/context';
    import { useLowerZone } from '../lower-zone/context';
    import { editorPaneHeight } from './paneLayout';
    import Splitter from '../../lib/components/Splitter.svelte';
    import OpenLogsButton from '../diagnostics/OpenLogsButton.svelte';

    interface Props {
        mode: WorkspaceMode;
        presentation: WorkspacePresentation;
        imageActions: Snippet;
        documentSelector?: Snippet;
        viewState?: ShellViewState;
        imageName?: string;
        context?: string;
        deviceBadge?: 'read-only' | 'read-write' | null;
        status?: string;
        count?: string;
        deviceAvailable?: boolean;
        filesAvailable?: boolean;
        inspectorOpen?: boolean;
        lowerOpen?: boolean;
        isDesktop?: boolean;
        onmodechange: (mode: WorkspaceMode) => void;
        onlowerchange?: (open: boolean) => void;
        onabout?: () => void;
        onsettings?: () => void;
    }
    let {
        mode,
        presentation,
        imageActions,
        documentSelector,
        viewState = shellViewState(),
        imageName = '',
        context = '',
        deviceBadge = null,
        status = '',
        count = '',
        deviceAvailable = true,
        filesAvailable = true,
        inspectorOpen = $bindable(true),
        lowerOpen = $bindable(false),
        isDesktop = false,
        onmodechange,
        onlowerchange,
        onabout = () => undefined,
        onsettings = () => undefined,
    }: Props = $props();
    const retained = untrack(() => viewState);
    let sidebarOpen = $state(retained.sidebarOpen);
    let splitRatio = $state<number | null>(retained.splitRatio);
    let stageHeight = $state(0);
    let mainStage: HTMLElement;
    const settingsTitle = $derived(
        isDesktop ? (/Mac|iPhone|iPad/.test(navigator.platform) ? 'Settings (⌘,)' : 'Settings (Ctrl+,)') : 'Settings',
    );
    const editors = objectEditors();
    const lowerZone = useLowerZone();
    const editorDetached = $derived(Boolean(lowerZone?.detached));
    const dockedLowerVisible = $derived(lowerOpen && Boolean(presentation.lower) && !editorDetached);
    let wasDetached = false;
    $effect(() => {
        const detached = editorDetached;
        if (wasDetached && !detached && presentation.lower && !lowerOpen) {
            lowerOpen = true;
            onlowerchange?.(true);
        }
        wasDetached = detached;
    });
    const playback = $derived(editors?.visible ? undefined : presentation.playback);
    const availableHeight = $derived(Math.max(0, stageHeight - 1 - (playback ? 30 : 0)));
    const lowerHeight = $derived(editorPaneHeight(availableHeight, splitRatio, presentation.lowerPreferredHeight));
    const upperHeight = $derived(availableHeight - lowerHeight);
    onMount(() => {
        const observer = new ResizeObserver(() => (stageHeight = mainStage.clientHeight));
        observer.observe(mainStage);
        stageHeight = mainStage.clientHeight;
        return () => observer.disconnect();
    });
    onDestroy(() => {
        retained.sidebarOpen = sidebarOpen;
        retained.splitRatio = splitRatio;
    });
    function resize(clientY: number): void {
        const bounds = mainStage.getBoundingClientRect();
        const logicalY = ((clientY - bounds.top) / Math.max(1, bounds.height)) * stageHeight;
        splitRatio = Math.max(0, Math.min(1, (logicalY - (playback ? 30 : 0)) / Math.max(1, availableHeight)));
    }
    function resizeKey(key: string): void {
        splitRatio = Math.max(
            0,
            Math.min(
                1,
                key === 'Home'
                    ? 0
                    : key === 'End'
                      ? 1
                      : upperHeight / Math.max(1, availableHeight) + (key === 'ArrowDown' ? 0.03 : -0.03),
            ),
        );
    }
</script>

<div
    use:retainWorkspaceScroll={retained}
    class="app-shell modular-shell"
    class:sidebar-closed={!sidebarOpen}
    class:inspector-closed={!inspectorOpen || !presentation.inspector}
    data-workspace-mode={mode}
>
    <header class="app-header">
        <button class="brand" type="button" aria-label="About axkdeck" title="About axkdeck" onclick={onabout}>
            <strong>axkdeck</strong>
        </button>
        <div class="workspace-image-context">
            {#if deviceBadge}
                <span
                    class="workspace-device-pill"
                    class:workspace-device-pill-rw={deviceBadge === 'read-write'}
                    title={deviceBadge === 'read-write'
                        ? 'Live USB device open for Read & Write — eject before unplugging'
                        : 'USB device open Read-Only'}
                >
                    <Icon name="hard-drive" size={11} />
                    {deviceBadge === 'read-write' ? 'LIVE USB · R/W' : 'USB · R/O'}
                </span>
            {/if}
            {#if documentSelector}{@render documentSelector()}
            {:else}<div class="source-context">
                    <strong title={imageName}>{imageName}</strong><small>{context}</small>
                </div>{/if}
        </div>
        <div class="global-controls">
            <button class="icon-button" type="button" aria-label="Settings" title={settingsTitle} onclick={onsettings}
                ><Icon name="settings" size={17} /></button
            >
            <LayoutControls
                libraryOpen={sidebarOpen}
                editorOpen={lowerOpen && Boolean(presentation.lower)}
                editorAvailable={Boolean(presentation.lower)}
                {editorDetached}
                {inspectorOpen}
                ontogglelibrary={() => (sidebarOpen = !sidebarOpen)}
                ontoggleeditor={() => {
                    lowerOpen = !lowerOpen;
                    onlowerchange?.(lowerOpen);
                }}
                onfocuseditor={() => lowerZone?.focus()}
                onreattacheditor={() => lowerZone?.reattach()}
                ontoggleinspector={() => (inspectorOpen = !inspectorOpen)}
            />
        </div>
        <div class="workspace-mode-switch" role="group" aria-label="Workspace mode">
            <button
                type="button"
                class:active={mode === 'device'}
                aria-pressed={mode === 'device'}
                disabled={!deviceAvailable}
                title={deviceAvailable ? 'Device view' : 'No supported device view for this image'}
                onclick={() => onmodechange('device')}><Icon name="hard-drive" size={16} /> Device</button
            >
            <button
                type="button"
                class:active={mode === 'files'}
                aria-pressed={mode === 'files'}
                disabled={!filesAvailable}
                title={filesAvailable ? 'Filesystem view' : 'No filesystem view for this source'}
                onclick={() => onmodechange('files')}><Icon name="folder" size={16} /> Files</button
            >
        </div>
    </header>
    {#if sidebarOpen}
        <aside class="image-navigator" aria-label="Image navigator" data-workspace-background>
            {@render imageActions()}
            {@render presentation.navigation()}
        </aside>
    {/if}
    <div class="workspace-center" data-workspace-background>
        {#if presentation.tabs || presentation.selectionActions}
            <div class="workspace-view-toolbar">
                {#if presentation.tabs}{@render presentation.tabs()}{/if}
                {#if presentation.selectionActions}{@render presentation.selectionActions()}{/if}
            </div>
        {/if}
        <main
            bind:this={mainStage}
            class="main-stage"
            data-workspace-background
            class:lower-panel-closed={!dockedLowerVisible}
            class:has-audition-bar={Boolean(playback)}
            style:--split-position={`${upperHeight}px`}
        >
            {@render presentation.content()}
            {#if playback}{@render playback()}{/if}
            {#if dockedLowerVisible && presentation.lower}
                <Splitter
                    orientation="horizontal"
                    flush
                    label="Resize editor panel"
                    value={(upperHeight / Math.max(1, availableHeight)) * 100}
                    onresize={(event) => resize(event.clientY)}
                    onstep={resizeKey}
                    onreset={() => (splitRatio = null)}
                />
                {@render presentation.lower()}
            {/if}
        </main>
    </div>
    {#if inspectorOpen && presentation.inspector}<div class="workspace-inspector" data-workspace-background>
            {@render presentation.inspector()}
        </div>{/if}
    <footer class="status-bar">
        <span><span class="status-dot"></span>{status}</span><span class="ml-auto">{count}</span>
        {#if isDesktop}<OpenLogsButton />{/if}
    </footer>
</div>

<style>
    .modular-shell {
        --workspace-accent: var(--color-brand);
        --workspace-mode-background: rgb(204 120 50 / 24%);
        --workspace-mode-border: rgb(220 139 53 / 65%);
        --workspace-mode-text: #f5d8b8;
        --workspace-inspector-width: 268px;
        grid-template-columns: var(--library-column-width) minmax(0, 1fr) var(--workspace-inspector-width);
        grid-template-rows: auto minmax(0, 1fr) var(--density-status-bar);
    }
    .modular-shell.sidebar-closed {
        grid-template-columns: minmax(0, 1fr) var(--workspace-inspector-width);
    }
    .modular-shell.inspector-closed {
        grid-template-columns: var(--library-column-width) minmax(0, 1fr);
    }
    .modular-shell.sidebar-closed.inspector-closed {
        grid-template-columns: minmax(0, 1fr);
    }
    .modular-shell[data-workspace-mode='files'] {
        --workspace-accent: #58bdb4;
        --workspace-mode-background: rgb(88 189 180 / 20%);
        --workspace-mode-border: rgb(88 189 180 / 60%);
        --workspace-mode-text: #ccf0ec;
    }
    .app-header {
        border-bottom: 1px solid var(--workspace-accent);
        column-gap: 8px;
        min-height: var(--density-app-header);
    }
    .workspace-image-context {
        display: flex;
        align-items: center;
        flex-wrap: nowrap;
        gap: 6px 8px;
        min-width: 0;
        padding: 6px 8px;
    }
    .workspace-image-context strong {
        font-size: 11px;
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
    }
    .source-context {
        display: flex;
        align-items: baseline;
        gap: 6px;
        min-width: 0;
    }
    .workspace-image-context small {
        font-size: 9px;
        color: var(--color-text-muted);
    }
    .workspace-device-pill {
        display: inline-flex;
        align-items: center;
        gap: 4px;
        flex: 0 0 auto;
        padding: 2px 7px;
        border-radius: 4px;
        border: 1px solid var(--color-control-border);
        background: var(--color-panel-raised);
        color: var(--color-text);
        font-size: 9px;
        font-weight: 700;
        line-height: 14px;
        white-space: nowrap;
    }
    .workspace-device-pill-rw {
        border-color: color-mix(in srgb, var(--color-warning) 65%, transparent);
        background: color-mix(in srgb, var(--color-warning) 16%, var(--color-panel));
        color: var(--color-warning);
    }
    .workspace-mode-switch {
        grid-column: 4;
        display: flex;
        gap: 2px;
        border: 1px solid var(--color-control-border);
        border-radius: 4px;
        padding: 2px;
    }
    .workspace-mode-switch button {
        display: inline-flex;
        align-items: center;
        gap: 5px;
        height: 28px;
        padding: 0 8px;
        font-size: 11px;
        border: 1px solid transparent;
        border-radius: 3px;
        background: transparent;
        color: var(--color-text);
        cursor: pointer;
    }
    .workspace-mode-switch button:hover:not(:disabled):not(.active) {
        background: var(--state-hover-surface);
        color: var(--color-text-strong);
    }
    .workspace-mode-switch button.active {
        background: var(--workspace-mode-background);
        border-color: var(--workspace-mode-border);
        color: var(--workspace-mode-text);
    }
    .workspace-mode-switch button:disabled {
        opacity: 0.45;
        cursor: default;
    }
    @media (forced-colors: active) {
        .workspace-mode-switch button.active {
            background: Highlight;
            border-color: Highlight;
            color: HighlightText;
            forced-color-adjust: none;
        }
        .workspace-mode-switch button.active:focus-visible {
            outline: 2px solid Highlight;
            outline-offset: 2px;
        }
    }
    .workspace-center {
        grid-row: 2;
        grid-column: 2;
        display: flex;
        flex-direction: column;
        min-width: 0;
        min-height: 0;
        overflow: hidden;
    }
    .workspace-view-toolbar {
        display: flex;
        align-items: center;
        min-height: 36px;
        border-bottom: 1px solid var(--color-border);
        gap: 8px;
    }
    .workspace-center > .main-stage {
        flex: 1;
    }
    .sidebar-closed .workspace-center {
        grid-column: 1;
    }
    .workspace-inspector {
        grid-row: 2;
        grid-column: -2;
        display: flex;
        flex-direction: column;
        min-width: 0;
        min-height: 0;
        overflow: hidden;
    }
    .workspace-inspector :global(> *) {
        flex: 1;
        min-height: 0;
    }
    .global-controls {
        grid-column: 3;
    }
    @media (max-width: 1100px) {
        .modular-shell {
            --workspace-inspector-width: 240px;
        }
    }
    @media (max-width: 850px) {
        .modular-shell,
        .modular-shell.inspector-closed {
            min-width: 0;
            grid-template-columns: var(--library-column-width) minmax(0, 1fr);
        }
        .modular-shell.sidebar-closed,
        .modular-shell.sidebar-closed.inspector-closed {
            grid-template-columns: minmax(0, 1fr);
        }
        .workspace-inspector {
            display: none;
        }
        .source-context {
            display: none;
        }
        .app-header {
            grid-template-columns: minmax(0, 1fr) auto auto;
            height: auto;
            min-height: 48px;
        }
        .workspace-image-context {
            grid-row: 2;
            grid-column: 1 / -1;
            padding: 6px 8px;
        }
        .global-controls {
            grid-column: 2;
            justify-content: flex-end;
        }
        .workspace-mode-switch {
            grid-column: 3;
        }
    }
    @media (max-width: 540px) {
        .modular-shell {
            --library-column-width: 140px;
        }
    }
</style>
