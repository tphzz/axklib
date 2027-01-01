import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import type { ConvertWithMossFormatGroup } from '../convertWithMoss';
import CascadedFormatMenu from './CascadedFormatMenu.svelte';

const groups: ConvertWithMossFormatGroup[] = [
    {
        group: 'Akai',
        formats: [
            { id: 'mpc', label: 'Akai MPC Keygroups', group: 'Akai' },
            { id: 's1000', label: 'Akai S1000', group: 'Akai' },
        ],
    },
    {
        group: 'Open Standards',
        formats: [
            { id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' },
            { id: 'sfz', label: 'SFZ', group: 'Open Standards' },
        ],
    },
    {
        group: 'Other',
        formats: [{ id: 'future-fmt', label: 'Future Format', group: 'Other' }],
    },
];

describe('CascadedFormatMenu', () => {
    it('renders dynamic groups with a separator before Other and invokes onselect on leaf click', async () => {
        const anchor = document.createElement('button');
        document.body.appendChild(anchor);
        const onselect = vi.fn();
        const onclose = vi.fn();

        const { unmount } = render(CascadedFormatMenu, {
            props: {
                groups,
                anchorElement: anchor,
                ariaLabel: 'ConvertWithMoss import formats',
                onselect,
                onclose,
            },
        });

        expect(screen.getByRole('menuitem', { name: 'Akai' })).toBeTruthy();
        expect(screen.getByRole('menuitem', { name: 'Open Standards' })).toBeTruthy();
        expect(screen.getByRole('menuitem', { name: 'Other' })).toBeTruthy();
        expect(document.body.querySelectorAll('[role="separator"]').length).toBe(1);

        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Open Standards' }));
        const sf2Item = await screen.findByRole('menuitem', { name: /SoundFont 2/ });
        expect(sf2Item.textContent).toContain('sf2');

        await fireEvent.click(sf2Item);
        expect(onselect).toHaveBeenCalledWith({ id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' });
        unmount();
        anchor.remove();
    });

    it('supports full keyboard navigation across vendor groups and format leaf submenus', async () => {
        const anchor = document.createElement('button');
        document.body.appendChild(anchor);
        const onselect = vi.fn();
        const onclose = vi.fn();

        const { component, unmount } = render(CascadedFormatMenu, {
            props: {
                groups,
                anchorElement: anchor,
                ariaLabel: 'ConvertWithMoss export formats',
                onselect,
                onclose,
            },
        });

        component.focusFirstGroup();
        const akai = screen.getByRole('menuitem', { name: 'Akai' });
        const openStandards = screen.getByRole('menuitem', { name: 'Open Standards' });
        expect(document.activeElement).toBe(akai);

        await fireEvent.keyDown(akai, { key: 'ArrowDown' });
        expect(document.activeElement).toBe(openStandards);

        await fireEvent.keyDown(openStandards, { key: 'ArrowRight' });
        const sf2 = await screen.findByRole('menuitem', { name: /SoundFont 2/ });
        const sfz = screen.getByRole('menuitem', { name: /SFZ/ });
        expect(document.activeElement).toBe(sf2);

        await fireEvent.keyDown(sf2, { key: 'ArrowDown' });
        expect(document.activeElement).toBe(sfz);

        await fireEvent.keyDown(sfz, { key: 'ArrowLeft' });
        await waitFor(() => expect(screen.queryByRole('menuitem', { name: /SoundFont 2/ })).toBeNull());
        await waitFor(() => expect(document.activeElement).toBe(openStandards));

        await fireEvent.keyDown(openStandards, { key: 'Escape' });
        expect(onclose).toHaveBeenCalledOnce();
        unmount();
        anchor.remove();
    });
});
