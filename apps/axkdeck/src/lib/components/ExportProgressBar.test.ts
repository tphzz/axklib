import { cleanup, render, screen } from '@testing-library/svelte';
import { afterEach, describe, expect, it } from 'vitest';

import ExportProgressBar from './ExportProgressBar.svelte';

afterEach(cleanup);

describe('ExportProgressBar', () => {
    it('renders determinate percentage and polite status by default', () => {
        render(ExportProgressBar, {
            props: {
                phaseLabel: 'Writing WAV files',
                percent: 62.4,
                detailLabel: 'Track 01.wav',
            },
        });

        expect(screen.getByRole('status').textContent).toBe('Writing WAV files');
        expect(screen.getByText('62%')).toBeTruthy();
        expect(screen.getByRole('progressbar', { name: 'Writing WAV files: 62%' })).toBeTruthy();
        expect(screen.getByText('Track 01.wav')).toBeTruthy();
    });

    it('falls back to indeterminate mode for null or non-finite progress values', () => {
        render(ExportProgressBar, {
            props: {
                phaseLabel: 'Saving files',
                percent: Number.NaN,
            },
        });

        const bar = screen.getByRole('progressbar', { name: 'Saving files' });
        expect(bar.classList.contains('is-indeterminate')).toBe(true);
        expect(screen.queryByText(/NaN/)).toBeNull();
    });

    it('omits role="status" when announcePhase is false so parent footer remains the sole live region', () => {
        render(ExportProgressBar, {
            props: {
                phaseLabel: 'Exporting files',
                percent: 25,
                announcePhase: false,
            },
        });

        expect(screen.queryByRole('status')).toBeNull();
        expect(screen.getByText('Exporting files')).toBeTruthy();
    });
});
