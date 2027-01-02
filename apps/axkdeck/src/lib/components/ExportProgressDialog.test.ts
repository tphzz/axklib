import { fireEvent, render, screen } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import ExportProgressDialog from './ExportProgressDialog.svelte';

describe('ExportProgressDialog', () => {
    it('shows export progress without destination choices', () => {
        render(ExportProgressDialog, {
            props: {
                title: 'Export package',
                progressLabel: 'Building package',
                cancellable: false,
                oncancel: vi.fn(),
            },
        });

        expect(screen.getByRole('dialog', { name: 'Export package progress' })).toBeTruthy();
        expect(screen.getByRole('status').textContent).toContain('Building package');
        expect(screen.queryByText('This computer')).toBeNull();
        expect(screen.queryByText('Server location')).toBeNull();
        expect(screen.queryByRole('button', { name: 'Cancel export' })).toBeNull();
    });

    it('offers cancellation only for cancellable exports', async () => {
        const oncancel = vi.fn();
        render(ExportProgressDialog, {
            props: {
                title: 'Export audio',
                progressLabel: 'Writing WAV files',
                cancellable: true,
                oncancel,
            },
        });

        await fireEvent.click(screen.getByRole('button', { name: 'Cancel export' }));

        expect(oncancel).toHaveBeenCalledOnce();
    });

    it('shows a determinate progress bar when progressPercent is provided', () => {
        render(ExportProgressDialog, {
            props: {
                title: 'Export WAV',
                progressLabel: 'Writing WAV files',
                progressPercent: 45,
                cancellable: true,
                oncancel: vi.fn(),
            },
        });

        expect(screen.getByRole('progressbar', { name: 'Writing WAV files: 45%' })).toBeTruthy();
        expect(screen.getByText('45%')).toBeTruthy();
    });

    it('renders completion summary with Open folder and Done actions for directory exports', async () => {
        const ondone = vi.fn();
        const onreveal = vi.fn();
        render(ExportProgressDialog, {
            props: {
                title: 'Export WAV',
                phase: 'completed',
                completion: {
                    headline: 'WAV export saved',
                    detail: 'Exported WAV audio from Piano to Piano_WAV.',
                    rows: [
                        { label: 'Source', value: 'Piano' },
                        { label: 'Destination', value: 'Piano_WAV', mono: true },
                    ],
                    warnings: ['Clipped 1 sample peak'],
                    revealToken: 'reveal-1',
                    revealKind: 'directory',
                    revealError: '',
                },
                oncancel: vi.fn(),
                ondone,
                onreveal,
            },
        });

        expect(screen.getByRole('dialog', { name: 'Export WAV complete' })).toBeTruthy();
        expect(screen.getByText('WAV export saved')).toBeTruthy();
        expect(screen.getByText('Clipped 1 sample peak')).toBeTruthy();
        const openButton = screen.getByRole('button', { name: 'Open folder' });
        const doneButton = screen.getByRole('button', { name: 'Done' });
        expect(openButton.classList.contains('secondary-button')).toBe(true);
        expect(doneButton.classList.contains('primary-button')).toBe(true);
        expect(openButton.compareDocumentPosition(doneButton) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
        await vi.waitFor(() => expect(document.activeElement).toBe(doneButton));
        await fireEvent.click(openButton);
        expect(onreveal).toHaveBeenCalledOnce();
        await fireEvent.click(doneButton);
        expect(ondone).toHaveBeenCalledOnce();
    });

    it('renders Show in folder for single-file exports and Done only when no reveal token exists', () => {
        const { unmount } = render(ExportProgressDialog, {
            props: {
                title: 'Export package',
                phase: 'completed',
                completion: {
                    headline: 'Package exported',
                    detail: 'Exported Piano to Piano.axkpkg.',
                    rows: [{ label: 'Destination', value: 'Piano.axkpkg', mono: true }],
                    warnings: [],
                    revealToken: 'reveal-file',
                    revealKind: 'file',
                    revealError: '',
                },
                oncancel: vi.fn(),
                ondone: vi.fn(),
                onreveal: vi.fn(),
            },
        });

        expect(screen.getByRole('button', { name: 'Show in folder' })).toBeTruthy();
        unmount();

        render(ExportProgressDialog, {
            props: {
                title: 'Export package',
                phase: 'completed',
                completion: {
                    headline: 'Package exported',
                    detail: 'Exported Piano to workspace/Piano.axkpkg.',
                    rows: [{ label: 'Destination', value: 'workspace/Piano.axkpkg', mono: true }],
                    warnings: [],
                    revealToken: null,
                    revealKind: null,
                    revealError: '',
                },
                oncancel: vi.fn(),
                ondone: vi.fn(),
                onreveal: vi.fn(),
            },
        });

        expect(screen.queryByRole('button', { name: /folder/i })).toBeNull();
        expect(screen.getByRole('button', { name: 'Done' }).classList.contains('primary-button')).toBe(true);
    });

    it('surfaces reveal errors in an alert and dismisses completed dialogs on Escape', async () => {
        const ondone = vi.fn();
        render(ExportProgressDialog, {
            props: {
                title: 'Export WAV',
                phase: 'completed',
                completion: {
                    headline: 'WAV export saved',
                    detail: 'Exported WAV audio from Piano to Piano_WAV.',
                    rows: [{ label: 'Destination', value: 'Piano_WAV', mono: true }],
                    warnings: [],
                    revealToken: 'reveal-1',
                    revealKind: 'directory',
                    revealError: 'Could not open file manager',
                },
                oncancel: vi.fn(),
                ondone,
                onreveal: vi.fn(),
            },
        });

        expect(screen.getByRole('alert').textContent).toContain('Could not open file manager');
        await fireEvent.keyDown(screen.getByRole('dialog', { name: 'Export WAV complete' }), { key: 'Escape' });
        expect(ondone).toHaveBeenCalledOnce();
    });
});
