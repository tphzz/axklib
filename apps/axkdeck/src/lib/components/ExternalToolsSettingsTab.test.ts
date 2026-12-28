import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { convertWithMossWebsiteUrl, type ConvertWithMossSettings } from '../convertWithMoss';
import type { ImageTransport } from '../transport';
import ExternalToolsSettingsTab from './ExternalToolsSettingsTab.svelte';

vi.mock('../nativeConvertWithMoss', () => ({
    selectLocalConvertWithMossExecutable: vi.fn(),
    selectLocalConvertWithMossStagingDirectory: vi.fn(),
    commitLocalConvertWithMossSettings: vi.fn(),
    openConvertWithMossWebsite: vi.fn(),
}));

import {
    commitLocalConvertWithMossSettings,
    openConvertWithMossWebsite,
    selectLocalConvertWithMossExecutable,
    selectLocalConvertWithMossStagingDirectory,
} from '../nativeConvertWithMoss';

function makeSettings(overrides: Partial<ConvertWithMossSettings> = {}): ConvertWithMossSettings {
    return {
        mode: 'AUTO',
        detectionSource: 'AUTO',
        status: 'AVAILABLE',
        statusMessage: '',
        configurationEditable: true,
        cliOverrideActive: false,
        stagingOverriddenByCli: false,
        configuredExecutablePath: null,
        resolvedExecutablePath: '/opt/convertwithmoss/bin/ConvertWithMossCLI',
        configuredStagingDirectory: null,
        effectiveStagingDirectory: '/var/tmp/axklib/convertwithmoss-staging',
        version: '22.2.0',
        supportsImport: true,
        supportsExport: true,
        importSourceFormats: [
            { id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' },
            { id: 'sfz', label: 'SFZ', group: 'Open Standards' },
        ],
        exportDestinationFormats: [{ id: 'sfz', label: 'SFZ', group: 'Open Standards' }],
        configurationIssue: null,
        revision: 3,
        ...overrides,
    };
}

function makeTransport(
    settings: ConvertWithMossSettings,
    connectionMode: ImageTransport['connectionMode'] = 'local',
): ImageTransport {
    return {
        connectionMode,
        convertWithMossSettings: vi.fn().mockResolvedValue(settings),
        refreshConvertWithMossSettings: vi.fn().mockResolvedValue(settings),
        updateConvertWithMossSettings: vi.fn().mockResolvedValue(settings),
    } as unknown as ImageTransport;
}

describe('ExternalToolsSettingsTab', () => {
    beforeEach(() => {
        vi.clearAllMocks();
    });

    it('renders Available state with detected version, format summary, and auto-detected executable path', () => {
        const settings = makeSettings();
        const transport = makeTransport(settings, 'local');

        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: settings, oncancel: vi.fn() },
        });

        expect(screen.getByText('Ready · v22.2.0')).toBeTruthy();
        expect(screen.getByText(/2 import formats · 1 export format · A-Series read & write supported/)).toBeTruthy();
        const resolved = screen.getByLabelText('Resolved executable (auto-detected)') as HTMLInputElement;
        expect(resolved.value).toBe('/opt/convertwithmoss/bin/ConvertWithMossCLI');
        expect(resolved.readOnly).toBe(true);
        expect(screen.getByRole('button', { name: 'Save' })).toBeTruthy();
        expect(screen.getByRole('button', { name: 'Cancel' })).toBeTruthy();
    });

    it('renders Not found warning and commits custom executable and staging paths via native bridge on desktop local', async () => {
        const unavailable = makeSettings({
            status: 'UNAVAILABLE',
            resolvedExecutablePath: null,
            version: null,
            supportsImport: false,
            supportsExport: false,
            importSourceFormats: [],
            exportDestinationFormats: [],
            statusMessage: 'ConvertWithMoss executable was not found.',
        });
        const updated = makeSettings({
            mode: 'CUSTOM',
            configuredExecutablePath: '/custom/ConvertWithMossCLI',
            resolvedExecutablePath: '/custom/ConvertWithMossCLI',
            configuredStagingDirectory: '/fast-ssd/cwm',
            effectiveStagingDirectory: '/fast-ssd/cwm',
            revision: 4,
        });
        vi.mocked(selectLocalConvertWithMossExecutable).mockResolvedValueOnce({
            candidateId: 'exec-cand-1',
            displayPath: '/custom/ConvertWithMossCLI',
        });
        vi.mocked(selectLocalConvertWithMossStagingDirectory).mockResolvedValueOnce({
            candidateId: 'stage-cand-1',
            displayPath: '/fast-ssd/cwm',
        });
        vi.mocked(commitLocalConvertWithMossSettings).mockResolvedValueOnce(updated);

        const onupdated = vi.fn();
        const transport = makeTransport(unavailable, 'local');
        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: unavailable, onupdated, oncancel: vi.fn() },
        });

        expect(screen.getByText('Not found')).toBeTruthy();
        expect(screen.getByText(/ConvertWithMoss was not found automatically/)).toBeTruthy();

        await fireEvent.click(screen.getByRole('button', { name: 'Custom path' }));
        expect((screen.getByRole('button', { name: 'Save' }) as HTMLButtonElement).disabled).toBe(true);

        const browseButtons = screen.getAllByRole('button', { name: 'Browse…' });
        await fireEvent.click(browseButtons[0]!);
        await waitFor(() =>
            expect((screen.getByLabelText('Custom executable path') as HTMLInputElement).value).toBe(
                '/custom/ConvertWithMossCLI',
            ),
        );

        await fireEvent.click(browseButtons[1]!);
        await waitFor(() =>
            expect((screen.getByLabelText('Staging folder') as HTMLInputElement).value).toBe('/fast-ssd/cwm'),
        );

        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));
        await waitFor(() => expect(commitLocalConvertWithMossSettings).toHaveBeenCalledOnce());
        expect(commitLocalConvertWithMossSettings).toHaveBeenCalledWith({
            mode: 'CUSTOM',
            revision: 3,
            executableCandidateId: 'exec-cand-1',
            executablePath: null,
            clearExecutable: false,
            stagingCandidateId: 'stage-cand-1',
            stagingDirectory: null,
            clearStaging: false,
        });
        expect(onupdated).toHaveBeenCalledWith(updated);
    });

    it('saves settings via HTTP PUT when running in browser mode on loopback', async () => {
        const initial = makeSettings({ mode: 'AUTO', configuredStagingDirectory: '/tmp/old-stage' });
        const saved = makeSettings({ mode: 'DISABLED', configuredStagingDirectory: null, revision: 4 });
        const transport = makeTransport(initial, 'local');
        vi.mocked(transport.updateConvertWithMossSettings).mockResolvedValueOnce(saved);

        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: false, initialSettings: initial, oncancel: vi.fn() },
        });

        await fireEvent.click(screen.getByRole('button', { name: 'Disabled' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Reset' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));

        await waitFor(() => expect(transport.updateConvertWithMossSettings).toHaveBeenCalledOnce());
        expect(transport.updateConvertWithMossSettings).toHaveBeenCalledWith({
            mode: 'DISABLED',
            revision: 3,
            executablePath: null,
            stagingDirectory: null,
        });
        expect(commitLocalConvertWithMossSettings).not.toHaveBeenCalled();
    });

    it('renders remote read-only mode with neutral host text, lock banner, disabled inputs, and Close-only footer', () => {
        const remote = makeSettings({
            configurationEditable: false,
            configuredExecutablePath: null,
            resolvedExecutablePath: null,
            configuredStagingDirectory: null,
            effectiveStagingDirectory: null,
        });
        const transport = makeTransport(remote, 'remote');
        const oncancel = vi.fn();

        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: remote, oncancel },
        });

        expect(screen.getByText(/Configured on the remote server host/)).toBeTruthy();
        expect((screen.getByLabelText('Server executable (read-only)') as HTMLInputElement).value).toBe(
            'Managed on remote server host',
        );
        expect(screen.queryByRole('button', { name: 'Save' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'Browse…' })).toBeNull();
        expect(screen.getByRole('button', { name: 'Close' })).toBeTruthy();
        expect((screen.getByRole('button', { name: 'Auto-detect' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByLabelText('Staging folder') as HTMLInputElement).disabled).toBe(true);
    });

    it('disables Save when both executable and staging are CLI-locked', () => {
        const lockedBoth = makeSettings({ cliOverrideActive: true, stagingOverriddenByCli: true });
        const transport = makeTransport(lockedBoth, 'local');

        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: lockedBoth, oncancel: vi.fn() },
        });

        expect((screen.getByRole('button', { name: 'Save' }) as HTMLButtonElement).disabled).toBe(true);
        expect(screen.getByText('Locked by server CLI flags')).toBeTruthy();
    });

    it('refreshes detection via Detect again and renders CLI override lock notice', async () => {
        const locked = makeSettings({ cliOverrideActive: true, status: 'AVAILABLE' });
        const refreshed = makeSettings({ cliOverrideActive: true, version: '22.3.0', revision: 4 });
        const transport = makeTransport(locked, 'local');
        vi.mocked(transport.refreshConvertWithMossSettings).mockResolvedValueOnce(refreshed);
        const onupdated = vi.fn();

        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: locked, onupdated, oncancel: vi.fn() },
        });

        expect(screen.getByText(/locked by an axklib-server command-line flag/)).toBeTruthy();
        expect((screen.getByRole('button', { name: 'Custom path' }) as HTMLButtonElement).disabled).toBe(true);

        await fireEvent.click(screen.getByRole('button', { name: 'Detect again' }));
        await waitFor(() => expect(transport.refreshConvertWithMossSettings).toHaveBeenCalledOnce());
        expect(onupdated).toHaveBeenCalledWith(refreshed);
        expect(screen.getByText('Ready · v22.3.0')).toBeTruthy();
    });

    it('opens the ConvertWithMoss website via Tauri on desktop and keeps a native external link in browser mode', async () => {
        const settings = makeSettings();
        const transport = makeTransport(settings, 'local');
        vi.mocked(openConvertWithMossWebsite).mockResolvedValueOnce(undefined);

        const { unmount } = render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: true, initialSettings: settings, oncancel: vi.fn() },
        });

        const desktopLink = screen.getByRole('link', { name: 'Website' }) as HTMLAnchorElement;
        expect(desktopLink.getAttribute('href')).toBe(convertWithMossWebsiteUrl);
        expect(desktopLink.getAttribute('target')).toBe('_blank');
        expect(desktopLink.getAttribute('rel')).toBe('noopener noreferrer');
        await fireEvent.click(desktopLink);
        expect(openConvertWithMossWebsite).toHaveBeenCalledOnce();
        unmount();

        vi.clearAllMocks();
        render(ExternalToolsSettingsTab, {
            props: { transport, isDesktop: false, initialSettings: settings, oncancel: vi.fn() },
        });
        const browserLink = screen.getByRole('link', { name: 'Website' }) as HTMLAnchorElement;
        expect(browserLink.getAttribute('href')).toBe(convertWithMossWebsiteUrl);
        await fireEvent.click(browserLink);
        expect(openConvertWithMossWebsite).not.toHaveBeenCalled();
    });
});
