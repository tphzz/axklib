<script lang="ts">
    import { onDestroy, onMount, tick, untrack } from 'svelte';
    import { generationSampleFormat, type ASeriesPreferences } from '../aSeriesPreferences.svelte';
    import type { InterfaceScaleController, InterfaceScaleMode, InterfaceScaleState } from '../interfaceScale';
    import { modal } from '../modal';
    import type { RemoteServerSettingsInput, RemoteServerSettingsView } from '../serverSettings';
    import type { ImageTransport } from '../transport';
    import { userFacingMessage } from '../userFacingMessage';
    import { useConvertWithMoss, type ConvertWithMossState } from '../../features/convert-with-moss/state.svelte';
    import ExternalToolsSettingsTab from './ExternalToolsSettingsTab.svelte';
    import Icon from './Icon.svelte';
    import SampleFormatControl from './SampleFormatControl.svelte';
    import ServerSettingsTab from './ServerSettingsTab.svelte';
    import TabBar from './TabBar.svelte';
    import TabStrip from './TabStrip.svelte';

    export type SettingsTab = 'general' | 'external-tools' | 'server';

    interface Props {
        isDesktop?: boolean;
        initialTab?: SettingsTab;
        preferences: ASeriesPreferences;
        interfaceScaling?: InterfaceScaleController | null;
        transport?: ImageTransport | null;
        convertWithMoss?: ConvertWithMossState | null;
        loadServerSettings?: () => Promise<RemoteServerSettingsView>;
        saveRemoteConnection?: (input: RemoteServerSettingsInput) => Promise<void>;
        switchToLocalConnection?: () => Promise<void>;
        onclose: () => void;
    }

    const scaleOptions: readonly { mode: InterfaceScaleMode; label: string }[] = [
        { mode: 'auto', label: 'Auto' },
        { mode: '1', label: '100%' },
        { mode: '1.15', label: '115%' },
        { mode: '1.25', label: '125%' },
        { mode: '1.5', label: '150%' },
    ];

    let {
        isDesktop = false,
        initialTab = 'general',
        preferences,
        interfaceScaling = null,
        transport = null,
        convertWithMoss = null,
        loadServerSettings,
        saveRemoteConnection,
        switchToLocalConnection,
        onclose,
    }: Props = $props();

    const cwmContext = useConvertWithMoss();
    const effectiveTransport = $derived(transport ?? cwmContext?.transport ?? null);
    const effectiveCwmState = $derived(convertWithMoss ?? cwmContext?.state ?? null);
    const showExternalToolsTab = $derived(
        Boolean(effectiveTransport && effectiveTransport.connectionMode !== 'unavailable'),
    );
    const showServerTab = $derived(isDesktop && Boolean(loadServerSettings));
    const settingsTabs = $derived.by(() => {
        const tabs: { id: SettingsTab; label: string; buttonId: string; panelId: string }[] = [
            {
                id: 'general',
                label: 'General',
                buttonId: 'settings-tab-general',
                panelId: 'settings-panel-general',
            },
        ];
        if (showExternalToolsTab) {
            tabs.push({
                id: 'external-tools',
                label: 'External tools',
                buttonId: 'settings-tab-external-tools',
                panelId: 'settings-panel-external-tools',
            });
        }
        if (showServerTab) {
            tabs.push({
                id: 'server',
                label: 'Server',
                buttonId: 'settings-tab-server',
                panelId: 'settings-panel-server',
            });
        }
        return tabs;
    });
    const showTabs = $derived(settingsTabs.length > 1);
    let activeTab = $state<SettingsTab>(
        untrack(() => {
            if (initialTab === 'server' && isDesktop && loadServerSettings) return 'server';
            const resolvedTransport = transport ?? cwmContext?.transport;
            if (
                initialTab === 'external-tools' &&
                resolvedTransport &&
                resolvedTransport.connectionMode !== 'unavailable'
            )
                return 'external-tools';
            return 'general';
        }),
    );

    // General tab state
    const preferencesReady = $derived(preferences.loaded);
    let format = $state(untrack(() => generationSampleFormat(preferences.generation)));
    let formatTouched = false;
    let scaleState = $state<InterfaceScaleState | null>(untrack(() => interfaceScaling?.state() ?? null));
    let scaleDraft = $state<InterfaceScaleMode>(untrack(() => interfaceScaling?.state().mode ?? 'auto'));
    let scaleTouched = false;
    let generalBusy = $state(false);
    let generalError = $state('');

    // Server tab state (retained across General <-> Server tab switches while modal stays open)
    let serverSettings = $state<RemoteServerSettingsView | null>(null);
    let serverLoading = $state(false);
    let serverLoaded = $state(false);
    let serverLoadAttempted = $state(false);
    let serverLoadError = $state('');
    let serverBaseUrl = $state('');
    let serverBearerToken = $state('');
    let serverUrlInitialized = false;
    let serverBusy = $state(false);
    let externalToolsBusy = $state(false);
    let dialogEl = $state<HTMLDivElement | undefined>();
    let alive = true;
    let unsubscribeScale: (() => void) | undefined;

    const busy = $derived(generalBusy || (showServerTab && serverBusy) || (showExternalToolsTab && externalToolsBusy));
    const effectivePercent = $derived(Math.round((scaleState?.appliedZoom ?? 1) * 100));
    const scaleHint = $derived(
        scaleState?.mode === 'auto'
            ? `Active display: Auto (${effectivePercent}%). Applies on Save; Cancel discards changes.`
            : `Active display: ${effectivePercent}%. Applies on Save; Cancel discards changes.`,
    );
    const generalFooterStatus = $derived(
        generalError ||
            preferences.loadError ||
            (!preferencesReady
                ? 'Loading settings…'
                : generalBusy
                  ? 'Saving settings...'
                  : isDesktop
                    ? 'Saved to local desktop settings'
                    : ''),
    );
    const showAppearance = $derived(isDesktop && Boolean(interfaceScaling && scaleState));

    onMount(() => {
        if (!preferences.loaded) {
            void preferences.ready.then(() => {
                if (!alive) return;
                if (!formatTouched) format = generationSampleFormat(preferences.generation);
            });
        }
        unsubscribeScale = interfaceScaling?.subscribe((value) => {
            scaleState = value;
            if (!scaleTouched) scaleDraft = value.mode;
        });
    });

    onDestroy(() => {
        alive = false;
        unsubscribeScale?.();
    });

    $effect(() => {
        if (showServerTab && activeTab === 'server' && !serverLoaded && !serverLoading && !serverLoadAttempted) {
            void loadServer();
        }
    });

    async function ensureDialogFocus(preferred?: () => HTMLElement | null): Promise<void> {
        await tick();
        if (!alive || !dialogEl || dialogEl.contains(document.activeElement)) return;
        const target = preferred?.();
        if (target && !target.matches(':disabled')) {
            target.focus({ preventScroll: true });
            return;
        }
        dialogEl.focus({ preventScroll: true });
    }

    async function loadServer(): Promise<void> {
        if (!loadServerSettings || serverLoading) return;
        serverLoadAttempted = true;
        serverLoading = true;
        serverLoadError = '';
        try {
            const loaded = await loadServerSettings();
            if (!alive) return;
            serverSettings = loaded;
            serverLoaded = true;
            if (!serverUrlInitialized) {
                serverBaseUrl = loaded.baseUrl ?? '';
                serverUrlInitialized = true;
            }
        } catch (reason) {
            if (!alive) return;
            serverLoadError = userFacingMessage(reason);
        } finally {
            if (alive) serverLoading = false;
        }
        await ensureDialogFocus(
            () => dialogEl?.querySelector<HTMLElement>('.settings-retry, input[aria-label="Server URL"]') ?? null,
        );
    }

    function close(): void {
        if (!busy) onclose();
    }

    async function saveGeneral(event: SubmitEvent): Promise<void> {
        event.preventDefault();
        if (busy || !preferencesReady || preferences.loadError) return;
        generalBusy = true;
        generalError = '';
        let failed = false;
        try {
            const targetGeneration = format === 'A3000_188' ? 'A3000' : 'A4000_A5000';
            const generationChanged = targetGeneration !== preferences.generation;
            const scaleChanged = Boolean(showAppearance && interfaceScaling && scaleDraft !== scaleState?.mode);
            if (generationChanged || !scaleChanged) {
                await preferences.save(targetGeneration);
            }
            if (!alive) return;
            if (scaleChanged && interfaceScaling) {
                await interfaceScaling.setMode(scaleDraft);
            }
            if (!alive) return;
            onclose();
        } catch (failure) {
            if (!alive) return;
            failed = true;
            generalError = userFacingMessage(failure);
        } finally {
            if (alive) generalBusy = false;
        }
        if (failed) {
            await ensureDialogFocus(() => dialogEl?.querySelector<HTMLElement>('button[type="submit"]') ?? null);
        }
    }
</script>

<div class="dialog-backdrop dialog-backdrop-raised" class:settings-backdrop-tabbed={showTabs} role="presentation">
    <div
        class="dialog-shell settings-dialog"
        class:tabbed={showTabs}
        role="dialog"
        aria-modal="true"
        aria-labelledby="settings-dialog-title"
        bind:this={dialogEl}
        use:modal={{ onescape: close }}
    >
        <header class="dialog-header">
            <h2 id="settings-dialog-title">Settings</h2>
            <button class="icon-button" type="button" aria-label="Close" disabled={busy} onclick={close}
                ><Icon name="close" size={15} /></button
            >
        </header>

        {#if showTabs}
            <TabBar context="dialog">
                <TabStrip
                    tabs={settingsTabs}
                    active={activeTab}
                    label="Settings sections"
                    appearance="content"
                    semantics="tablist"
                    disabled={busy}
                    onselect={(id) => {
                        if (!busy) activeTab = id;
                    }}
                />
            </TabBar>
        {/if}

        {#if activeTab === 'server' && showServerTab}
            <ServerSettingsTab
                settings={serverSettings}
                loading={serverLoading}
                loadError={serverLoadError}
                bind:baseUrl={serverBaseUrl}
                bind:bearerToken={serverBearerToken}
                bind:busy={serverBusy}
                onsave={saveRemoteConnection ?? (async () => undefined)}
                onuselocal={switchToLocalConnection ?? (async () => undefined)}
                onretry={() => void loadServer()}
                oncancel={close}
            />
        {:else if activeTab === 'external-tools' && showExternalToolsTab && effectiveTransport}
            <ExternalToolsSettingsTab
                transport={effectiveTransport}
                {isDesktop}
                initialSettings={effectiveCwmState?.settings ?? null}
                bind:busy={externalToolsBusy}
                onupdated={(next) => effectiveCwmState?.applySettings(next)}
                onsaved={() => onclose()}
                oncancel={close}
            />
        {:else}
            <div
                class="settings-tabpanel"
                id={showTabs ? 'settings-panel-general' : undefined}
                role={showTabs ? 'tabpanel' : undefined}
                aria-labelledby={showTabs ? 'settings-tab-general' : undefined}
            >
                <form class="settings-form" onsubmit={saveGeneral}>
                    <div class="settings-general-content">
                        {#if showAppearance}
                            <section class="settings-section" aria-labelledby="settings-appearance-heading">
                                <h3 id="settings-appearance-heading">Appearance</h3>
                                <div class="preference-row">
                                    <span>Interface scale</span>
                                    <div class="dialog-segmented-control" role="group" aria-label="Interface scale">
                                        {#each scaleOptions as option (option.mode)}
                                            <button
                                                type="button"
                                                aria-pressed={scaleDraft === option.mode}
                                                data-dialog-initial-focus={scaleDraft === option.mode ? '' : undefined}
                                                disabled={busy || !preferencesReady || Boolean(preferences.loadError)}
                                                onclick={() => {
                                                    scaleTouched = true;
                                                    scaleDraft = option.mode;
                                                }}>{option.label}</button
                                            >
                                        {/each}
                                    </div>
                                </div>
                                <p class="settings-hint">{scaleHint}</p>
                            </section>
                            <hr class="settings-divider" />
                        {/if}

                        <section class="settings-section" aria-labelledby="a-series-preferences-heading">
                            <h3 id="a-series-preferences-heading">A-Series</h3>
                            <div class="preference-row">
                                <span>Preferred A-Series generation</span>
                                <SampleFormatControl
                                    bind:value={
                                        () => format,
                                        (next) => {
                                            formatTouched = true;
                                            format = next;
                                        }
                                    }
                                    label="Preferred A-Series generation"
                                    initialFocus={!showAppearance}
                                    disabled={busy || !preferencesReady || Boolean(preferences.loadError)}
                                />
                            </div>
                        </section>
                    </div>

                    <footer class="dialog-footer">
                        <span
                            class="dialog-footer-status"
                            class:dialog-error={Boolean(generalError || preferences.loadError)}
                            role="status"
                            title={generalFooterStatus}>{generalFooterStatus}</span
                        >
                        <div class="dialog-footer-actions">
                            <button class="secondary-button" type="button" disabled={busy} onclick={close}
                                >Cancel</button
                            >
                            <button
                                class="primary-button"
                                type="submit"
                                disabled={busy || !preferencesReady || Boolean(preferences.loadError)}>Save</button
                            >
                        </div>
                    </footer>
                </form>
            </div>
        {/if}
    </div>
</div>

<style>
    .settings-backdrop-tabbed {
        container-type: size;
        place-items: start center;
        padding: 0;
    }
    .settings-dialog {
        width: min(460px, calc(100% - 32px));
        max-height: calc(100% - 32px);
    }
    .settings-dialog.tabbed {
        --settings-top: clamp(16px, calc((100cqh - 320px) / 2), 32cqh);
        margin-top: var(--settings-top);
        min-height: min(312px, calc(100cqh - var(--settings-top) - 16px));
        max-height: calc(100cqh - var(--settings-top) - 16px);
    }
    .settings-tabpanel,
    .settings-form {
        display: flex;
        flex-direction: column;
        flex: 1 1 auto;
        min-height: 0;
    }
    .settings-general-content {
        display: grid;
        align-content: start;
        gap: 12px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .settings-section {
        display: grid;
        gap: 8px;
    }
    h3 {
        margin: 0;
        color: var(--color-text-strong);
        font-size: var(--dialog-section-font-size);
        font-weight: 600;
    }
    .preference-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px 16px;
    }
    .preference-row > span {
        font-size: var(--dialog-label-font-size);
        color: var(--color-text-muted);
    }
    .settings-hint {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .settings-divider {
        margin: 0;
        border: 0;
        border-top: 1px solid var(--color-border);
    }
</style>
