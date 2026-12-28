<script lang="ts">
    import { flushSync, onMount } from 'svelte';
    import type { ConvertWithMossFormatDescriptor, ConvertWithMossFormatGroup } from '../convertWithMoss';
    import CascadedFormatMenu from './CascadedFormatMenu.svelte';
    import Icon from './Icon.svelte';

    interface Props {
        count: number;
        onexportpackage?: () => void;
        onexportsfz?: () => void;
        onexportmidi?: () => void;
        convertWithMossExportGroups?: readonly ConvertWithMossFormatGroup[];
        onconvertwithmossexport?: (format: ConvertWithMossFormatDescriptor) => void;
        ondelete?: () => void;
        onclear: () => void;
    }

    let {
        count,
        onexportpackage,
        onexportsfz,
        onexportmidi,
        convertWithMossExportGroups = [],
        onconvertwithmossexport,
        ondelete,
        onclear,
    }: Props = $props();
    let exportMenuOpen = $state(false);
    let exportMenu = $state<HTMLDivElement>();
    let exportTrigger = $state<HTMLButtonElement>();
    let menuList = $state<HTMLDivElement>();
    let cwmTrigger = $state<HTMLButtonElement>();
    let cwmCascade = $state<CascadedFormatMenu>();
    let cwmCascadeOpen = $state(false);

    const hasCwmExport = $derived(convertWithMossExportGroups.length > 0 && Boolean(onconvertwithmossexport));
    const exportActionCount = $derived(
        [onexportpackage, onexportsfz, onexportmidi, hasCwmExport ? true : undefined].filter(Boolean).length,
    );

    function directMenuItems(): HTMLButtonElement[] {
        if (!menuList) return [];
        return Array.from(menuList.querySelectorAll<HTMLButtonElement>(':scope > button[role="menuitem"]'));
    }

    function focusMenuItem(index: number): void {
        const items = directMenuItems();
        if (items.length === 0) return;
        const normalized = (index + items.length) % items.length;
        items.forEach((item, idx) => (item.tabIndex = idx === normalized ? 0 : -1));
        items[normalized].focus();
    }

    function closeExportMenu(restoreFocus = false): void {
        cwmCascadeOpen = false;
        exportMenuOpen = false;
        if (restoreFocus) queueMicrotask(() => exportTrigger?.focus());
    }

    function openExportMenu(): void {
        exportMenuOpen = true;
        cwmCascadeOpen = false;
        flushSync();
        focusMenuItem(0);
    }

    function openCwmCascade(focusFirst: boolean): void {
        cwmCascadeOpen = true;
        flushSync();
        if (focusFirst) cwmCascade?.focusFirstGroup();
        else cwmCascade?.reposition();
    }

    function handleMenuKey(event: KeyboardEvent): void {
        const items = directMenuItems();
        const current = items.indexOf(document.activeElement as HTMLButtonElement);
        if (event.key === 'Tab') {
            closeExportMenu(false);
            return;
        }
        if (event.key === 'Escape') {
            event.preventDefault();
            event.stopPropagation();
            closeExportMenu(true);
            return;
        }
        if (event.key === 'ArrowDown') {
            event.preventDefault();
            cwmCascadeOpen = false;
            focusMenuItem(current + 1);
        } else if (event.key === 'ArrowUp') {
            event.preventDefault();
            cwmCascadeOpen = false;
            focusMenuItem(current - 1);
        } else if (event.key === 'Home') {
            event.preventDefault();
            cwmCascadeOpen = false;
            focusMenuItem(0);
        } else if (event.key === 'End') {
            event.preventDefault();
            cwmCascadeOpen = false;
            focusMenuItem(items.length - 1);
        } else if (event.key === 'ArrowRight' && document.activeElement === cwmTrigger) {
            event.preventDefault();
            openCwmCascade(true);
        }
        event.stopPropagation();
    }

    onMount(() => {
        const closeFromOutside = (event: PointerEvent): void => {
            if (!exportMenuOpen) return;
            const path = event.composedPath();
            if ((exportMenu && path.includes(exportMenu)) || cwmCascade?.containsEventPath(path)) return;
            closeExportMenu(false);
        };
        window.addEventListener('pointerdown', closeFromOutside, true);
        return () => window.removeEventListener('pointerdown', closeFromOutside, true);
    });
</script>

<svelte:window
    onkeydown={(event) => {
        if (event.key === 'Escape' && exportMenuOpen && !cwmCascadeOpen) closeExportMenu(true);
    }}
/>

<div class="package-selection-controls" aria-label="Object selection">
    <span role="status">{count} selected</span>
    {#if exportActionCount > 0}
        <div class="package-selection-export-menu" bind:this={exportMenu}>
            <button
                bind:this={exportTrigger}
                class="package-selection-action package-selection-export"
                type="button"
                aria-label={`Export ${count} selected ${count === 1 ? 'object' : 'objects'}`}
                aria-haspopup={exportActionCount > 1 || hasCwmExport ? 'menu' : undefined}
                aria-expanded={exportActionCount > 1 || hasCwmExport ? exportMenuOpen : undefined}
                title="Export selected objects"
                onclick={() => {
                    if (exportActionCount > 1 || hasCwmExport) {
                        if (exportMenuOpen) closeExportMenu(false);
                        else openExportMenu();
                    } else if (onexportpackage) onexportpackage();
                    else if (onexportsfz) onexportsfz();
                    else onexportmidi?.();
                }}
            >
                <Icon name="archive" size={14} /><span>Export</span>
            </button>
            {#if exportMenuOpen}
                <div
                    bind:this={menuList}
                    class="tree-context-menu package-selection-menu"
                    role="menu"
                    aria-label="Export format"
                    tabindex="-1"
                    onkeydown={handleMenuKey}
                >
                    {#if onexportpackage}
                        <button
                            type="button"
                            role="menuitem"
                            tabindex="-1"
                            onmouseenter={() => (cwmCascadeOpen = false)}
                            onclick={() => {
                                closeExportMenu(false);
                                onexportpackage?.();
                            }}>Export package…</button
                        >
                    {/if}
                    {#if onexportsfz}
                        <button
                            type="button"
                            role="menuitem"
                            tabindex="-1"
                            onmouseenter={() => (cwmCascadeOpen = false)}
                            onclick={() => {
                                closeExportMenu(false);
                                onexportsfz?.();
                            }}>Export SFZ…</button
                        >
                    {/if}
                    {#if onexportmidi}
                        <button
                            type="button"
                            role="menuitem"
                            tabindex="-1"
                            onmouseenter={() => (cwmCascadeOpen = false)}
                            onclick={() => {
                                closeExportMenu(false);
                                onexportmidi?.();
                            }}>Export MIDI…</button
                        >
                    {/if}
                    {#if hasCwmExport}
                        {#if onexportpackage || onexportsfz || onexportmidi}
                            <div class="context-menu-separator" role="separator"></div>
                        {/if}
                        <button
                            bind:this={cwmTrigger}
                            class="context-submenu-trigger"
                            type="button"
                            role="menuitem"
                            tabindex="-1"
                            aria-haspopup="menu"
                            aria-expanded={cwmCascadeOpen}
                            onmouseenter={() => openCwmCascade(false)}
                            onclick={() => openCwmCascade(true)}
                        >
                            <span>Export via ConvertWithMoss</span><Icon name="chevron" size={13} />
                        </button>
                    {/if}
                </div>
            {/if}
            {#if exportMenuOpen && cwmCascadeOpen && hasCwmExport}
                <CascadedFormatMenu
                    bind:this={cwmCascade}
                    groups={convertWithMossExportGroups}
                    anchorElement={cwmTrigger}
                    ariaLabel="ConvertWithMoss export formats"
                    onselect={(format) => {
                        closeExportMenu(false);
                        onconvertwithmossexport?.(format);
                    }}
                    onclose={() => {
                        cwmCascadeOpen = false;
                        queueMicrotask(() => cwmTrigger?.focus());
                    }}
                />
            {/if}
        </div>
    {/if}
    {#if ondelete}
        <button
            class="package-selection-action package-selection-delete"
            type="button"
            aria-label={`Delete ${count} selected ${count === 1 ? 'object' : 'objects'}`}
            title="Delete selected objects"
            onclick={ondelete}
        >
            <Icon name="trash" size={14} /><span>Delete</span>
        </button>
    {/if}
    <button
        class="icon-button"
        type="button"
        aria-label="Clear object selection"
        title="Clear object selection"
        onclick={onclear}
    >
        <Icon name="close" size={13} />
    </button>
</div>
