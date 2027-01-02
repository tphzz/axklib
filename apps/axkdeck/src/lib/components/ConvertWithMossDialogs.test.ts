import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import ConvertWithMossExportDestinationDialog from './ConvertWithMossExportDestinationDialog.svelte';
import ConvertWithMossImportSourceDialog from './ConvertWithMossImportSourceDialog.svelte';
import ConvertWithMossProgressDialog from './ConvertWithMossProgressDialog.svelte';

describe('ConvertWithMoss dialogs', () => {
    it('disables Convert & review until a source is selected and forwards options on submit', async () => {
        const onchoosefiles = vi.fn();
        const onchoosefolder = vi.fn();
        const onsampleoutput = vi.fn();
        const onlibraryname = vi.fn();
        const onconfirm = vi.fn();
        const oncancel = vi.fn();

        const { rerender } = render(ConvertWithMossImportSourceDialog, {
            props: {
                format: { id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' },
                targetLabel: 'HD00.hds · Partition 1',
                sourceLabel: '',
                sourceIsDirectory: false,
                sampleOutput: 'STEREO',
                libraryName: '',
                error: '',
                onchoosefiles,
                onchoosefolder,
                onsampleoutput,
                onlibraryname,
                onconfirm,
                oncancel,
            },
        });

        const submitButton = screen.getByRole('button', { name: 'Convert & review' }) as HTMLButtonElement;
        expect(submitButton.disabled).toBe(true);
        expect(screen.getByText('No source selected yet')).toBeTruthy();

        await fireEvent.click(screen.getByRole('button', { name: 'Choose files…' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Choose folder…' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Effect 1' }));
        await fireEvent.input(screen.getByLabelText('Library name'), { target: { value: 'Strings' } });

        expect(onchoosefiles).toHaveBeenCalledOnce();
        expect(onchoosefolder).toHaveBeenCalledOnce();
        expect(onsampleoutput).toHaveBeenCalledWith('EFFECT1');
        expect(onlibraryname).toHaveBeenCalledWith('Strings');

        await rerender({
            format: { id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' },
            targetLabel: 'HD00.hds · Partition 1',
            sourceLabel: 'GrandPiano.sf2',
            sourceIsDirectory: false,
            sampleOutput: 'EFFECT1',
            libraryName: 'Strings',
            libraryNameAutoFilled: true,
            error: '',
            onchoosefiles,
            onchoosefolder,
            onsampleoutput,
            onlibraryname,
            onconfirm,
            oncancel,
        });

        expect(screen.getByText('Auto-filled from source')).toBeTruthy();
        expect(submitButton.disabled).toBe(false);
        await fireEvent.click(submitButton);
        expect(onconfirm).toHaveBeenCalledOnce();
    });

    it('renders running determinate progress, live collapsible console output, and error recovery states in ConvertWithMossProgressDialog', async () => {
        const oncancel = vi.fn();
        const onretry = vi.fn();

        const { rerender } = render(ConvertWithMossProgressDialog, {
            props: {
                mode: 'import',
                title: 'Importing SoundFont 2 via ConvertWithMoss',
                phase: 'running',
                percent: 62,
                phaseLabel: 'Converting with ConvertWithMoss',
                detailLabel: 'Converting zone 14/22: GrandPiano_C3.wav',
                retainedSummary: 'Source: GrandPiano.sf2 · Output: Stereo Out',
                cancelling: false,
                error: '',
                consoleLines: [
                    { lineNumber: 1, stream: 'STDOUT', text: 'Analyzing: GrandPiano.sf2' },
                    { lineNumber: 2, stream: 'STDERR', text: 'Clamped loop end' },
                ],
                consoleTruncated: false,
                oncancel,
                onretry,
            },
        });

        expect(screen.getByText('62%')).toBeTruthy();
        const progress = screen.getByRole('progressbar') as HTMLProgressElement;
        expect(progress.value).toBe(62);
        expect(screen.getByRole('log').textContent).toContain('Analyzing: GrandPiano.sf2');
        expect(screen.getByRole('log').textContent).toContain('[stderr] Clamped loop end');
        expect(screen.queryByRole('button', { name: 'Hide' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'Show' })).toBeNull();
        const consoleToggle = screen.getByRole('button', { name: /ConvertWithMoss output/ });
        expect(consoleToggle.getAttribute('aria-expanded')).toBe('true');
        await fireEvent.click(consoleToggle);
        expect(consoleToggle.getAttribute('aria-expanded')).toBe('false');
        expect(screen.queryByRole('log')).toBeNull();
        await fireEvent.click(consoleToggle);
        expect(consoleToggle.getAttribute('aria-expanded')).toBe('true');
        expect(screen.getByRole('log')).toBeTruthy();
        expect((screen.getByRole('button', { name: 'Close' }) as HTMLButtonElement).disabled).toBe(false);
        await fireEvent.click(screen.getByRole('button', { name: 'Cancel' }));
        expect(oncancel).toHaveBeenCalledOnce();

        await rerender({
            mode: 'import',
            title: 'Import SoundFont 2 via ConvertWithMoss',
            phase: 'error',
            percent: 62,
            phaseLabel: '',
            detailLabel: '',
            retainedSummary: 'Source: GrandPiano.sf2 · Output: Stereo Out',
            cancelling: false,
            error: 'ConvertWithMoss exited with code 1: Unsupported compressed sample.',
            consoleLines: [
                { lineNumber: 1, stream: 'STDOUT', text: 'Analyzing: GrandPiano.sf2' },
                { lineNumber: 2, stream: 'STDERR', text: 'IOException: Unsupported compressed sample' },
            ],
            consoleTruncated: false,
            stagingCleanedUp: false,
            oncancel,
            onretry,
        });

        expect(screen.getByRole('alert').textContent).toContain('Unsupported compressed sample.');
        expect(screen.getByRole('alert').textContent).not.toContain('cleaned up automatically');
        expect(screen.getByRole('log').textContent).toContain('IOException: Unsupported compressed sample');
        expect(screen.getByText('Retained selection')).toBeTruthy();
        expect(screen.getByText('Source: GrandPiano.sf2 · Output: Stereo Out')).toBeTruthy();
        await waitFor(() => {
            expect(screen.getByRole('dialog').contains(document.activeElement)).toBe(true);
            expect(document.activeElement).toBe(screen.getByRole('button', { name: 'Try again' }));
        });
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        expect(oncancel).toHaveBeenCalledTimes(2);
        await fireEvent.click(screen.getByRole('button', { name: 'Try again' }));
        expect(onretry).toHaveBeenCalledOnce();
    });

    it('renders export destination chooser for desktop remote and hides local choice in browser mode', async () => {
        const onworkspace = vi.fn();
        const onlocal = vi.fn();
        const oncancel = vi.fn();

        const { rerender } = render(ConvertWithMossExportDestinationDialog, {
            props: {
                formatLabel: 'SFZ',
                sourceLabel: 'Strings',
                desktop: true,
                onworkspace,
                onlocal,
                oncancel,
            },
        });

        await fireEvent.click(screen.getByRole('button', { name: /Storage location/ }));
        await fireEvent.click(screen.getByRole('button', { name: /This computer/ }));
        expect(onworkspace).toHaveBeenCalledOnce();
        expect(onlocal).toHaveBeenCalledOnce();

        await rerender({
            formatLabel: 'SFZ',
            sourceLabel: 'Strings',
            desktop: false,
            onworkspace,
            onlocal,
            oncancel,
        });
        expect(screen.queryByRole('button', { name: /This computer/ })).toBeNull();
    });

    it('renders completed ConvertWithMoss export panel with collapsed console and Open folder action', async () => {
        const oncancel = vi.fn();
        const onreveal = vi.fn();
        render(ConvertWithMossProgressDialog, {
            props: {
                mode: 'export',
                title: 'Export to SFZ via ConvertWithMoss',
                phase: 'completed',
                percent: 100,
                phaseLabel: 'Export complete',
                detailLabel: 'Finished',
                retainedSummary: 'Source: Warm Strings · Format: SFZ',
                cancelling: false,
                error: '',
                completion: {
                    headline: 'Export complete',
                    detail: 'Exported 12 files to SFZ.',
                    rows: [
                        { label: 'Source', value: 'Warm Strings' },
                        { label: 'Destination', value: 'Warm Strings', mono: true },
                    ],
                    warnings: [],
                    revealToken: 'reveal-cwm-dialog',
                    revealKind: 'directory',
                    revealError: '',
                },
                consoleLines: [{ lineNumber: 1, stream: 'STDOUT', text: 'Finished.' }],
                oncancel,
                onreveal,
            },
        });

        expect(screen.getByText('Exported 12 files to SFZ.')).toBeTruthy();
        expect(screen.getByRole('button', { name: /ConvertWithMoss output/ }).getAttribute('aria-expanded')).toBe(
            'false',
        );
        const openButton = screen.getByRole('button', { name: 'Open folder' });
        const doneButton = screen.getByRole('button', { name: 'Done' });
        expect(openButton.classList.contains('secondary-button')).toBe(true);
        expect(doneButton.classList.contains('primary-button')).toBe(true);
        expect(openButton.compareDocumentPosition(doneButton) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
        await vi.waitFor(() => expect(document.activeElement).toBe(doneButton));
        await fireEvent.click(openButton);
        expect(onreveal).toHaveBeenCalledOnce();
        await fireEvent.click(doneButton);
        expect(oncancel).toHaveBeenCalledOnce();
    });
});
