import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import type { DiskTreeItem } from '../types';
import ImageTreeContextMenu from './ImageTreeContextMenu.svelte';

const partition = {
    id: 'partition-1',
    kind: 'partition',
    name: 'Partition 1',
} as DiskTreeItem;

const volume = {
    id: 'volume-1',
    kind: 'volume',
    name: 'Strings',
    partitionIndex: 0,
} as DiskTreeItem;

const common = {
    item: partition,
    left: 240,
    top: 180,
    volumeActionsEnabled: true,
    partitionActionsEnabled: true,
    packageImportEnabled: true,
    packageExportEnabled: true,
    volumePackageExportEnabled: true,
    volumeFloppyExportEnabled: true,
    audioExportEnabled: true,
    mediaConversionEnabled: true,
    allocationInspectionEnabled: true,
    onaction: vi.fn(),
    onclose: vi.fn(),
};

describe('ImageTreeContextMenu', () => {
    it('offers the registered Convert action for a single volume and passes its exact scope', async () => {
        const onconvert = vi.fn(),
            onclose = vi.fn();
        render(ImageTreeContextMenu, { props: { ...common, item: volume, onconvert, onclose } });
        await fireEvent.click(screen.getByRole('menuitem', { name: 'Convert...' }));
        expect(onconvert).toHaveBeenCalledWith(volume);
        expect(onclose).toHaveBeenCalledOnce();
    });
    it('renders the root menu only at its viewport-clamped position', () => {
        const { container } = render(ImageTreeContextMenu, { props: common });

        const menu = container.querySelector<HTMLDivElement>('[aria-label="Partition 1 actions"]');
        expect(menu).not.toBeNull();
        if (!menu) throw new Error('root menu was not rendered');
        expect(menu.style.visibility).toBe('visible');
        expect(menu.style.pointerEvents).toBe('auto');
        expect(menu.style.left).toBe('240px');
        expect(menu.style.top).toBe('180px');
    });

    it('keeps a submenu hidden until it has been positioned beside its parent', async () => {
        const { container } = render(ImageTreeContextMenu, { props: common });
        const root = container.querySelector<HTMLDivElement>('[aria-label="Partition 1 actions"]');
        expect(root).not.toBeNull();
        if (!root) throw new Error('root menu was not rendered');
        await waitFor(() => expect(root.style.visibility).toBe('visible'));

        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Import' }));

        const submenu = container.querySelector<HTMLDivElement>('[aria-label="Import actions"]');
        expect(submenu).not.toBeNull();
        if (!submenu) throw new Error('submenu was not rendered');
        await waitFor(() => expect(submenu.style.visibility).toBe('visible'));
        expect(submenu.style.pointerEvents).toBe('auto');
        expect(submenu.style.left).not.toBe('0px');
    });

    it('offers only one plural delete command for a volume multi-selection', async () => {
        const onaction = vi.fn();
        render(ImageTreeContextMenu, {
            props: { ...common, item: volume, selectionCount: 3, onaction, onconvert: vi.fn() },
        });

        const action = screen.getByRole('menuitem', { name: 'Delete 3 volumes…' });
        expect(screen.getAllByRole('menuitem')).toEqual([action]);
        await fireEvent.click(action);
        expect(onaction).toHaveBeenCalledWith('delete-volume');
    });

    it('gates ConvertWithMoss import and export cascaded menus on dynamic format availability and runs actions before closing', async () => {
        const order: string[] = [];
        const onconvertwithmossimport = vi.fn(() => order.push('import'));
        const onconvertwithmossexport = vi.fn(() => order.push('export'));
        const onclose = vi.fn(() => order.push('close'));
        const groups = [
            {
                group: 'Open Standards',
                formats: [{ id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' }],
            },
        ];

        const { unmount } = render(ImageTreeContextMenu, { props: { ...common, item: volume } });
        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Import' }));
        expect(screen.queryByRole('menuitem', { name: 'Import via ConvertWithMoss' })).toBeNull();
        unmount();

        const first = render(ImageTreeContextMenu, {
            props: {
                ...common,
                item: volume,
                convertWithMossImportGroups: groups,
                convertWithMossExportGroups: groups,
                onconvertwithmossimport,
                onconvertwithmossexport,
                onclose,
            },
        });

        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Import' }));
        const cwmImportTrigger = await screen.findByRole('menuitem', { name: 'Import via ConvertWithMoss' });
        await fireEvent.mouseEnter(cwmImportTrigger);
        await fireEvent.mouseEnter(await screen.findByRole('menuitem', { name: 'Open Standards' }));
        await fireEvent.click(await screen.findByRole('menuitem', { name: /SoundFont 2/ }));

        expect(onconvertwithmossimport).toHaveBeenCalledWith({
            id: 'sf2',
            label: 'SoundFont 2',
            group: 'Open Standards',
        });
        expect(order).toEqual(['import', 'close']);
        first.unmount();

        order.length = 0;
        render(ImageTreeContextMenu, {
            props: {
                ...common,
                item: volume,
                convertWithMossImportGroups: groups,
                convertWithMossExportGroups: groups,
                onconvertwithmossimport,
                onconvertwithmossexport,
                onclose,
            },
        });

        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Export' }));
        const cwmExportTrigger = await screen.findByRole('menuitem', { name: 'Export via ConvertWithMoss' });
        await fireEvent.mouseEnter(cwmExportTrigger);
        await fireEvent.mouseEnter(await screen.findByRole('menuitem', { name: 'Open Standards' }));
        await fireEvent.click(await screen.findByRole('menuitem', { name: /SoundFont 2/ }));

        expect(onconvertwithmossexport).toHaveBeenCalledWith({
            id: 'sf2',
            label: 'SoundFont 2',
            group: 'Open Standards',
        });
        expect(order).toEqual(['export', 'close']);
    });
});
