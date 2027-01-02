import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import Harness from '../../test/WaveDiskHarness.svelte';

describe('Wave disk dialog', () => {
    it('keeps an invalid download name editable, associated with its full message, and recovers without a new selection', async () => {
        render(Harness);
        const submit = await screen.findByRole<HTMLButtonElement>('button', { name: 'Create disk image' });
        await waitFor(() => expect(submit.disabled).toBe(false));
        const destination = screen.getByRole('combobox', { name: 'Destination' });
        expect(destination.textContent).toContain('File');
        expect(destination.textContent).not.toContain('Server file');
        await fireEvent.click(destination);
        expect(await screen.findByRole('option', { name: 'File' })).toBeTruthy();
        await fireEvent.click(await screen.findByRole('option', { name: 'Download' }));
        const filename = screen.getByRole<HTMLInputElement>('textbox', { name: 'File' });
        await fireEvent.input(filename, { target: { value: 'folder/name.img' } });
        expect(submit.disabled).toBe(true);
        expect(filename.getAttribute('aria-invalid')).toBe('true');
        expect(document.getElementById(filename.getAttribute('aria-describedby')!)?.textContent).toContain(
            'without a directory',
        );
        await fireEvent.input(filename, { target: { value: 'Studio.img' } });
        await waitFor(() => expect(submit.disabled).toBe(false));
        await fireEvent.click(submit);
        expect(await screen.findByText('Studio.img')).toBeTruthy();
        const doneButton = await screen.findByRole('button', { name: 'Done' });
        await waitFor(() => expect(document.activeElement).toBe(doneButton));
        expect(within(screen.getByRole('dialog', { name: 'Convert' })).getAllByRole('status')).toHaveLength(1);
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        await waitFor(() => expect(screen.queryByRole('dialog', { name: 'Convert' })).toBeNull());
    });
    it('reviews checked Waves as ordered .W slots and blocks Strict losses without an acceptance gate', async () => {
        render(Harness);
        const submit = await screen.findByRole<HTMLButtonElement>('button', { name: 'Create disk image' });
        await waitFor(() => expect(submit.disabled).toBe(false));
        await fireEvent.click(screen.getByRole('checkbox', { name: /Piano High/ }));
        await fireEvent.click(screen.getByRole('tab', { name: 'Planned output' }));
        expect(await screen.findByText('PIANO_HI.W02')).toBeTruthy();
        await fireEvent.click(screen.getByRole('button', { name: 'Strict' }));
        await waitFor(() => expect(submit.disabled).toBe(true));
        expect(await screen.findByText(/Strict fidelity cannot preserve/)).toBeTruthy();
        expect(screen.queryByRole('checkbox', { name: /accept.*loss/i })).toBeNull();
    });
    it('auto-switches to Wave disk set on overflow, flags blocked waves, and unchecks blocked rows with focus restoration', async () => {
        render(Harness, { props: { mode: 'auto-switch-blocked' } });
        const submit = await screen.findByRole<HTMLButtonElement>('button', { name: 'Create disk set' });
        expect(submit.disabled).toBe(true);
        const destination = screen.getByRole('combobox', { name: 'Destination' });
        expect(destination.textContent).toContain('Folder');
        expect(destination.textContent).not.toContain('Server folder');
        expect(await screen.findByText(/Switched automatically to Wave disk set/)).toBeTruthy();
        expect(screen.getByRole('status').textContent).toBe('Conversion blocked · Choose an output folder');
        const uncheck = await screen.findByRole('button', { name: 'Uncheck blocked (1)' });
        await fireEvent.click(uncheck);
        await waitFor(() => expect(screen.queryByRole('button', { name: /Uncheck blocked/ })).toBeNull());
        expect(document.activeElement).toBe(screen.getByRole('checkbox', { name: 'All Waves in volume' }));
        expect(screen.getByRole('status').textContent).toBe('Choose an output folder');
        expect(submit.disabled).toBe(true);
        await fireEvent.click(screen.getByRole('button', { name: 'Browse...' }));
        await waitFor(() => expect(submit.disabled).toBe(false));
        expect(screen.getByRole('status').textContent).toBe('Ready · 3 disk images to create');
        expect(screen.getByRole('list', { name: 'Planned floppy disks' }).textContent).toContain('DISK03.IMG');
    });
    it('validates disk-set download folder names and honors manual single-disk target switching', async () => {
        render(Harness, { props: { mode: 'disk-set-ready', delivery: 'download' } });
        const submit = await screen.findByRole<HTMLButtonElement>('button', { name: 'Create disk set' });
        await waitFor(() => expect(submit.disabled).toBe(false));
        const folder = screen.getByRole<HTMLInputElement>('textbox', { name: 'Folder' });
        await fireEvent.input(folder, { target: { value: 'nested/dir' } });
        expect(submit.disabled).toBe(true);
        expect(folder.getAttribute('aria-invalid')).toBe('true');
        expect(screen.getAllByRole('status')).toHaveLength(1);
        await fireEvent.input(folder, { target: { value: 'Studio Floppies' } });
        await waitFor(() => expect(submit.disabled).toBe(false));

        // Disk-set Planned output uses Object | Disk | Details without redundant Action/create
        await fireEvent.click(screen.getByRole('tab', { name: 'Planned output' }));
        expect(screen.getByText('Disk')).toBeTruthy();
        expect(screen.getByText('Details')).toBeTruthy();
        expect(screen.queryByText('Action')).toBeNull();
        expect(screen.getByText(/EG-S Clean 094 · 33\.3 kHz · 360 clusters · 4 tail trimmed · 2x repeat/)).toBeTruthy();
        // Media sits inside the single summary <dl>
        const summaryLists = document.querySelectorAll('dl.summary');
        expect(summaryLists).toHaveLength(1);
        expect(summaryLists[0].textContent).toContain('Media');

        await fireEvent.click(screen.getByRole('combobox', { name: 'Target format' }));
        await fireEvent.click(await screen.findByRole('option', { name: 'TX16W · Yamaha Wave disk' }));
        const singleSubmit = await screen.findByRole<HTMLButtonElement>('button', { name: 'Create disk image' });
        await waitFor(() => expect(singleSubmit.disabled).toBe(true));
        expect(screen.queryByText(/Switched automatically to Wave disk set/)).toBeNull();
        expect(await screen.findByText(/Selected Waves require/)).toBeTruthy();
        expect(screen.getByText(/Source: Selection · disk-space/)).toBeTruthy();
        expect(screen.queryByText(/Source: Disk set/)).toBeNull();
    });
});
