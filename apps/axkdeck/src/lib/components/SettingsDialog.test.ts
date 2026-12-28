import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import { ASeriesPreferences, type ASeriesGeneration } from '../aSeriesPreferences.svelte';
import { ConvertWithMossState } from '../../features/convert-with-moss/state.svelte';
import type { InterfaceScaleController, InterfaceScaleMode, InterfaceScaleState } from '../interfaceScale';
import type { RemoteServerSettingsView } from '../serverSettings';
import { hasOpenFloatingOverlay, isSettingsShortcut } from '../../features/workspace/shortcuts';
import SettingsDialog from './SettingsDialog.svelte';

async function createPreferences(generation: ASeriesGeneration = 'A3000') {
    const save = vi.fn().mockResolvedValue(undefined);
    const preferences = new ASeriesPreferences({ load: async () => generation, save });
    await preferences.ready;
    return { preferences, save };
}

function createScaleController(initial: InterfaceScaleState = { mode: 'auto', appliedZoom: 1.25 }) {
    let current = { ...initial };
    const listeners = new Set<(state: InterfaceScaleState) => void>();
    const setMode = vi.fn(async (mode: InterfaceScaleMode) => {
        current = { mode, appliedZoom: mode === 'auto' ? initial.appliedZoom : Number(mode) };
        for (const listener of listeners) listener({ ...current });
    });
    const controller: InterfaceScaleController = {
        state: () => ({ ...current }),
        setMode,
        subscribe: (listener) => {
            listeners.add(listener);
            listener({ ...current });
            return () => listeners.delete(listener);
        },
        dispose: async () => undefined,
    };
    return { controller, setMode };
}

describe('SettingsDialog', () => {
    it.each([
        { generation: 'A3000' as const, label: 'a3k' },
        { generation: 'A4000_A5000' as const, label: 'a4k/a5k' },
    ])(
        'starts with the saved $label generation and A3k first in browser mode without desktop tabs',
        async ({ generation, label }) => {
            const { preferences, save } = await createPreferences(generation);
            render(SettingsDialog, { props: { isDesktop: false, preferences, onclose: vi.fn() } });

            expect(screen.queryByRole('tablist', { name: 'Settings sections' })).toBeNull();
            expect(screen.queryByRole('group', { name: 'Interface scale' })).toBeNull();
            const choices = screen.getByRole('group', { name: 'Preferred A-Series generation' });
            expect(choices.classList).toContain('dialog-segmented-control');
            expect(
                within(choices)
                    .getAllByRole('button')
                    .map((button) => button.textContent?.trim()),
            ).toEqual(['a3k', 'a4k/a5k']);
            expect(within(choices).getByRole('button', { name: label }).getAttribute('aria-pressed')).toBe('true');
            expect(save).not.toHaveBeenCalled();
        },
    );

    it.each(['Cancel', 'Close'])(
        'discards unsaved generation and interface scale drafts through %s',
        async (action) => {
            const { preferences, save } = await createPreferences();
            const { controller, setMode } = createScaleController({ mode: 'auto', appliedZoom: 1.25 });
            const onclose = vi.fn();
            render(SettingsDialog, {
                props: {
                    isDesktop: true,
                    preferences,
                    interfaceScaling: controller,
                    loadServerSettings: vi.fn(),
                    onclose,
                },
            });

            await fireEvent.click(screen.getByRole('button', { name: '150%' }));
            await fireEvent.click(screen.getByRole('button', { name: 'a4k/a5k' }));
            expect(setMode).not.toHaveBeenCalled();
            expect(preferences.generation).toBe('A3000');

            await fireEvent.click(screen.getByRole('button', { name: action }));

            expect(onclose).toHaveBeenCalledOnce();
            expect(save).not.toHaveBeenCalled();
            expect(setMode).not.toHaveBeenCalled();
            expect(preferences.generation).toBe('A3000');
        },
    );

    it('applies interface scale and generation only on Save and locks dialog while saving', async () => {
        const { preferences, save } = await createPreferences();
        const { controller, setMode } = createScaleController({ mode: 'auto', appliedZoom: 1.25 });
        let resolveSave: () => void = () => undefined;
        save.mockReturnValueOnce(
            new Promise<void>((resolve) => {
                resolveSave = resolve;
            }),
        );
        const onclose = vi.fn();
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                preferences,
                interfaceScaling: controller,
                loadServerSettings: vi.fn(),
                onclose,
            },
        });

        expect(screen.getByText(/Active display: Auto \(125%\)/)).toBeTruthy();
        await fireEvent.click(screen.getByRole('button', { name: '125%' }));
        expect(setMode).not.toHaveBeenCalled();
        await fireEvent.click(screen.getByRole('button', { name: 'a4k/a5k' }));

        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));
        await waitFor(() => expect(save).toHaveBeenCalledExactlyOnceWith('A4000_A5000'));
        expect(preferences.generation).toBe('A3000');
        expect(onclose).not.toHaveBeenCalled();
        for (const name of ['Save', 'Cancel', 'Close', 'a3k', 'a4k/a5k', 'Auto', '125%']) {
            expect((screen.getByRole('button', { name }) as HTMLButtonElement).disabled).toBe(true);
        }
        expect((screen.getByRole('tab', { name: 'Server' }) as HTMLButtonElement).disabled).toBe(true);
        await fireEvent.keyDown(screen.getByRole('dialog', { name: 'Settings' }), { key: 'Escape' });
        expect(onclose).not.toHaveBeenCalled();

        resolveSave();

        await waitFor(() => expect(onclose).toHaveBeenCalledOnce());
        expect(setMode).toHaveBeenCalledExactlyOnceWith('1.25');
        expect(preferences.generation).toBe('A4000_A5000');
    });

    it('keeps failed saves open without publishing and retries the retained draft', async () => {
        const { preferences, save } = await createPreferences();
        save.mockRejectedValueOnce(new Error('Preferences could not be written'));
        const onclose = vi.fn();
        render(SettingsDialog, { props: { isDesktop: false, preferences, onclose } });
        await fireEvent.click(screen.getByRole('button', { name: 'a4k/a5k' }));

        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));

        await waitFor(() =>
            expect(screen.getByRole('status').textContent).toContain('Preferences could not be written'),
        );
        expect(screen.getByRole('dialog', { name: 'Settings' })).toBeTruthy();
        expect(preferences.generation).toBe('A3000');
        expect(onclose).not.toHaveBeenCalled();
        expect(screen.getByRole('button', { name: 'a4k/a5k' }).getAttribute('aria-pressed')).toBe('true');

        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));

        await waitFor(() => expect(onclose).toHaveBeenCalledOnce());
        expect(save.mock.calls).toEqual([['A4000_A5000'], ['A4000_A5000']]);
        expect(preferences.generation).toBe('A4000_A5000');
    });

    it('disables General editing when preferences fail to load while keeping the Server tab reachable', async () => {
        const save = vi.fn();
        const preferences = new ASeriesPreferences({
            load: async () => {
                throw new Error('Preferences could not be read');
            },
            save,
        });
        await preferences.ready;
        const loadServerSettings = vi.fn<() => Promise<RemoteServerSettingsView>>().mockResolvedValue({
            mode: 'local',
            baseUrl: null,
            tokenConfigured: false,
            secureStorageError: null,
        });
        render(SettingsDialog, {
            props: { isDesktop: true, preferences, loadServerSettings, onclose: vi.fn() },
        });

        expect(screen.getByRole('status').textContent).toContain('Preferences could not be read');
        for (const name of ['Save', 'a3k', 'a4k/a5k']) {
            expect((screen.getByRole('button', { name }) as HTMLButtonElement).disabled).toBe(true);
        }

        await fireEvent.click(screen.getByRole('tab', { name: 'Server' }));
        await waitFor(() => expect(loadServerSettings).toHaveBeenCalledOnce());
        expect(screen.getByText('Local server')).toBeTruthy();
        expect((screen.getByRole('button', { name: 'Restart local server' }) as HTMLButtonElement).disabled).toBe(
            false,
        );
    });

    it('never renders a stored bearer token, submits an explicit replacement, and locks dismissal while connecting', async () => {
        const { preferences } = await createPreferences();
        let resolveConnect: () => void = () => undefined;
        const saveRemoteConnection = vi.fn().mockReturnValue(
            new Promise<void>((resolve) => {
                resolveConnect = resolve;
            }),
        );
        const onclose = vi.fn();
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                initialTab: 'server',
                preferences,
                loadServerSettings: vi.fn().mockResolvedValue({
                    mode: 'remote',
                    baseUrl: 'https://sampler.example.test/api/v1',
                    tokenConfigured: true,
                    secureStorageError: null,
                }),
                saveRemoteConnection,
                switchToLocalConnection: vi.fn(),
                onclose,
            },
        });

        await waitFor(() =>
            expect((screen.getByLabelText('Server URL') as HTMLInputElement).value).toBe(
                'https://sampler.example.test/api/v1',
            ),
        );
        const token = screen.getByLabelText('Access token') as HTMLInputElement;
        expect(token.value).toBe('');
        expect(token.type).toBe('password');

        await fireEvent.input(token, { target: { value: '0123456789abcdef0123456789abcdef' } });
        const connect = screen.getByRole('button', { name: 'Connect' }) as HTMLButtonElement;
        await fireEvent.click(connect);

        expect(saveRemoteConnection).toHaveBeenCalledWith({
            baseUrl: 'https://sampler.example.test/api/v1',
            bearerToken: '0123456789abcdef0123456789abcdef',
        });
        expect(connect.textContent?.trim()).toBe('Connect');
        expect(connect.disabled).toBe(true);
        expect((screen.getByRole('button', { name: 'Close' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('tab', { name: 'General' }) as HTMLButtonElement).disabled).toBe(true);
        await fireEvent.keyDown(screen.getByRole('dialog', { name: 'Settings' }), { key: 'Escape' });
        expect(onclose).not.toHaveBeenCalled();

        resolveConnect();
        await waitFor(() => expect(connect.disabled).toBe(false));
    });

    it('supports local server recovery, keeps utility actions separate, and retains draft across tab switches', async () => {
        const { preferences } = await createPreferences();
        const switchToLocalConnection = vi.fn().mockResolvedValue(undefined);
        const loadServerSettings = vi.fn().mockResolvedValue({
            mode: 'local',
            baseUrl: null,
            tokenConfigured: false,
            secureStorageError: 'axklib-server process 42 exited unexpectedly',
        });
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                initialTab: 'server',
                preferences,
                loadServerSettings,
                saveRemoteConnection: vi.fn(),
                switchToLocalConnection,
                onclose: vi.fn(),
            },
        });

        await waitFor(() => expect(screen.getByRole('alert').textContent).toContain('exited unexpectedly'));
        const restart = screen.getByRole('button', { name: 'Restart local server' });
        const cancel = screen.getByRole('button', { name: 'Cancel' });
        const connect = screen.getByRole('button', { name: 'Connect' });
        expect(cancel.parentElement).toBe(connect.parentElement);
        expect(restart.parentElement).not.toBe(connect.parentElement);

        await fireEvent.input(screen.getByLabelText('Server URL'), { target: { value: 'https://rack.local:8443' } });
        await fireEvent.click(screen.getByRole('tab', { name: 'General' }));
        await fireEvent.click(screen.getByRole('tab', { name: 'Server' }));
        expect((screen.getByLabelText('Server URL') as HTMLInputElement).value).toBe('https://rack.local:8443');
        expect(loadServerSettings).toHaveBeenCalledOnce();

        await fireEvent.click(screen.getByRole('button', { name: 'Restart local server' }));
        expect(switchToLocalConnection).toHaveBeenCalledOnce();
    });

    it('shows a loading status while preferences are still loading and sets initial focus on the active General control', async () => {
        let resolveLoad: (generation: ASeriesGeneration) => void = () => undefined;
        const preferences = new ASeriesPreferences({
            load: () =>
                new Promise<ASeriesGeneration>((resolve) => {
                    resolveLoad = resolve;
                }),
            save: vi.fn().mockResolvedValue(undefined),
        });
        const { controller } = createScaleController({ mode: '1.25', appliedZoom: 1.25 });
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                preferences,
                interfaceScaling: controller,
                loadServerSettings: vi.fn(),
                onclose: vi.fn(),
            },
        });

        expect(screen.getByRole('status').textContent).toBe('Loading settings…');
        expect((screen.getByRole('button', { name: 'Save' }) as HTMLButtonElement).disabled).toBe(true);

        resolveLoad('A3000');
        await waitFor(() => expect(screen.getByRole('status').textContent).toBe('Saved to local desktop settings'));
        await waitFor(() => expect(document.activeElement).toBe(screen.getByRole('button', { name: '125%' })));
    });

    it('loads Server settings only once on failure, shows Unavailable instead of Local server, and recovers on Retry', async () => {
        const { preferences } = await createPreferences();
        const loadServerSettings = vi
            .fn<() => Promise<RemoteServerSettingsView>>()
            .mockRejectedValueOnce(new Error('Could not read desktop settings file'))
            .mockResolvedValueOnce({
                mode: 'local',
                baseUrl: null,
                tokenConfigured: false,
                secureStorageError: null,
            });
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                initialTab: 'server',
                preferences,
                loadServerSettings,
                saveRemoteConnection: vi.fn(),
                switchToLocalConnection: vi.fn(),
                onclose: vi.fn(),
            },
        });

        await waitFor(() =>
            expect(screen.getByRole('alert').textContent).toContain('Could not read desktop settings file'),
        );
        // Let microtasks flush to guarantee no infinite retry loop fires after failure settles.
        await new Promise((resolve) => setTimeout(resolve, 30));
        expect(loadServerSettings).toHaveBeenCalledOnce();
        expect(screen.getByText('Unavailable')).toBeTruthy();
        expect(screen.queryByText('Local server')).toBeNull();
        expect(document.querySelector('.settings-mode-dot')).toBeNull();

        const retry = screen.getByRole('button', { name: 'Retry' });
        retry.focus();
        await fireEvent.click(retry);

        await waitFor(() => expect(screen.getByText('Local server')).toBeTruthy());
        expect(loadServerSettings).toHaveBeenCalledTimes(2);
        expect(screen.queryByRole('alert')).toBeNull();
        expect(document.querySelector('.settings-mode-dot')).not.toBeNull();
        expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true);
    });

    it('hides Retry on submit error and restores dialog focus after failed Save/Connect so Escape still works', async () => {
        const { preferences, save } = await createPreferences();
        save.mockRejectedValueOnce(new Error('Disk full'));
        const onclose = vi.fn();
        const first = render(SettingsDialog, { props: { isDesktop: false, preferences, onclose } });
        const saveButton = screen.getByRole('button', { name: 'Save' });
        saveButton.focus();
        // Simulate real-browser blur to document.body when the focused submit button becomes disabled during busy.
        saveButton.blur();
        await fireEvent.click(saveButton);
        await waitFor(() => expect(screen.getByRole('status').textContent).toContain('Disk full'));
        await waitFor(() =>
            expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true),
        );
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        expect(onclose).toHaveBeenCalledOnce();
        first.unmount();

        const oncloseServer = vi.fn();
        const saveRemoteConnection = vi.fn().mockRejectedValueOnce(new Error('Remote server refused connection'));
        render(SettingsDialog, {
            props: {
                isDesktop: true,
                initialTab: 'server',
                preferences,
                loadServerSettings: vi.fn().mockRejectedValueOnce(new Error('Initial config missing')),
                saveRemoteConnection,
                switchToLocalConnection: vi.fn(),
                onclose: oncloseServer,
            },
        });
        await waitFor(() => expect(screen.getByRole('button', { name: 'Retry' })).toBeTruthy());
        await fireEvent.input(screen.getByLabelText('Server URL'), {
            target: { value: 'https://sampler.example.net' },
        });
        await fireEvent.input(screen.getByLabelText('Access token'), {
            target: { value: '0123456789abcdef0123456789abcdef' },
        });
        const connect = screen.getByRole('button', { name: 'Connect' });
        connect.focus();
        connect.blur();
        await fireEvent.click(connect);

        await waitFor(() =>
            expect(screen.getByRole('alert').textContent).toContain('Remote server refused connection'),
        );
        expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
        await waitFor(() =>
            expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true),
        );
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        expect(oncloseServer).toHaveBeenCalledOnce();
    });

    it('recognizes Ctrl+, and Cmd+, desktop shortcuts without hijacking modified, repeated, editable, or overlay states', () => {
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',', ctrlKey: true }))).toBe(true);
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',', metaKey: true }))).toBe(true);
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',', ctrlKey: true, repeat: true }))).toBe(false);
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',', ctrlKey: true, shiftKey: true }))).toBe(
            false,
        );
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',', ctrlKey: true, altKey: true }))).toBe(false);
        expect(isSettingsShortcut(new KeyboardEvent('keydown', { key: ',' }))).toBe(false);

        for (const tag of ['input', 'textarea', 'select'] as const) {
            const element = document.createElement(tag);
            const event = new KeyboardEvent('keydown', { key: ',', ctrlKey: true });
            Object.defineProperty(event, 'target', { value: element });
            expect(isSettingsShortcut(event), tag).toBe(false);
        }
        const editable = document.createElement('div');
        editable.setAttribute('contenteditable', 'true');
        const editableEvent = new KeyboardEvent('keydown', { key: ',', ctrlKey: true });
        Object.defineProperty(editableEvent, 'target', { value: editable });
        expect(isSettingsShortcut(editableEvent)).toBe(false);

        const host = document.createElement('div');
        expect(hasOpenFloatingOverlay(host)).toBe(false);
        const popup = document.createElement('div');
        popup.className = 'select-popup';
        host.append(popup);
        expect(hasOpenFloatingOverlay(host)).toBe(true);
        popup.className = 'editor-select-popup';
        expect(hasOpenFloatingOverlay(host)).toBe(true);
        popup.className = '';
        popup.setAttribute('role', 'menu');
        expect(hasOpenFloatingOverlay(host)).toBe(true);
    });

    it('shows the External tools tab whenever a connected transport is available', async () => {
        const { preferences } = await createPreferences();
        const transport = {
            connectionMode: 'local',
            convertWithMossSettings: vi.fn().mockResolvedValue({
                mode: 'AUTO',
                status: 'AVAILABLE',
                statusMessage: '',
                configurationEditable: true,
                cliOverrideActive: false,
                stagingOverriddenByCli: false,
                configuredExecutablePath: null,
                resolvedExecutablePath: '/opt/convertwithmoss/bin/ConvertWithMossCLI',
                configuredStagingDirectory: null,
                effectiveStagingDirectory: '/tmp/cwm',
                version: '22.2.0',
                supportsImport: true,
                supportsExport: true,
                importSourceFormats: [],
                exportDestinationFormats: [],
                configurationIssue: null,
                revision: 1,
            }),
            refreshConvertWithMossSettings: vi.fn(),
            updateConvertWithMossSettings: vi.fn(),
        };

        render(SettingsDialog, {
            props: {
                isDesktop: false,
                preferences,
                transport: transport as never,
                onclose: vi.fn(),
            },
        });

        const tablist = screen.getByRole('tablist', { name: 'Settings sections' });
        expect(
            within(tablist)
                .getAllByRole('tab')
                .map((tab) => tab.textContent?.trim()),
        ).toEqual(['General', 'External tools']);
        await fireEvent.click(within(tablist).getByRole('tab', { name: 'External tools' }));
        await waitFor(() => expect(screen.getByText('Ready · v22.2.0')).toBeTruthy());
    });

    it('closes SettingsDialog after saving External tools, applies state before closing, locks while saving, and recovers focus on failure or verification warning', async () => {
        const { preferences } = await createPreferences();
        const initial = {
            mode: 'AUTO' as const,
            detectionSource: 'AUTO' as const,
            status: 'AVAILABLE' as const,
            statusMessage: '',
            configurationEditable: true,
            cliOverrideActive: false,
            stagingOverriddenByCli: false,
            configuredExecutablePath: null,
            resolvedExecutablePath: '/opt/convertwithmoss/bin/ConvertWithMossCLI',
            configuredStagingDirectory: null,
            effectiveStagingDirectory: '/tmp/cwm',
            version: '22.2.0',
            supportsImport: true,
            supportsExport: true,
            importSourceFormats: [],
            exportDestinationFormats: [],
            configurationIssue: null,
            revision: 1,
        };
        const unsupported = {
            ...initial,
            mode: 'CUSTOM' as const,
            status: 'UNSUPPORTED_VERSION' as const,
            configuredExecutablePath: '/opt/old/ConvertWithMossCLI',
            resolvedExecutablePath: '/opt/old/ConvertWithMossCLI',
            version: '22.1.0',
            statusMessage: 'ConvertWithMoss 22.1.0 is older than minimum 22.2.0.',
            supportsImport: false,
            supportsExport: false,
            revision: 2,
        };
        const updated = {
            ...initial,
            mode: 'DISABLED' as const,
            status: 'DISABLED' as const,
            supportsImport: false,
            supportsExport: false,
            revision: 3,
        };
        let resolveSave: (value: typeof updated) => void = () => undefined;
        const updateConvertWithMossSettings = vi
            .fn()
            .mockRejectedValueOnce(new Error('Could not persist external tools settings'))
            .mockResolvedValueOnce(unsupported)
            .mockImplementationOnce(
                () =>
                    new Promise<typeof updated>((resolve) => {
                        resolveSave = resolve;
                    }),
            );
        const transport = {
            connectionMode: 'local',
            convertWithMossSettings: vi.fn().mockResolvedValue(initial),
            refreshConvertWithMossSettings: vi.fn(),
            updateConvertWithMossSettings,
        };
        const convertWithMoss = new ConvertWithMossState(transport as never);
        const events: string[] = [];
        const applySpy = vi.spyOn(convertWithMoss, 'applySettings').mockImplementation((next) => {
            events.push(`apply:${next.revision}:${next.status}`);
            convertWithMoss.settings = next;
            convertWithMoss.loaded = true;
        });
        const onclose = vi.fn(() => {
            events.push('close');
        });
        const first = render(SettingsDialog, {
            props: {
                isDesktop: false,
                initialTab: 'external-tools',
                preferences,
                transport: transport as never,
                convertWithMoss,
                onclose,
            },
        });

        await waitFor(() => expect(screen.getByText('Ready · v22.2.0')).toBeTruthy());
        await fireEvent.click(screen.getByRole('button', { name: 'Disabled' }));

        // 1. Rejected save keeps dialog open and restores focus inside dialog so Escape works.
        const saveButton = screen.getByRole('button', { name: 'Save' });
        saveButton.focus();
        saveButton.blur();
        await fireEvent.click(saveButton);
        await waitFor(() =>
            expect(screen.getByRole('alert').textContent).toContain('Could not persist external tools settings'),
        );
        expect(onclose).not.toHaveBeenCalled();
        await waitFor(() =>
            expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true),
        );

        // 2. 200 OK save with UNSUPPORTED_VERSION updates state, stays open with warning, and keeps Escape working.
        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));
        await waitFor(() => expect(screen.getByText('v22.1.0 unsupported')).toBeTruthy());
        expect(document.querySelector('.dialog-footer-status')?.textContent).toBe('Saved — unsupported version');
        expect(onclose).not.toHaveBeenCalled();
        await waitFor(() =>
            expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true),
        );

        // 3. 200 OK save with DISABLED locks while busy, applies state strictly before onclose(), and closes.
        await fireEvent.click(screen.getByRole('button', { name: 'Disabled' }));
        await fireEvent.click(screen.getByRole('button', { name: 'Save' }));
        await waitFor(() => expect(updateConvertWithMossSettings).toHaveBeenCalledTimes(3));
        expect(onclose).not.toHaveBeenCalled();
        expect((screen.getByRole('button', { name: 'Save' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('button', { name: 'Close' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('tab', { name: 'General' }) as HTMLButtonElement).disabled).toBe(true);
        await fireEvent.keyDown(screen.getByRole('dialog', { name: 'Settings' }), { key: 'Escape' });
        expect(onclose).not.toHaveBeenCalled();

        resolveSave(updated);
        await waitFor(() => expect(onclose).toHaveBeenCalledOnce());
        expect(applySpy).toHaveBeenCalledWith(updated);
        expect(events.slice(-2)).toEqual(['apply:3:DISABLED', 'close']);

        // Also confirm Escape dismissal works after a retained verification warning in a fresh dialog.
        const oncloseEsc = vi.fn();
        const transportEsc = {
            connectionMode: 'local',
            convertWithMossSettings: vi.fn().mockResolvedValue(initial),
            refreshConvertWithMossSettings: vi.fn(),
            updateConvertWithMossSettings: vi.fn().mockResolvedValue(unsupported),
        };
        first.unmount();
        render(SettingsDialog, {
            props: {
                isDesktop: false,
                initialTab: 'external-tools',
                preferences,
                transport: transportEsc as never,
                onclose: oncloseEsc,
            },
        });
        await waitFor(() => expect(screen.getByText('Ready · v22.2.0')).toBeTruthy());
        const save2 = screen.getByRole('button', { name: 'Save' });
        save2.focus();
        save2.blur();
        await fireEvent.click(save2);
        await waitFor(() => expect(screen.getByText('v22.1.0 unsupported')).toBeTruthy());
        await waitFor(() =>
            expect(screen.getByRole('dialog', { name: 'Settings' }).contains(document.activeElement)).toBe(true),
        );
        await fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
        expect(oncloseEsc).toHaveBeenCalledOnce();
    });
});
