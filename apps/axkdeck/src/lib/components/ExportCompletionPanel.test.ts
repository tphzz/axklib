import { cleanup, render, screen } from '@testing-library/svelte';
import { afterEach, describe, expect, it } from 'vitest';

import ExportCompletionPanel from './ExportCompletionPanel.svelte';

afterEach(cleanup);

describe('ExportCompletionPanel', () => {
    it('renders summary rows, keyboard-focusable warnings list, and reveal error alert', () => {
        render(ExportCompletionPanel, {
            props: {
                completion: {
                    headline: 'WAV export saved',
                    detail: 'Exported 2 WAV files from Piano to Piano_WAV.',
                    rows: [
                        { label: 'Source', value: 'Piano' },
                        { label: 'Destination', value: 'Piano_WAV', mono: true },
                    ],
                    warnings: ['Clipped 1 sample peak', 'Skipped empty wave'],
                    revealToken: 'reveal-1',
                    revealKind: 'directory',
                    revealError: 'Exported folder no longer exists at its saved location',
                },
            },
        });

        expect(screen.getByText('WAV export saved')).toBeTruthy();
        expect(screen.getByText('Piano_WAV')).toBeTruthy();
        const warningsRegion = screen.getByRole('region', { name: 'Export warning details' });
        expect(warningsRegion.getAttribute('tabindex')).toBe('0');
        expect(screen.getByText('2 warnings')).toBeTruthy();
        expect(screen.getByText('Clipped 1 sample peak')).toBeTruthy();
        expect(screen.getByRole('alert').textContent).toContain(
            'Exported folder no longer exists at its saved location',
        );
    });
});
