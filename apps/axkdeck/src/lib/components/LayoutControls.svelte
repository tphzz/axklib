<script lang="ts">
    import Icon from './Icon.svelte';

    interface Props {
        libraryOpen: boolean;
        editorOpen: boolean;
        editorAvailable: boolean;
        editorDetached?: boolean;
        inspectorOpen: boolean;
        ontogglelibrary: () => void;
        ontoggleeditor: () => void;
        onfocuseditor?: () => void;
        onreattacheditor?: () => void;
        ontoggleinspector: () => void;
    }

    let {
        libraryOpen,
        editorOpen,
        editorAvailable,
        editorDetached = false,
        inspectorOpen,
        ontogglelibrary,
        ontoggleeditor,
        onfocuseditor,
        onreattacheditor,
        ontoggleinspector,
    }: Props = $props();
</script>

<div class="layout-controls" role="toolbar" aria-label="Panel layout">
    <button
        class:active={libraryOpen}
        class="icon-button"
        type="button"
        aria-label="Library panel"
        aria-pressed={libraryOpen}
        title="Library panel"
        onclick={ontogglelibrary}
    >
        <Icon name="panel-left" size={17} />
    </button>
    <button
        class:active={editorOpen || editorDetached}
        class:detached={editorDetached}
        class="icon-button editor-panel-button"
        type="button"
        aria-label={editorDetached ? 'Editor panel (detached)' : 'Editor panel'}
        aria-pressed={editorOpen || editorDetached}
        aria-disabled={!editorAvailable && !editorDetached}
        disabled={!editorAvailable && !editorDetached}
        title={editorDetached
            ? 'Editor window (detached) — click to focus, Shift+click or right-click to reattach'
            : 'Editor panel'}
        onclick={(event) => {
            if (editorDetached) {
                if (event.shiftKey) onreattacheditor?.();
                else onfocuseditor?.();
            } else {
                ontoggleeditor();
            }
        }}
        onkeydown={(event) => {
            if (!editorDetached || !event.shiftKey) return;
            if (event.key === 'Enter' || event.key === ' ') {
                event.preventDefault();
                onreattacheditor?.();
            }
        }}
        oncontextmenu={(event) => {
            if (!editorDetached) return;
            event.preventDefault();
            onreattacheditor?.();
        }}
    >
        <Icon name="panel-bottom" size={17} />
        {#if editorDetached}<span class="detached-dot" aria-hidden="true"></span>{/if}
    </button>
    <button
        class:active={inspectorOpen}
        class="icon-button inspector-toggle"
        type="button"
        aria-label="Inspector panel"
        aria-pressed={inspectorOpen}
        title="Inspector panel"
        onclick={ontoggleinspector}
    >
        <Icon name="panel-right" size={17} />
    </button>
</div>

<style>
    .layout-controls {
        display: flex;
        flex: none;
        align-items: center;
        gap: 2px;
        margin-left: 4px;
        padding-left: 8px;
        border-left: 1px solid var(--color-border);
    }

    .editor-panel-button {
        position: relative;
    }

    .detached-dot {
        position: absolute;
        top: 2px;
        right: 2px;
        width: 4px;
        height: 4px;
        border-radius: 50%;
        background: var(--color-accent);
        box-shadow: 0 0 0 1px var(--color-panel-raised);
        pointer-events: none;
    }

    @media (forced-colors: active) {
        .detached-dot {
            forced-color-adjust: none;
            background: Highlight;
            box-shadow: 0 0 0 1px Canvas;
        }
    }

    @media (max-width: 850px) {
        .inspector-toggle {
            display: none;
        }
    }
</style>
