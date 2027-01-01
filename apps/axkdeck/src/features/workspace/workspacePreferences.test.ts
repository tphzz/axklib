import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import { expect, it } from 'vitest';
import Harness from '../../test/WorkspacePreferencesHarness.svelte';

it('opens unified Settings outside the filtered header, applies scale on Save, and restores focus', async () => {
    render(Harness);
    const trigger = screen.getByRole('button', { name: 'Settings' }) as HTMLButtonElement;
    expect(trigger.disabled).toBe(false);
    trigger.focus();
    await fireEvent.click(trigger);
    let dialog = await screen.findByRole('dialog', { name: 'Settings' });
    expect(dialog.closest('.app-header')).toBeNull();
    expect(within(dialog).getByRole('tab', { name: 'General' })).toBeTruthy();
    expect(within(dialog).getByRole('tab', { name: 'Server' })).toBeTruthy();

    await fireEvent.click(within(dialog).getByRole('button', { name: '150%' }));
    await fireEvent.click(within(dialog).getByRole('button', { name: 'a4k/a5k' }));
    expect(screen.getByLabelText('Saved scale').textContent).toBe('auto');
    await fireEvent.keyDown(dialog, { key: 'Escape' });
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(document.activeElement).toBe(trigger);
    expect(screen.getByLabelText('Saved generation').textContent).toBe('A3000');
    expect(screen.getByLabelText('Saved scale').textContent).toBe('auto');

    await fireEvent.click(trigger);
    dialog = await screen.findByRole('dialog', { name: 'Settings' });
    await fireEvent.click(within(dialog).getByRole('button', { name: '125%' }));
    await fireEvent.click(within(dialog).getByRole('button', { name: 'a4k/a5k' }));
    await fireEvent.click(within(dialog).getByRole('button', { name: 'Save' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(document.activeElement).toBe(trigger);
    expect(screen.getByLabelText('Saved generation').textContent).toBe('A4000_A5000');
    expect(screen.getByLabelText('Saved scale').textContent).toBe('1.25');
});
