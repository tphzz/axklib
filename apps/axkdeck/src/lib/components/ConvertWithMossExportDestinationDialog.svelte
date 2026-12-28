<script lang="ts">
    import { modal } from '../modal';
    import ExportDestinationChooser from './ExportDestinationChooser.svelte';
    import Icon from './Icon.svelte';

    interface Props {
        formatLabel: string;
        sourceLabel: string;
        desktop: boolean;
        onworkspace: () => void;
        onlocal: () => void;
        oncancel: () => void;
    }

    let { formatLabel, sourceLabel, desktop, onworkspace, onlocal, oncancel }: Props = $props();
</script>

<div class="dialog-backdrop" role="presentation">
    <div
        class="dialog-shell cwm-destination-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="cwm-export-destination-title"
        use:modal={{ onescape: oncancel }}
    >
        <header class="dialog-header">
            <h2 id="cwm-export-destination-title">Export to {formatLabel} via ConvertWithMoss</h2>
            <button class="icon-button" type="button" aria-label="Close" onclick={oncancel}>
                <Icon name="close" size={15} />
            </button>
        </header>

        <div class="cwm-destination-body">
            <div class="cwm-source-summary">
                <span>Source</span>
                <strong>{sourceLabel}</strong>
            </div>
            <ExportDestinationChooser {desktop} initialFocus={true} {onworkspace} {onlocal} />
        </div>

        <footer class="dialog-footer">
            <span class="dialog-footer-status">Choose an output folder</span>
            <div class="dialog-footer-actions">
                <button class="secondary-button" type="button" onclick={oncancel}>Cancel</button>
            </div>
        </footer>
    </div>
</div>

<style>
    .cwm-destination-dialog {
        width: min(440px, calc(100vw - 32px));
    }
    .cwm-destination-body {
        display: grid;
        align-content: start;
        gap: 12px;
        padding: 14px 16px;
        flex: 1 1 auto;
        min-height: 0;
        overflow-y: auto;
    }
    .cwm-source-summary {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 6px 12px;
        font-size: var(--dialog-label-font-size);
        color: var(--color-text-muted);
    }
    .cwm-source-summary strong {
        color: var(--color-text-strong);
        font-size: var(--dialog-control-font-size);
        font-weight: 600;
        min-width: 0;
        overflow-wrap: anywhere;
    }
</style>
