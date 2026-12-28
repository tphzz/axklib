<script lang="ts">
    import { flushSync, onMount } from 'svelte';
    import type { ConvertWithMossFormatDescriptor, ConvertWithMossFormatGroup } from '../convertWithMoss';
    import Icon from './Icon.svelte';

    interface Props {
        groups: readonly ConvertWithMossFormatGroup[];
        anchorElement: HTMLElement | undefined;
        ariaLabel: string;
        onselect: (format: ConvertWithMossFormatDescriptor) => void;
        onclose: () => void;
    }

    let { groups, anchorElement, ariaLabel, onselect, onclose }: Props = $props();

    let groupMenu = $state<HTMLDivElement>();
    let formatMenu = $state<HTMLDivElement>();
    let activeGroupIndex = $state<number | null>(null);
    let groupLeft = $state(0);
    let groupTop = $state(0);
    let groupFlippedLeft = $state(false);
    let groupPositioned = $state(false);
    let formatLeft = $state(0);
    let formatTop = $state(0);
    let formatPositioned = $state(false);
    const groupButtons = new Map<number, HTMLButtonElement>();

    const activeGroup = $derived(activeGroupIndex !== null ? (groups[activeGroupIndex] ?? null) : null);

    function portal(node: HTMLElement) {
        if (typeof document !== 'undefined' && document.body && node.parentElement !== document.body) {
            document.body.appendChild(node);
        }
        return {
            destroy() {
                node.remove();
            },
        };
    }

    function registerGroupButton(node: HTMLButtonElement, index: number) {
        groupButtons.set(index, node);
        return {
            destroy() {
                if (groupButtons.get(index) === node) groupButtons.delete(index);
            },
        };
    }

    function directMenuItems(menu: HTMLDivElement | undefined): HTMLButtonElement[] {
        if (!menu) return [];
        return Array.from(menu.querySelectorAll<HTMLButtonElement>(':scope > button[role="menuitem"]'));
    }

    function focusItem(menu: HTMLDivElement | undefined, index: number): void {
        const items = directMenuItems(menu);
        if (items.length === 0) return;
        const normalized = (index + items.length) % items.length;
        items.forEach((item, idx) => (item.tabIndex = idx === normalized ? 0 : -1));
        items[normalized].focus();
    }

    function clamp(value: number, minimum: number, maximum: number): number {
        return Math.max(minimum, Math.min(value, maximum));
    }

    function viewportBounds(): { width: number; height: number } {
        const width = document.documentElement?.clientWidth || window.innerWidth;
        const height = document.documentElement?.clientHeight || window.innerHeight;
        return { width, height };
    }

    function positionPopupBeside(
        menu: HTMLDivElement | undefined,
        anchor: HTMLElement | undefined,
        preferLeft = false,
    ): { left: number; top: number; flippedLeft: boolean } {
        if (!menu || !anchor) return { left: 8, top: 8, flippedLeft: false };
        const rect = anchor.getBoundingClientRect();
        const { width, height } = viewportBounds();
        const rightCandidate = rect.right + 2;
        const leftCandidate = rect.left - menu.offsetWidth - 2;
        const fitsRight = rightCandidate + menu.offsetWidth <= width - 8;
        const fitsLeft = leftCandidate >= 8;
        let left: number;
        let flippedLeft: boolean;
        if (preferLeft) {
            if (fitsLeft) {
                left = leftCandidate;
                flippedLeft = true;
            } else if (fitsRight) {
                left = rightCandidate;
                flippedLeft = false;
            } else {
                left = Math.max(8, leftCandidate);
                flippedLeft = true;
            }
        } else if (fitsRight) {
            left = rightCandidate;
            flippedLeft = false;
        } else {
            left = Math.max(8, leftCandidate);
            flippedLeft = true;
        }
        const top = clamp(rect.top, 8, Math.max(8, height - menu.offsetHeight - 8));
        return { left, top, flippedLeft };
    }

    export function reposition(): void {
        const pos = positionPopupBeside(groupMenu, anchorElement, false);
        groupLeft = pos.left;
        groupTop = pos.top;
        groupFlippedLeft = pos.flippedLeft;
        groupPositioned = true;
        if (activeGroupIndex !== null) {
            const fPos = positionPopupBeside(formatMenu, groupButtons.get(activeGroupIndex), groupFlippedLeft);
            formatLeft = fPos.left;
            formatTop = fPos.top;
            formatPositioned = true;
        }
    }

    export function focusFirstGroup(): void {
        reposition();
        flushSync();
        focusItem(groupMenu, 0);
    }

    export function containsEventPath(path: EventTarget[]): boolean {
        return Boolean((groupMenu && path.includes(groupMenu)) || (formatMenu && path.includes(formatMenu)));
    }

    function openGroup(index: number, focusFirstFormat: boolean): void {
        activeGroupIndex = index;
        formatPositioned = false;
        flushSync();
        const pos = positionPopupBeside(formatMenu, groupButtons.get(index), groupFlippedLeft);
        formatLeft = pos.left;
        formatTop = pos.top;
        formatPositioned = true;
        flushSync();
        if (focusFirstFormat) focusItem(formatMenu, 0);
    }

    function closeFormats(restoreGroupFocus: boolean): void {
        const idx = activeGroupIndex;
        activeGroupIndex = null;
        formatPositioned = false;
        if (restoreGroupFocus && idx !== null) {
            queueMicrotask(() => groupButtons.get(idx)?.focus());
        }
    }

    function handleGroupKey(event: KeyboardEvent): void {
        const items = directMenuItems(groupMenu);
        const current = items.indexOf(document.activeElement as HTMLButtonElement);
        if (event.key === 'Tab') {
            onclose();
            return;
        }
        if (event.key === 'Escape' || event.key === 'ArrowLeft') {
            event.preventDefault();
            event.stopPropagation();
            onclose();
            return;
        }
        if (event.key === 'ArrowDown') {
            event.preventDefault();
            closeFormats(false);
            focusItem(groupMenu, current + 1);
        } else if (event.key === 'ArrowUp') {
            event.preventDefault();
            closeFormats(false);
            focusItem(groupMenu, current - 1);
        } else if (event.key === 'Home') {
            event.preventDefault();
            closeFormats(false);
            focusItem(groupMenu, 0);
        } else if (event.key === 'End') {
            event.preventDefault();
            closeFormats(false);
            focusItem(groupMenu, items.length - 1);
        } else if (event.key === 'ArrowRight' && current >= 0) {
            event.preventDefault();
            openGroup(current, true);
        }
        event.stopPropagation();
    }

    function handleFormatKey(event: KeyboardEvent): void {
        const items = directMenuItems(formatMenu);
        const current = items.indexOf(document.activeElement as HTMLButtonElement);
        if (event.key === 'Tab') {
            onclose();
            return;
        }
        if (event.key === 'Escape' || event.key === 'ArrowLeft') {
            event.preventDefault();
            event.stopPropagation();
            closeFormats(true);
            return;
        }
        if (event.key === 'ArrowDown') {
            event.preventDefault();
            focusItem(formatMenu, current + 1);
        } else if (event.key === 'ArrowUp') {
            event.preventDefault();
            focusItem(formatMenu, current - 1);
        } else if (event.key === 'Home') {
            event.preventDefault();
            focusItem(formatMenu, 0);
        } else if (event.key === 'End') {
            event.preventDefault();
            focusItem(formatMenu, items.length - 1);
        }
        event.stopPropagation();
    }

    onMount(() => {
        reposition();
        const onResize = (): void => reposition();
        window.addEventListener('resize', onResize);
        return () => window.removeEventListener('resize', onResize);
    });
</script>

<div
    use:portal
    bind:this={groupMenu}
    class="tree-context-menu tree-context-submenu cwm-cascade-menu"
    role="menu"
    aria-label={ariaLabel}
    tabindex="-1"
    style={`left: ${groupLeft}px; top: ${groupTop}px; visibility: ${groupPositioned ? 'visible' : 'hidden'}; pointer-events: ${groupPositioned ? 'auto' : 'none'};`}
    onclick={(event) => event.stopPropagation()}
    onkeydown={handleGroupKey}
>
    {#each groups as group, index (group.group)}
        {#if group.group === 'Other' && index > 0}
            <div class="context-menu-separator" role="separator"></div>
        {/if}
        <button
            use:registerGroupButton={index}
            class="context-submenu-trigger"
            type="button"
            role="menuitem"
            tabindex={index === 0 ? 0 : -1}
            aria-haspopup="menu"
            aria-expanded={activeGroupIndex === index}
            title={group.group}
            onmouseenter={() => openGroup(index, false)}
            onclick={() => openGroup(index, true)}
        >
            <span>{group.group}</span><Icon name="chevron" size={13} />
        </button>
    {/each}
</div>

{#if activeGroup}
    <div
        use:portal
        bind:this={formatMenu}
        class="tree-context-menu tree-context-submenu cwm-cascade-menu cwm-format-leaf-menu"
        role="menu"
        aria-label={`${activeGroup.group} formats`}
        tabindex="-1"
        style={`left: ${formatLeft}px; top: ${formatTop}px; visibility: ${formatPositioned ? 'visible' : 'hidden'}; pointer-events: ${formatPositioned ? 'auto' : 'none'};`}
        onclick={(event) => event.stopPropagation()}
        onkeydown={handleFormatKey}
    >
        {#each activeGroup.formats as format, index (format.id)}
            <button
                class="cwm-format-leaf"
                type="button"
                role="menuitem"
                tabindex={index === 0 ? 0 : -1}
                title={`${format.label} (${format.id})`}
                onclick={() => onselect(format)}
            >
                <span class="cwm-format-label">{format.label}</span>
                <span class="cwm-format-badge">{format.id}</span>
            </button>
        {/each}
    </div>
{/if}

<style>
    .cwm-cascade-menu {
        max-height: min(420px, calc(100vh - 24px));
        overflow-y: auto;
    }
    .cwm-format-leaf-menu {
        width: max-content;
        min-width: 230px;
        max-width: min(340px, calc(100vw - 16px));
    }
    .cwm-format-leaf {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 14px;
    }
    .cwm-format-label {
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
    }
    .cwm-format-badge {
        flex: none;
        color: var(--color-text-muted);
        font-family: var(--font-mono);
        font-size: var(--dialog-label-font-size);
    }
    @media (forced-colors: active) {
        .cwm-format-leaf:focus-visible .cwm-format-badge {
            color: HighlightText;
        }
    }
</style>
