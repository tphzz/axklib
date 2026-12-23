<script lang="ts">
    import { onDestroy, onMount, untrack } from 'svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import DeviceLowerZone from '../object-editor/DeviceLowerZone.svelte';
    import { provideObjectEditors } from '../object-editor/context';
    import { provideEditorAudio } from '../object-editor/audioContext';
    import { provideMappingEditor } from '../program-mapping/controller.svelte';
    import { mappingRoles } from '../program-mapping/protocol';
    import { provideLowerZone } from './context';
    import { LowerZoneClient } from './client.svelte';
    import type { LowerZoneWindowAdapter } from './protocol';

    let { adapter }: { adapter: LowerZoneWindowAdapter } = $props();

    const client = new LowerZoneClient(untrack(() => adapter));
    provideObjectEditors(client.createWorkflowProxy());
    provideEditorAudio(client.createAudioServices());
    mappingRoles.forEach((role) => provideMappingEditor(client.createMappingProxy(role)));
    provideLowerZone({
        get available() {
            return true;
        },
        get detached() {
            return true;
        },
        isDetachedWindow: true,
        canDetach: false,
        detach: () => undefined,
        reattach: () => client.reattach(),
        focus: () => undefined,
    });

    const ctx = $derived(client.state.windowContext);
    const idle = $derived(client.state.idle);
    const sessionId = $derived(client.state.sessionId);
    const selection = $derived(client.state.selection);
    const multiPartContext = $derived(client.state.multiPartContext);
    const assignmentQuery = $derived(client.state.assignmentQuery);
    const objectIcon = $derived(
        idle
            ? ctx.liveUsbAccess
                ? 'hard-drive'
                : 'folder'
            : ctx.objectKind === 'program'
              ? 'music'
              : ctx.objectKind === 'sample-bank'
                ? 'layers'
                : ctx.objectKind === 'sample'
                  ? 'sliders'
                  : 'waveform',
    );
    const trail = $derived([ctx.volumeName, ctx.imageName].filter(Boolean).join(' · '));

    $effect(() => {
        const doc = client.activeDocument;
        if (!doc) return;
        doc.programAssignmentId;
        doc.previewMemberId;
        doc.inputErrors;
        untrack(() => client.syncDocumentLocalProps(doc));
    });

    onMount(() => {
        void client.connect();
    });

    onDestroy(() => {
        client.dispose();
    });
</script>

<div class="detached-shell" data-detached-lower-zone>
    <header class="context-strip" aria-label="Detached editor context">
        <span class="context-icon" aria-hidden="true"><Icon name={objectIcon} size={13} /></span>
        <strong class="context-name" title={ctx.objectName || idle?.modeLabel || 'Editor'}>
            {idle ? idle.modeLabel : ctx.objectName || 'Editor'}
        </strong>
        {#if !idle && ctx.dirty}
            <span class="dirty-dot" role="img" title="Unsaved changes" aria-label="Unsaved changes"></span>
        {/if}
        {#if trail}
            <span class="context-trail" title={trail}>· {trail}</span>
        {/if}
        {#if ctx.liveUsbAccess}
            <span
                class="context-device-pill"
                class:context-device-pill-rw={ctx.liveUsbAccess === 'read-write'}
                title={ctx.liveUsbAccess === 'read-write'
                    ? 'Live USB device open for Read & Write'
                    : 'USB device open Read-Only'}
            >
                <Icon name="hard-drive" size={10} />
                {ctx.liveUsbAccess === 'read-write' ? 'LIVE USB · R/W' : 'USB · R/O'}
            </span>
        {/if}
        <span class="context-spacer"></span>
        <button
            class="reattach-button"
            type="button"
            title="Reattach editor to main window"
            aria-label="Reattach editor to main window"
            onclick={() => client.reattach()}
        >
            <Icon name="window-reattach" size={13} />
            <span class="reattach-label">Reattach</span>
        </button>
    </header>

    <main class="detached-body">
        {#if !client.connected}
            <div class="idle-panel" role="status">
                <p class="idle-title">Connecting to main workspace…</p>
            </div>
        {:else if idle}
            <div class="idle-panel" role="status">
                <span class="idle-badge">{idle.modeLabel}</span>
                <p class="idle-title">{idle.title}</p>
                <p class="idle-detail">{idle.detail}</p>
            </div>
        {:else if selection && !client.activeDocument && ['program', 'sample-bank', 'sample'].includes(selection.kind)}
            <div class="idle-panel" role="status">
                <p class="idle-title">Loading editor parameters…</p>
            </div>
        {:else}
            <DeviceLowerZone
                {sessionId}
                {selection}
                {multiPartContext}
                {assignmentQuery}
                onassignmentquerychange={(value) => client.setAssignmentQuery(value)}
                onassignmentselect={(row) => client.selectAssignment(row)}
            />
        {/if}
    </main>
</div>

<style>
    .detached-shell {
        display: flex;
        flex-direction: column;
        width: 100%;
        height: 100%;
        min-width: 0;
        min-height: 0;
        overflow: hidden;
        background: var(--color-panel);
        color: var(--color-text);
    }

    .context-strip {
        display: flex;
        align-items: center;
        flex: 0 0 28px;
        height: 28px;
        gap: 6px;
        padding: 0 8px 0 10px;
        background: var(--color-bg);
        border-bottom: 1px solid var(--color-border);
        min-width: 0;
    }

    .context-icon {
        display: inline-flex;
        align-items: center;
        color: var(--color-text-muted);
        flex: none;
    }

    .context-name {
        font-size: 11px;
        font-weight: 600;
        color: var(--color-text-strong);
        white-space: nowrap;
        overflow: hidden;
        text-overflow: ellipsis;
        flex: 0 1 auto;
        min-width: 0;
    }

    .dirty-dot {
        width: 6px;
        height: 6px;
        border-radius: 50%;
        background: var(--color-brand);
        flex: none;
    }

    .context-trail {
        font-size: 10px;
        color: var(--color-text-muted);
        white-space: nowrap;
        overflow: hidden;
        text-overflow: ellipsis;
        flex: 0 2 auto;
        min-width: 0;
    }

    .context-device-pill {
        display: inline-flex;
        align-items: center;
        gap: 4px;
        flex: none;
        padding: 1px 6px;
        border-radius: 3px;
        border: 1px solid var(--color-control-border);
        background: var(--color-panel-raised);
        color: var(--color-text);
        font-size: 9px;
        font-weight: 700;
        line-height: 14px;
        white-space: nowrap;
    }

    .context-device-pill-rw {
        border-color: color-mix(in srgb, var(--color-warning) 65%, transparent);
        background: color-mix(in srgb, var(--color-warning) 16%, var(--color-panel));
        color: var(--color-warning);
    }

    .context-spacer {
        flex: 1 1 auto;
        min-width: 4px;
    }

    .reattach-button {
        display: inline-flex;
        align-items: center;
        gap: 5px;
        height: 22px;
        padding: 0 8px;
        border: 1px solid var(--color-control-border);
        border-radius: 3px;
        background: var(--color-panel-raised);
        color: var(--color-text);
        font-size: 10px;
        font-weight: 500;
        white-space: nowrap;
        cursor: pointer;
        flex: none;
    }

    .reattach-button:hover {
        background: var(--state-hover-surface);
        border-color: var(--color-accent);
        color: var(--color-text-strong);
    }

    .reattach-button:focus-visible {
        outline: 1px solid var(--state-focus);
        outline-offset: -1px;
    }

    .detached-body {
        display: flex;
        flex-direction: column;
        flex: 1 1 auto;
        min-height: 0;
        min-width: 0;
        overflow: hidden;
    }

    .detached-body :global(> *) {
        flex: 1 1 auto;
        min-height: 0;
    }

    .idle-panel {
        display: flex;
        flex-direction: column;
        align-items: center;
        justify-content: center;
        flex: 1 1 auto;
        gap: 8px;
        padding: 24px;
        text-align: center;
        background: var(--color-panel);
    }

    .idle-badge {
        padding: 2px 8px;
        border-radius: 3px;
        border: 1px solid var(--color-border);
        background: var(--color-panel-raised);
        color: var(--color-text-muted);
        font-size: 10px;
        font-weight: 600;
        letter-spacing: 0;
        text-transform: uppercase;
    }

    @media (forced-colors: active) {
        .dirty-dot {
            forced-color-adjust: none;
            background: Highlight;
            border: 1px solid HighlightText;
        }
        .reattach-button:focus-visible {
            outline: 2px solid Highlight;
            outline-offset: 1px;
        }
        .context-device-pill {
            border-color: ButtonText;
            color: ButtonText;
        }
    }

    .idle-title {
        margin: 0;
        font-size: 12px;
        font-weight: 600;
        color: var(--color-text-strong);
    }

    .idle-detail {
        margin: 0 0 6px;
        max-width: 360px;
        font-size: 11px;
        line-height: 1.45;
        color: var(--color-text-muted);
    }

    @media (max-width: 420px) {
        .reattach-label {
            display: none;
        }
        .reattach-button {
            width: 24px;
            padding: 0;
            justify-content: center;
        }
    }
</style>
