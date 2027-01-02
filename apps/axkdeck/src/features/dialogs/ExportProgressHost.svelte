<script lang="ts">
    import { onDestroy } from 'svelte';
    import ExportProgressDialog from '../../lib/components/ExportProgressDialog.svelte';
    import type { MediaExportWorkflow } from '../export/mediaWorkflow.svelte';
    import { DelayedExportProgressVisibility, type ExportProgressOperation } from '../export/progressVisibility.svelte';
    import type { VolumeFloppyExportWorkflow } from '../export/volumeFloppyWorkflow.svelte';
    import type { VolumePackageExportWorkflow } from '../export/volumePackageWorkflow.svelte';
    import type { ExportWorkflow } from '../export/workflow.svelte';

    interface Props {
        exports: ExportWorkflow;
        volumePackages: VolumePackageExportWorkflow;
        volumeFloppies: VolumeFloppyExportWorkflow;
        mediaExports: MediaExportWorkflow;
    }

    let { exports, volumePackages, volumeFloppies, mediaExports }: Props = $props();

    const exportProgressVisibility = new DelayedExportProgressVisibility();

    function busyExportOperation(): ExportProgressOperation | null {
        if (exports.packageRequest?.busy) return 'package-export';
        if (volumePackages.request?.busy) return 'volume-package-export';
        if (volumeFloppies.request?.busy) return 'volume-floppy-export';
        if (exports.audioRequest?.busy) return 'audio-export';
        if (exports.sequenceRequest?.busy) return 'sequence-export';
        if (mediaExports.request?.busy) return 'media-export';
        return null;
    }

    $effect(() => exportProgressVisibility.update(busyExportOperation()));
    onDestroy(() => exportProgressVisibility.dispose());
</script>

{#if exports.packageRequest?.completion}
    <ExportProgressDialog
        title="Export package"
        phase="completed"
        completion={exports.packageRequest.completion}
        oncancel={() => exports.closePackage()}
        ondone={() => exports.closePackage()}
        onreveal={() => void exports.revealPackage()}
    />
{:else if volumePackages.request?.completion}
    <ExportProgressDialog
        title="Export volume packages"
        phase="completed"
        completion={volumePackages.request.completion}
        oncancel={() => volumePackages.cancel()}
        ondone={() => volumePackages.cancel()}
        onreveal={() => void volumePackages.reveal()}
    />
{:else if volumeFloppies.request?.completion}
    <ExportProgressDialog
        title="Export volumes to floppies"
        phase="completed"
        completion={volumeFloppies.request.completion}
        oncancel={() => volumeFloppies.cancel()}
        ondone={() => volumeFloppies.cancel()}
        onreveal={() => void volumeFloppies.reveal()}
    />
{:else if exports.audioRequest?.completion}
    <ExportProgressDialog
        title={exports.audioRequest.selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'Export WAV' : 'Export audio'}
        phase="completed"
        completion={exports.audioRequest.completion}
        oncancel={() => exports.cancelAudio()}
        ondone={() => exports.cancelAudio()}
        onreveal={() => void exports.revealAudio()}
    />
{:else if exports.sequenceRequest?.completion}
    <ExportProgressDialog
        title="Export MIDI"
        phase="completed"
        completion={exports.sequenceRequest.completion}
        oncancel={() => exports.cancelSequence()}
        ondone={() => exports.cancelSequence()}
        onreveal={() => void exports.revealSequence()}
    />
{:else if mediaExports.request?.completion}
    <ExportProgressDialog
        title="Export sampler media"
        phase="completed"
        completion={mediaExports.request.completion}
        oncancel={() => mediaExports.cancel()}
        ondone={() => mediaExports.cancel()}
        onreveal={() => void mediaExports.reveal()}
    />
{:else if exportProgressVisibility.operation === 'package-export' && exports.packageRequest?.busy}
    <ExportProgressDialog
        title="Export package"
        progressLabel={exports.packageRequest.progressLabel || 'Exporting package…'}
        progressPercent={exports.packageRequest.progressPercent}
        cancellable={false}
        oncancel={() => undefined}
    />
{:else if exportProgressVisibility.operation === 'volume-package-export' && volumePackages.request?.busy}
    <ExportProgressDialog
        title="Export volume packages"
        progressLabel={volumePackages.request.progressLabel || 'Exporting packages…'}
        progressPercent={volumePackages.request.progressPercent}
        cancellable={true}
        oncancel={() => volumePackages.cancel()}
    />
{:else if exportProgressVisibility.operation === 'volume-floppy-export' && volumeFloppies.request?.busy}
    <ExportProgressDialog
        title="Export volumes to floppies"
        progressLabel={volumeFloppies.request.progressLabel || 'Exporting floppy sets…'}
        progressPercent={volumeFloppies.request.progressPercent}
        cancellable={true}
        oncancel={() => volumeFloppies.cancel()}
    />
{:else if exportProgressVisibility.operation === 'audio-export' && exports.audioRequest?.busy}
    <ExportProgressDialog
        title={exports.audioRequest.selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'Export WAV' : 'Export audio'}
        progressLabel={exports.audioRequest.progressLabel || 'Exporting audio…'}
        progressPercent={exports.audioRequest.progressPercent}
        cancellable={true}
        oncancel={() => exports.cancelAudio()}
    />
{:else if exportProgressVisibility.operation === 'sequence-export' && exports.sequenceRequest?.busy}
    <ExportProgressDialog
        title="Export MIDI"
        progressLabel={exports.sequenceRequest.progressLabel || 'Exporting MIDI…'}
        progressPercent={exports.sequenceRequest.progressPercent}
        cancellable={true}
        oncancel={() => exports.cancelSequence()}
    />
{:else if exportProgressVisibility.operation === 'media-export' && mediaExports.request?.busy}
    <ExportProgressDialog
        title="Export sampler media"
        progressLabel={mediaExports.request.progressLabel || 'Exporting sampler media…'}
        progressPercent={mediaExports.request.progressPercent}
        cancellable={true}
        oncancel={() => mediaExports.cancel()}
    />
{/if}
