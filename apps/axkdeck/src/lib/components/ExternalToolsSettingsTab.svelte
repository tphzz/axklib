<script lang="ts">
    import { onDestroy, onMount, tick, untrack } from 'svelte';
    import {
        convertWithMossWebsiteUrl,
        describeConvertWithMossCapabilities,
        describeConvertWithMossFooterStatus,
        describeConvertWithMossLockNotice,
        describeConvertWithMossPathFields,
        describeConvertWithMossStatusBadge,
        describeConvertWithMossWarningNotice,
        type ConvertWithMossMode,
        type ConvertWithMossSettings,
    } from '../convertWithMoss';
    import {
        commitLocalConvertWithMossSettings,
        openConvertWithMossWebsite,
        selectLocalConvertWithMossExecutable,
        selectLocalConvertWithMossStagingDirectory,
    } from '../nativeConvertWithMoss';
    import type { ImageTransport } from '../transport';
    import { userFacingMessage } from '../userFacingMessage';
    import Icon from './Icon.svelte';

    interface Props {
        transport: ImageTransport;
        isDesktop: boolean;
        initialSettings?: ConvertWithMossSettings | null;
        busy?: boolean;
        onupdated?: (settings: ConvertWithMossSettings) => void;
        oncancel: () => void;
    }

    const modeOptions: readonly { mode: ConvertWithMossMode; label: string }[] = [
        { mode: 'AUTO', label: 'Auto-detect' },
        { mode: 'CUSTOM', label: 'Custom path' },
        { mode: 'DISABLED', label: 'Disabled' },
    ];

    let {
        transport,
        isDesktop,
        initialSettings = null,
        busy = $bindable(false),
        onupdated,
        oncancel,
    }: Props = $props();

    const startingSettings = untrack(() => initialSettings);
    let settings = $state<ConvertWithMossSettings | null>(startingSettings);
    let loading = $state(false);
    let refreshing = $state(false);
    let loadError = $state('');
    let submitError = $state('');
    let mode = $state<ConvertWithMossMode>(startingSettings?.mode ?? 'AUTO');
    let executablePath = $state(startingSettings?.configuredExecutablePath ?? '');
    let executableCandidateId = $state<string | null>(null);
    let stagingDirectory = $state(startingSettings?.configuredStagingDirectory ?? '');
    let stagingCandidateId = $state<string | null>(null);
    let dirty = $state(false);
    let panelEl = $state<HTMLDivElement | undefined>();
    let alive = true;

    const useNativeLocalBridge = $derived(isDesktop && transport.connectionMode === 'local');
    const editable = $derived(Boolean(settings?.configurationEditable));
    const modeEditable = $derived(editable && !settings?.cliOverrideActive);
    const stagingEditable = $derived(editable && !settings?.stagingOverriddenByCli);
    const busyAny = $derived(busy || loading || refreshing);

    const statusBadge = $derived(describeConvertWithMossStatusBadge(settings, loading, refreshing));
    const capabilitySummary = $derived(describeConvertWithMossCapabilities(settings, editable));
    const footerStatus = $derived(
        describeConvertWithMossFooterStatus({
            submitError,
            loadError,
            loading,
            refreshing,
            busy,
            settings,
            editable,
            modeEditable,
            stagingEditable,
            dirty,
        }),
    );

    const lockNotice = $derived(describeConvertWithMossLockNotice(settings, editable));
    const warningNotice = $derived(
        describeConvertWithMossWarningNotice(settings, editable, Boolean(submitError || loadError)),
    );
    const canSave = $derived(
        editable &&
            (modeEditable || stagingEditable) &&
            !busyAny &&
            Boolean(settings) &&
            (mode !== 'CUSTOM' || executablePath.trim().length > 0 || Boolean(executableCandidateId)),
    );
    const pathFields = $derived(describeConvertWithMossPathFields(settings, mode, editable));

    function syncFromSettings(next: ConvertWithMossSettings): void {
        settings = next;
        mode = next.mode;
        executablePath = next.configuredExecutablePath ?? '';
        executableCandidateId = null;
        stagingDirectory = next.configuredStagingDirectory ?? '';
        stagingCandidateId = null;
        dirty = false;
        onupdated?.(next);
    }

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

    async function load(): Promise<void> {
        if (loading) return;
        loading = true;
        loadError = '';
        try {
            const loaded = await transport.convertWithMossSettings();
            if (!alive) return;
            syncFromSettings(loaded);
        } catch (reason) {
            if (!alive) return;
            loadError = userFacingMessage(reason);
        } finally {
            if (alive) loading = false;
        }
    }

    async function detectAgain(): Promise<void> {
        if (busyAny) return;
        refreshing = true;
        loadError = '';
        submitError = '';
        try {
            const refreshed = await transport.refreshConvertWithMossSettings();
            if (!alive) return;
            settings = refreshed;
            if (!dirty) syncFromSettings(refreshed);
            else onupdated?.(refreshed);
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        } finally {
            if (alive) refreshing = false;
        }
        if (alive) await restoreFocus('.cwm-detect-button');
    }

    async function browseExecutable(): Promise<void> {
        if (busyAny || !modeEditable || !useNativeLocalBridge) return;
        submitError = '';
        try {
            const candidate = await selectLocalConvertWithMossExecutable(
                executablePath.trim() || settings?.resolvedExecutablePath || null,
            );
            if (!alive || !candidate) return;
            mode = 'CUSTOM';
            executablePath = candidate.displayPath;
            executableCandidateId = candidate.candidateId;
            dirty = true;
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        }
    }

    async function browseStaging(): Promise<void> {
        if (busyAny || !stagingEditable || !useNativeLocalBridge) return;
        submitError = '';
        try {
            const candidate = await selectLocalConvertWithMossStagingDirectory(
                stagingDirectory.trim() || settings?.effectiveStagingDirectory || null,
            );
            if (!alive || !candidate) return;
            stagingDirectory = candidate.displayPath;
            stagingCandidateId = candidate.candidateId;
            dirty = true;
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        }
    }

    function resetStaging(): void {
        if (busyAny || !stagingEditable) return;
        stagingDirectory = '';
        stagingCandidateId = null;
        dirty = true;
        submitError = '';
    }

    async function submit(event: SubmitEvent): Promise<void> {
        event.preventDefault();
        if (!canSave || !settings) return;
        busy = true;
        submitError = '';
        try {
            const trimmedExec = executablePath.trim();
            const trimmedStaging = stagingDirectory.trim();
            let updated: ConvertWithMossSettings;
            if (useNativeLocalBridge) {
                updated = await commitLocalConvertWithMossSettings({
                    mode,
                    revision: settings.revision,
                    executableCandidateId: mode === 'CUSTOM' ? executableCandidateId : null,
                    executablePath: mode === 'CUSTOM' && !executableCandidateId ? trimmedExec || null : null,
                    clearExecutable: mode !== 'CUSTOM',
                    stagingCandidateId,
                    stagingDirectory: !stagingCandidateId ? trimmedStaging || null : null,
                    clearStaging: !stagingCandidateId && trimmedStaging.length === 0,
                });
            } else {
                updated = await transport.updateConvertWithMossSettings({
                    mode,
                    revision: settings.revision,
                    executablePath: mode === 'CUSTOM' ? trimmedExec || null : null,
                    stagingDirectory: trimmedStaging || null,
                });
            }
            if (!alive) return;
            syncFromSettings(updated);
        } catch (reason) {
            if (!alive) return;
            submitError = userFacingMessage(reason);
        } finally {
            if (alive) busy = false;
        }
        if (alive) await restoreFocus('button[type="submit"]');
    }

    async function openWebsite(event: MouseEvent): Promise<void> {
        if (!isDesktop) return;
        event.preventDefault();
        submitError = '';
        try {
            await openConvertWithMossWebsite();
        } catch (reason) {
            if (alive) submitError = userFacingMessage(reason);
        }
    }

    onMount(() => {
        if (!settings) void load();
    });

    onDestroy(() => {
        alive = false;
    });
</script>

<div
    class="settings-tabpanel"
    id="settings-panel-external-tools"
    role="tabpanel"
    aria-labelledby="settings-tab-external-tools"
    bind:this={panelEl}
>
    <form class="settings-form" onsubmit={submit}>
        <div class="cwm-settings-content">
            <div class="cwm-header-row">
                <h3>ConvertWithMoss</h3>
                <div class="cwm-status-actions">
                    <span
                        class="cwm-status-pill"
                        class:tone-warning={statusBadge.tone === 'warning'}
                        class:tone-danger={statusBadge.tone === 'danger'}
                    >
                        {#if statusBadge.tone !== 'muted'}
                            <span class={`cwm-status-dot tone-${statusBadge.tone}`} aria-hidden="true"></span>
                        {/if}
                        {statusBadge.label}
                    </span>
                    <button
                        class="secondary-button cwm-detect-button"
                        type="button"
                        data-dialog-initial-focus={!modeEditable ? '' : undefined}
                        disabled={busyAny || transport.connectionMode === 'unavailable'}
                        onclick={() => void detectAgain()}
                    >
                        Detect again
                    </button>
                </div>
            </div>

            <div class="cwm-subtitle-row">
                <p class="settings-hint">{capabilitySummary}</p>
                <a
                    class="cwm-website-link"
                    href={convertWithMossWebsiteUrl}
                    target="_blank"
                    rel="noopener noreferrer"
                    onclick={openWebsite}
                    title="Open ConvertWithMoss website in browser"
                >
                    Website
                    <Icon name="window-detach" size={12} />
                </a>
            </div>

            {#if lockNotice}
                <div class="cwm-notice cwm-notice-lock" role="note">
                    <Icon name="lock" size={14} />
                    <span>{lockNotice}</span>
                </div>
            {/if}

            {#if warningNotice}
                <div class="cwm-notice cwm-notice-warning" role="status">
                    <Icon name="triangle-alert" size={14} />
                    <span>{warningNotice}</span>
                </div>
            {/if}

            {#if loadError || submitError || settings?.configurationIssue}
                <div class="cwm-notice cwm-notice-error" role="alert">
                    <Icon name="triangle-alert" size={14} />
                    <span>{submitError || loadError || settings?.configurationIssue}</span>
                    {#if loadError && !busyAny}
                        <button class="secondary-button cwm-retry" type="button" onclick={() => void load()}
                            >Retry</button
                        >
                    {/if}
                </div>
            {/if}

            <div class="cwm-mode-row">
                <span>Detection mode</span>
                <div class="dialog-segmented-control" role="group" aria-label="ConvertWithMoss detection mode">
                    {#each modeOptions as option (option.mode)}
                        <button
                            type="button"
                            aria-pressed={mode === option.mode}
                            data-dialog-initial-focus={mode === option.mode ? '' : undefined}
                            disabled={busyAny || !modeEditable}
                            onclick={() => {
                                mode = option.mode;
                                dirty = true;
                                submitError = '';
                            }}>{option.label}</button
                        >
                    {/each}
                </div>
            </div>

            {#if mode === 'CUSTOM' && editable}
                <label class="settings-field">
                    <span>Custom executable path</span>
                    <div class="cwm-path-row">
                        <input
                            class="dialog-field-control settings-mono-input"
                            aria-label="Custom executable path"
                            type="text"
                            value={executablePath}
                            title={executablePath || 'Path to ConvertWithMoss executable'}
                            placeholder="Path to ConvertWithMoss executable"
                            autocomplete="off"
                            disabled={busyAny || !modeEditable}
                            oninput={(event) => {
                                executablePath = (event.currentTarget as HTMLInputElement).value;
                                executableCandidateId = null;
                                dirty = true;
                                submitError = '';
                            }}
                        />
                        {#if useNativeLocalBridge}
                            <button
                                class="secondary-button"
                                type="button"
                                disabled={busyAny || !modeEditable}
                                onclick={() => void browseExecutable()}>Browse…</button
                            >
                        {/if}
                    </div>
                </label>
            {:else}
                <label class="settings-field">
                    <span>{pathFields.executableLabel}</span>
                    <input
                        class="dialog-field-control settings-mono-input"
                        type="text"
                        value={pathFields.resolvedExecutableDisplay}
                        title={pathFields.resolvedExecutableDisplay}
                        readonly
                        disabled={!editable || mode === 'DISABLED'}
                    />
                </label>
            {/if}

            <hr class="settings-divider" />

            <label class="settings-field">
                <span>Staging folder</span>
                <div class="cwm-path-row">
                    <input
                        class="dialog-field-control settings-mono-input"
                        aria-label="Staging folder"
                        type="text"
                        value={editable ? stagingDirectory : ''}
                        title={editable
                            ? stagingDirectory || pathFields.stagingPlaceholder
                            : pathFields.stagingPlaceholder}
                        placeholder={pathFields.stagingPlaceholder}
                        autocomplete="off"
                        disabled={busyAny || !stagingEditable}
                        oninput={(event) => {
                            stagingDirectory = (event.currentTarget as HTMLInputElement).value;
                            stagingCandidateId = null;
                            dirty = true;
                            submitError = '';
                        }}
                    />
                    {#if useNativeLocalBridge && stagingEditable}
                        <button
                            class="secondary-button"
                            type="button"
                            disabled={busyAny}
                            onclick={() => void browseStaging()}>Browse…</button
                        >
                    {/if}
                    {#if stagingEditable && (stagingDirectory.trim().length > 0 || stagingCandidateId)}
                        <button class="secondary-button" type="button" disabled={busyAny} onclick={resetStaging}
                            >Reset</button
                        >
                    {/if}
                </div>
            </label>
            <p class="settings-hint">Temporary conversion files are removed automatically after each run.</p>
        </div>

        <footer class="dialog-footer">
            <span
                class="dialog-footer-status"
                class:dialog-error={Boolean(submitError || loadError)}
                role="status"
                title={footerStatus}>{footerStatus}</span
            >
            <div class="dialog-footer-actions">
                {#if settings && !editable}
                    <button class="secondary-button" type="button" disabled={busy} onclick={oncancel}>Close</button>
                {:else}
                    <button class="secondary-button" type="button" disabled={busy} onclick={oncancel}>Cancel</button>
                    <button class="primary-button" type="submit" disabled={!canSave}>Save</button>
                {/if}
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
    .cwm-settings-content {
        display: grid;
        align-content: start;
        gap: 10px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .cwm-header-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px;
    }
    h3 {
        margin: 0;
        color: var(--color-text-strong);
        font-size: var(--dialog-section-font-size);
        font-weight: 600;
    }
    .cwm-status-actions {
        display: flex;
        align-items: center;
        gap: 8px;
    }
    .cwm-status-pill {
        display: inline-flex;
        align-items: center;
        gap: 6px;
        padding: 3px 8px;
        border: 1px solid var(--color-border);
        border-radius: 10px;
        background: var(--color-panel-raised);
        color: var(--color-text-strong);
        font-size: var(--dialog-label-font-size);
        font-weight: 500;
    }
    .cwm-status-pill.tone-warning {
        border-color: color-mix(in srgb, var(--color-warning) 50%, transparent);
    }
    .cwm-status-pill.tone-danger {
        border-color: color-mix(in srgb, var(--color-danger-border) 65%, transparent);
    }
    .cwm-status-dot {
        width: 6px;
        height: 6px;
        border-radius: 50%;
    }
    .cwm-status-dot.tone-success {
        background: var(--color-success);
    }
    .cwm-status-dot.tone-warning {
        background: var(--color-warning);
    }
    .cwm-status-dot.tone-danger {
        background: var(--color-danger);
    }
    .cwm-mode-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px 12px;
        font-size: var(--dialog-label-font-size);
        color: var(--color-text-muted);
    }
    .settings-field {
        display: grid;
        gap: 4px;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .cwm-path-row {
        display: flex;
        align-items: center;
        gap: 8px;
    }
    .cwm-path-row input {
        flex: 1 1 auto;
        min-width: 0;
    }
    .cwm-path-row button {
        flex: none;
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
    .cwm-notice {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .cwm-notice :global(svg) {
        flex: none;
        margin-top: 1px;
    }
    .cwm-notice > span {
        min-width: 0;
        overflow-wrap: anywhere;
    }
    .cwm-notice-lock {
        color: var(--color-text);
        border: 1px solid var(--color-border);
        background: var(--color-panel-raised);
    }
    .cwm-notice-warning {
        color: var(--color-text);
        border: 1px solid color-mix(in srgb, var(--color-warning) 55%, transparent);
        background: var(--color-panel-raised);
    }
    .cwm-notice-warning :global(svg) {
        color: var(--color-warning);
    }
    .cwm-notice-error {
        align-items: center;
        color: var(--color-danger);
        border: 1px solid color-mix(in srgb, var(--color-danger-border) 65%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 25%, transparent);
    }
    .cwm-retry {
        margin-left: auto;
        flex: none;
        height: 24px;
        min-height: 24px;
        padding: 0 9px;
    }
    .settings-hint {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
    }
    .cwm-subtitle-row {
        display: flex;
        flex-wrap: wrap;
        align-items: baseline;
        justify-content: space-between;
        gap: 4px 12px;
    }
    .cwm-subtitle-row .settings-hint {
        min-width: 0;
        flex: 1 1 auto;
    }
    .cwm-website-link {
        display: inline-flex;
        align-items: center;
        gap: 4px;
        flex: none;
        color: var(--color-accent);
        font-size: var(--dialog-label-font-size);
        line-height: 1.4;
        text-decoration: none;
        border-radius: 3px;
    }
    .cwm-website-link:hover {
        text-decoration: underline;
    }
    .cwm-website-link:focus-visible {
        outline: 2px solid var(--state-focus);
        outline-offset: 2px;
    }
    .settings-divider {
        margin: 0;
        border: 0;
        border-top: 1px solid var(--color-border);
    }
    .dialog-error {
        color: var(--color-danger);
    }
    @media (forced-colors: active) {
        .cwm-status-dot,
        .cwm-status-dot.tone-success,
        .cwm-status-dot.tone-warning,
        .cwm-status-dot.tone-danger {
            forced-color-adjust: none;
            background: CanvasText;
            border: 1px solid CanvasText;
        }
        .cwm-notice :global(svg) {
            color: CanvasText;
        }
        .cwm-notice-warning,
        .cwm-notice-error,
        .cwm-notice-lock {
            border: 2px solid Highlight;
        }
        .cwm-website-link,
        .cwm-website-link :global(svg) {
            color: LinkText;
        }
    }
</style>
