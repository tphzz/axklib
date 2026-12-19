<script lang="ts">
    import WorkspaceShell from '../features/workspace/WorkspaceShell.svelte';
    import { ASeriesPreferences, provideASeriesPreferences } from '../lib/aSeriesPreferences.svelte';
    import type { InterfaceScaleController, InterfaceScaleMode, InterfaceScaleState } from '../lib/interfaceScale';
    import type { RemoteServerSettingsView } from '../lib/serverSettings';
    import SettingsDialog, { type SettingsTab } from '../lib/components/SettingsDialog.svelte';

    const params = new URLSearchParams(window.location.search);
    const initialTabParam = params.get('tab');
    const serverScenario = params.get('serverMode') ?? 'local';
    const prefsError = params.get('prefsError') === '1';

    const preferences = new ASeriesPreferences(
        prefsError
            ? {
                  load: async () => {
                      throw new Error('Could not read local A-Series preferences file.');
                  },
                  save: async () => undefined,
              }
            : undefined,
    );
    provideASeriesPreferences(preferences);
    let settingsTab = $state<SettingsTab | null>(
        initialTabParam === 'general' || initialTabParam === 'server' ? initialTabParam : null,
    );
    let scaleState = $state<InterfaceScaleState>({ mode: 'auto', appliedZoom: 1.25 });
    let serverLoadCount = $state(0);
    const scaleListeners = new Set<(state: InterfaceScaleState) => void>();
    const interfaceScaling: InterfaceScaleController = {
        state: () => ({ ...scaleState }),
        setMode: async (mode: InterfaceScaleMode) => {
            scaleState = { mode, appliedZoom: mode === 'auto' ? 1.25 : Number(mode) };
            for (const listener of scaleListeners) listener({ ...scaleState });
        },
        subscribe: (listener) => {
            scaleListeners.add(listener);
            listener({ ...scaleState });
            return () => scaleListeners.delete(listener);
        },
        dispose: async () => undefined,
    };

    async function loadServerSettings(): Promise<RemoteServerSettingsView> {
        serverLoadCount += 1;
        if (serverScenario === 'remote') {
            return {
                mode: 'remote',
                baseUrl: 'https://sampler.example.net',
                tokenConfigured: true,
                secureStorageError: null,
            };
        }
        if (serverScenario === 'load-error' && serverLoadCount === 1) {
            throw new Error('Unable to read server configuration from local settings.');
        }
        if (serverScenario === 'busy') {
            return {
                mode: 'local',
                baseUrl: 'https://sampler.example.net',
                tokenConfigured: false,
                secureStorageError: 'axklib-server process 42 exited unexpectedly.',
            };
        }
        return {
            mode: 'local',
            baseUrl: null,
            tokenConfigured: false,
            secureStorageError: null,
        };
    }

    async function saveRemoteConnection(): Promise<void> {
        if (serverScenario === 'submit-error') {
            throw new Error(
                'Could not reach https://sampler.example.net: connection refused. Check the server URL, TLS certificate, and firewall rules.',
            );
        }
        if (serverScenario === 'busy') {
            return new Promise<void>(() => undefined);
        }
    }

    async function switchToLocalConnection(): Promise<void> {
        if (serverScenario === 'busy') {
            return new Promise<void>(() => undefined);
        }
    }
</script>

{#snippet empty()}{/snippet}
{#snippet content()}
    <output aria-label="Saved generation">{preferences.generation}</output>
    <output aria-label="Saved scale">{scaleState.mode}</output>
    <output aria-label="Server load count">{serverLoadCount}</output>
{/snippet}

<WorkspaceShell
    mode="device"
    presentation={{ navigation: empty, content }}
    imageActions={empty}
    isDesktop={true}
    onmodechange={() => undefined}
    onsettings={() => (settingsTab = 'general')}
/>

{#if settingsTab}
    <SettingsDialog
        isDesktop={true}
        initialTab={settingsTab}
        {preferences}
        {interfaceScaling}
        {loadServerSettings}
        {saveRemoteConnection}
        {switchToLocalConnection}
        onclose={() => (settingsTab = null)}
    />
{/if}
