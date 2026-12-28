import { fireEvent, render, screen } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import PackageSelectionControls from './PackageSelectionControls.svelte';

describe('PackageSelectionControls', () => {
    it('exposes the persistent selection count with export, deletion, and clear actions', async () => {
        const onexportpackage = vi.fn();
        const onexportsfz = vi.fn();
        const onexportmidi = vi.fn();
        const ondelete = vi.fn();
        const onclear = vi.fn();
        render(PackageSelectionControls, {
            props: { count: 4, onexportpackage, onexportsfz, onexportmidi, ondelete, onclear },
        });

        expect(screen.getByRole('status').textContent).toBe('4 selected');
        await fireEvent.click(screen.getByRole('button', { name: 'Export 4 selected objects' }));
        await fireEvent.click(screen.getByRole('menuitem', { name: 'Export package…' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Export 4 selected objects' }));
        await fireEvent.click(screen.getByRole('menuitem', { name: 'Export SFZ…' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Export 4 selected objects' }));
        await fireEvent.click(screen.getByRole('menuitem', { name: 'Export MIDI…' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Delete 4 selected objects' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Clear object selection' }));
        expect(onexportpackage).toHaveBeenCalledOnce();
        expect(onexportsfz).toHaveBeenCalledOnce();
        expect(onexportmidi).toHaveBeenCalledOnce();
        expect(ondelete).toHaveBeenCalledOnce();
        expect(onclear).toHaveBeenCalledOnce();
    });

    it('shows the cascaded Export via ConvertWithMoss entry when export formats are available', async () => {
        const onconvertwithmossexport = vi.fn();
        render(PackageSelectionControls, {
            props: {
                count: 2,
                onexportpackage: vi.fn(),
                convertWithMossExportGroups: [
                    {
                        group: 'Open Standards',
                        formats: [{ id: 'sfz', label: 'SFZ', group: 'Open Standards' }],
                    },
                ],
                onconvertwithmossexport,
                onclear: vi.fn(),
            },
        });

        await fireEvent.click(screen.getByRole('button', { name: 'Export 2 selected objects' }));
        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Export via ConvertWithMoss' }));
        await fireEvent.mouseEnter(await screen.findByRole('menuitem', { name: 'Open Standards' }));
        await fireEvent.click(await screen.findByRole('menuitem', { name: /SFZ/ }));
        expect(onconvertwithmossexport).toHaveBeenCalledWith({
            id: 'sfz',
            label: 'SFZ',
            group: 'Open Standards',
        });

        // Keyboard navigation & Escape focus restoration on Export menu
        const trigger = screen.getByRole('button', { name: 'Export 2 selected objects' });
        await fireEvent.click(trigger);
        const pkgItem = screen.getByRole('menuitem', { name: 'Export package…' });
        const cwmItem = screen.getByRole('menuitem', { name: 'Export via ConvertWithMoss' });
        expect(document.activeElement).toBe(pkgItem);
        await fireEvent.keyDown(pkgItem, { key: 'ArrowDown' });
        expect(document.activeElement).toBe(cwmItem);
        await fireEvent.keyDown(cwmItem, { key: 'Escape' });
        await vi.waitFor(() => expect(document.activeElement).toBe(trigger));
    });
});
