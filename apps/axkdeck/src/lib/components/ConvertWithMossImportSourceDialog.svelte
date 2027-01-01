<script lang="ts">
    import type { ConvertWithMossFormatDescriptor, ConvertWithMossSampleOutput } from '../convertWithMoss';
    import { modal } from '../modal';
    import Icon from './Icon.svelte';

    interface Props {
        format: ConvertWithMossFormatDescriptor;
        targetLabel: string;
        sourceLabel: string;
        sourceIsDirectory: boolean;
        sampleOutput: ConvertWithMossSampleOutput;
        libraryName: string;
        libraryNameAutoFilled?: boolean;
        error: string;
        onchoosefiles: () => void;
        onchoosefolder: () => void;
        onsampleoutput: (value: ConvertWithMossSampleOutput) => void;
        onlibraryname: (value: string) => void;
        onconfirm: () => void;
        oncancel: () => void;
    }

    let {
        format,
        targetLabel,
        sourceLabel,
        sourceIsDirectory,
        sampleOutput,
        libraryName,
        libraryNameAutoFilled = false,
        error,
        onchoosefiles,
        onchoosefolder,
        onsampleoutput,
        onlibraryname,
        onconfirm,
        oncancel,
    }: Props = $props();

    const canSubmit = $derived(sourceLabel.trim().length > 0);
    const footerStatus = $derived(
        error ? 'Could not select source' : canSubmit ? 'Ready to convert' : 'Choose source files or a folder',
    );

    function submit(event: SubmitEvent): void {
        event.preventDefault();
        if (canSubmit) onconfirm();
    }
</script>

<div class="dialog-backdrop" role="presentation">
    <div
        class="dialog-shell cwm-source-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="cwm-import-source-title"
        use:modal={{ onescape: oncancel }}
    >
        <header class="dialog-header">
            <h2 id="cwm-import-source-title">Import {format.label} via ConvertWithMoss</h2>
            <button class="icon-button" type="button" aria-label="Close" onclick={oncancel}>
                <Icon name="close" size={15} />
            </button>
        </header>

        <form class="cwm-source-form" onsubmit={submit}>
            <div class="cwm-source-body">
                <div class="cwm-target-row">
                    <span>Target image</span>
                    <strong title={targetLabel}>{targetLabel}</strong>
                </div>

                <div class="cwm-source-picker">
                    <span class="cwm-field-label">Source files or folder</span>
                    <div class="cwm-source-buttons">
                        <button
                            class="secondary-button"
                            type="button"
                            data-dialog-initial-focus=""
                            onclick={onchoosefiles}>Choose files…</button
                        >
                        <button class="secondary-button" type="button" onclick={onchoosefolder}>Choose folder…</button>
                    </div>
                    <div class="cwm-selected-well" class:empty={!canSubmit}>
                        {#if canSubmit}
                            <Icon name={sourceIsDirectory ? 'folder' : 'file'} size={14} />
                            <span title={sourceLabel}>{sourceLabel}</span>
                        {:else}
                            <span>No source selected yet</span>
                        {/if}
                    </div>
                </div>

                <hr class="cwm-divider" />

                <div class="cwm-option-row">
                    <span>A-Series sample output</span>
                    <div class="dialog-segmented-control" role="group" aria-label="A-Series sample output">
                        <button
                            type="button"
                            aria-pressed={sampleOutput === 'STEREO'}
                            onclick={() => onsampleoutput('STEREO')}>Stereo Out</button
                        >
                        <button
                            type="button"
                            aria-pressed={sampleOutput === 'EFFECT1'}
                            onclick={() => onsampleoutput('EFFECT1')}>Effect 1</button
                        >
                    </div>
                </div>

                <div class="cwm-field">
                    <div class="cwm-field-header">
                        <label for="cwm-library-name-input">Library name</label>
                        {#if libraryNameAutoFilled && libraryName.trim()}
                            <span class="cwm-autofill-cue">Auto-filled from source</span>
                        {/if}
                    </div>
                    <input
                        id="cwm-library-name-input"
                        class="dialog-field-control"
                        aria-describedby="cwm-library-name-hint"
                        type="text"
                        maxlength="64"
                        value={libraryName}
                        placeholder={canSubmit ? 'Enter library name' : 'Derived from source'}
                        oninput={(event) => onlibraryname((event.currentTarget as HTMLInputElement).value)}
                    />
                    <small id="cwm-library-name-hint" class="cwm-field-hint">
                        ConvertWithMoss packs converted programs into a combined A-Series disk image with shared
                        waveforms deduplicated (128 programs per volume).
                    </small>
                </div>

                {#if error}
                    <div class="cwm-error-banner" role="alert">
                        <Icon name="triangle-alert" size={14} />
                        <span>{error}</span>
                    </div>
                {/if}
            </div>

            <footer class="dialog-footer">
                <span
                    class="dialog-footer-status"
                    class:dialog-error={Boolean(error)}
                    role="status"
                    title={footerStatus}>{footerStatus}</span
                >
                <div class="dialog-footer-actions">
                    <button class="secondary-button" type="button" onclick={oncancel}>Cancel</button>
                    <button class="primary-button" type="submit" disabled={!canSubmit}>Convert & review</button>
                </div>
            </footer>
        </form>
    </div>
</div>

<style>
    .cwm-source-dialog {
        width: min(440px, calc(100vw - 32px));
    }
    .cwm-source-form {
        display: flex;
        flex-direction: column;
        flex: 1 1 auto;
        min-height: 0;
    }
    .cwm-source-body {
        display: grid;
        align-content: start;
        gap: 12px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .cwm-target-row,
    .cwm-option-row {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 8px 12px;
        font-size: var(--dialog-label-font-size);
        color: var(--color-text-muted);
    }
    .cwm-target-row strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        min-width: 0;
        overflow-wrap: anywhere;
    }
    .cwm-source-picker,
    .cwm-field {
        display: grid;
        gap: 6px;
        color: var(--color-text-muted);
        font-size: var(--dialog-label-font-size);
    }
    .cwm-field-header {
        display: flex;
        align-items: baseline;
        justify-content: space-between;
        gap: 8px;
    }
    .cwm-autofill-cue {
        color: var(--color-accent);
        font-size: var(--dialog-metadata-font-size);
        font-weight: 500;
    }
    .cwm-field-hint {
        margin: 0;
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
        line-height: 1.4;
    }
    .cwm-source-buttons {
        display: flex;
        gap: 8px;
    }
    .cwm-selected-well {
        display: flex;
        align-items: center;
        gap: 8px;
        min-height: 30px;
        padding: 6px 10px;
        border: 1px solid var(--color-control-border);
        border-radius: 5px;
        background: var(--color-bg-deep);
        color: var(--color-text-strong);
        font-family: var(--font-mono);
        font-size: var(--dialog-label-font-size);
    }
    .cwm-selected-well.empty {
        color: var(--color-text-muted);
        font-family: inherit;
    }
    .cwm-selected-well span {
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
    }
    .cwm-selected-well :global(svg) {
        flex: none;
    }
    .cwm-divider {
        margin: 0;
        border: 0;
        border-top: 1px solid var(--color-border);
    }
    .cwm-error-banner {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        padding: 8px 10px;
        border-radius: 5px;
        color: var(--color-danger);
        border: 1px solid color-mix(in srgb, var(--color-danger-border) 65%, transparent);
        background: color-mix(in srgb, var(--color-danger-surface) 25%, transparent);
        font-size: var(--dialog-label-font-size);
    }
    .cwm-error-banner :global(svg) {
        flex: none;
        margin-top: 1px;
    }
    .dialog-error {
        color: var(--color-danger);
    }
    @media (forced-colors: active) {
        .cwm-error-banner {
            border: 2px solid Highlight;
        }
        .cwm-error-banner :global(svg) {
            color: CanvasText;
        }
    }
</style>
