<script lang="ts">
    import { onDestroy, tick } from 'svelte';
    import type { RemoteServerSettingsInput, RemoteServerSettingsView } from '../serverSettings';
    import { userFacingMessage } from '../userFacingMessage';
    import Icon from './Icon.svelte';

    interface Props {
        settings: RemoteServerSettingsView | null;
        loading: boolean;
        loadError: string;
        baseUrl: string;
        bearerToken: string;
        busy: boolean;
        onsave: (input: RemoteServerSettingsInput) => Promise<void>;
        onuselocal: () => Promise<void>;
        onretry: () => void;
        oncancel: () => void;
    }

    let {
        settings,
        loading,
        loadError,
        baseUrl = $bindable(''),
        bearerToken = $bindable(''),
        busy = $bindable(false),
        onsave,
        onuselocal,
        onretry,
        oncancel,
    }: Props = $props();

    let submitError = $state('');
    let busyAction = $state<'connect' | 'local' | null>(null);
    let panelEl = $state<HTMLDivElement | undefined>();
    let alive = true;
    onDestroy(() => {
        alive = false;
    });
    const errorMessage = $derived(
        submitError ||
            loadError ||
            (settings?.secureStorageError ? userFacingMessage(settings.secureStorageError) : ''),
    );
    const localActionLabel = $derived(settings?.mode === 'remote' ? 'Use local server' : 'Restart local server');
    const busyStatus = $derived(
        busyAction === 'connect'
            ? 'Connecting to remote server… Tab switching, Close, and Escape are locked.'
            : busyAction === 'local'
              ? settings?.mode === 'remote'
                  ? 'Switching to local server… Tab switching, Close, and Escape are locked.'
                  : 'Restarting local server… Tab switching, Close, and Escape are locked.'
              : '',
    );

    async function restoreFocus(selector: string): Promise<void> {
        await tick();
        const dialog = panelEl?.closest<HTMLElement>('[role="dialog"]');
        if (!alive || !dialog || dialog.contains(document.activeElement)) return;
        const target = panelEl?.querySelector<HTMLElement>(selector);
        if (target && !target.matches(':disabled')) {
            target.focus({ preventScroll: true });
            return;
        }
        dialog.focus({ preventScroll: true });
    }

    async function submit(event: SubmitEvent): Promise<void> {
        event.preventDefault();
        if (busy || loading || !baseUrl || !bearerToken) return;
        busy = true;
        busyAction = 'connect';
        submitError = '';
        try {
            await onsave({ baseUrl, bearerToken });
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        } finally {
            if (alive) {
                busy = false;
                busyAction = null;
            }
        }
        if (alive) await restoreFocus('button[type="submit"]');
    }

    async function switchToLocal(): Promise<void> {
        if (busy || loading) return;
        busy = true;
        busyAction = 'local';
        submitError = '';
        try {
            await onuselocal();
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        } finally {
            if (alive) {
                busy = false;
                busyAction = null;
            }
        }
        if (alive) await restoreFocus('.settings-local-action');
    }
</script>

<div
    class="settings-tabpanel"
    id="settings-panel-server"
    role="tabpanel"
    aria-labelledby="settings-tab-server"
    bind:this={panelEl}
>
    <form class="settings-form" onsubmit={submit}>
        <div class="settings-server-content">
            <div class="settings-mode-row">
                <span>Connection mode</span>
                {#if loading}
                    <span class="settings-mode-pill">Loading…</span>
                {:else if settings?.mode === 'remote'}
                    <span class="settings-mode-pill remote">Remote server</span>
                {:else if settings?.mode === 'local'}
                    <span class="settings-mode-pill">
                        <span class="settings-mode-dot" aria-hidden="true"></span>Local server
                    </span>
                {:else}
                    <span class="settings-mode-pill unavailable">Unavailable</span>
                {/if}
            </div>

            <label class="settings-field">
                <span>Server URL</span>
                <input
                    class="dialog-field-control settings-mono-input"
                    aria-label="Server URL"
                    data-dialog-initial-focus="select"
                    type="url"
                    bind:value={baseUrl}
                    placeholder="https://sampler.example.net"
                    autocomplete="off"
                    disabled={busy || loading}
                    required
                />
            </label>

            <label class="settings-field">
                <span>Access token</span>
                <input
                    class="dialog-field-control settings-mono-input"
                    aria-label="Access token"
                    type="password"
                    bind:value={bearerToken}
                    placeholder={settings?.tokenConfigured
                        ? 'Stored in system credential manager'
                        : 'Enter bearer token (min 32 characters)'}
                    autocomplete="new-password"
                    minlength="32"
                    disabled={busy || loading}
                    required
                />
            </label>

            <div class="settings-security">
                <Icon name="lock" size={14} />
                <span>Access token is stored in the system credential manager.</span>
            </div>

            {#if errorMessage}
                <div class="settings-error-banner" role="alert">
                    <Icon name="triangle-alert" size={14} />
                    <span>{errorMessage}</span>
                    {#if !submitError && loadError && !busy}
                        <button class="secondary-button settings-retry" type="button" onclick={onretry}>Retry</button>
                    {/if}
                </div>
            {/if}

            {#if busyStatus}
                <p class="settings-busy-note" role="status">{busyStatus}</p>
            {/if}
        </div>

        <footer class="dialog-footer settings-server-footer">
            <button
                class="secondary-button settings-local-action"
                type="button"
                disabled={busy || loading}
                onclick={() => void switchToLocal()}
            >
                {localActionLabel}
            </button>
            <div class="dialog-footer-actions">
                <button class="secondary-button" type="button" disabled={busy} onclick={oncancel}>Cancel</button>
                <button class="primary-button" type="submit" disabled={busy || loading || !baseUrl || !bearerToken}>
                    Connect
                </button>
            </div>
        </footer>
    </form>
</div>

<style>
    .settings-tabpanel,
    .settings-form {
        display: flex;
        flex-direction: column;
        flex: 1 1 auto;
        min-height: 0;
    }
    .settings-server-content {
        display: grid;
        align-content: start;
        gap: 10px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .settings-mode-row {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
        font-size: var(--dialog-label-font-size);
        color: var(--color-text-muted);
    }
    .settings-mode-pill {
        display: inline-flex;
        align-items: center;
        gap: 5px;
        padding: 2px 8px;
        border: 1px solid var(--color-border);
        border-radius: 10px;
        background: var(--color-panel-raised);
        color: var(--color-text-strong);
        font-size: var(--dialog-label-font-size);
        font-weight: 500;
    }
    .settings-mode-pill.remote {
        border-color: var(--color-primary-border);
        background: var(--color-selection);
    }
    .settings-mode-pill.unavailable {
        color: var(--color-text-muted);
    }
    .settings-mode-dot {
        width: 6px;
        height: 6px;
        border-radius: 50%;
        background: var(--color-success);
    }
    .settings-field {
        display: grid;
        gap: 4px;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .settings-mono-input {
        width: 100%;
        height: 30px;
        padding: 0 10px;
        color: var(--color-text-strong);
        border: 1px solid var(--color-control-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        font-family: var(--font-mono);
        font-size: var(--dialog-control-font-size);
    }
    .settings-mono-input::placeholder {
        color: var(--color-text-muted);
    }
    .settings-mono-input:focus-visible {
        border-color: var(--state-focus);
        outline: 2px solid var(--state-focus);
        outline-offset: 1px;
    }
    .settings-mono-input:disabled {
        opacity: 0.45;
    }
    .settings-security {
        display: flex;
        align-items: center;
        gap: 6px;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .settings-security :global(svg),
    .settings-error-banner :global(svg) {
        flex: none;
    }
    .settings-error-banner {
        display: flex;
        align-items: center;
        gap: 8px;
        padding: 8px 10px;
        color: var(--color-danger);
        border: 1px solid color-mix(in srgb, var(--color-danger-border) 65%, transparent);
        border-radius: 5px;
        background: color-mix(in srgb, var(--color-danger-surface) 25%, transparent);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .settings-error-banner > span {
        flex: 1;
        min-width: 0;
    }
    .settings-retry {
        height: 24px;
        padding: 0 8px;
        font-size: var(--dialog-label-font-size);
        flex: none;
    }
    .settings-busy-note {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .settings-server-footer {
        justify-content: space-between;
        gap: 8px;
    }
    @media (forced-colors: active) {
        .settings-mode-dot {
            background: CanvasText;
            forced-color-adjust: none;
        }
    }
</style>
