<script lang="ts">
    import ConvertWithMossExportDestinationDialog from '../../lib/components/ConvertWithMossExportDestinationDialog.svelte';
    import ConvertWithMossImportSourceDialog from '../../lib/components/ConvertWithMossImportSourceDialog.svelte';
    import ConvertWithMossProgressDialog from '../../lib/components/ConvertWithMossProgressDialog.svelte';
    import type { PickerRequest } from '../dialogs/picker';
    import type { ConvertWithMossBundle } from './bundle';

    interface Props {
        bundle: ConvertWithMossBundle;
        pickerRequest: PickerRequest | null;
    }

    let { bundle, pickerRequest }: Props = $props();
    const isDesktop = $derived(bundle.context.isDesktop);
    const connectionMode = $derived(bundle.context.transport.connectionMode);
    const importWorkflow = $derived(bundle.importWorkflow);
    const exportWorkflow = $derived(bundle.exportWorkflow);
</script>

{#if importWorkflow.request}
    {#if importWorkflow.request.phase === 'prompt' && pickerRequest?.parentDialog !== 'convert-with-moss-import'}
        <ConvertWithMossImportSourceDialog
            format={importWorkflow.request.format}
            targetLabel={importWorkflow.request.targetLabel}
            sourceLabel={importWorkflow.selectedSourceLabel()}
            sourceIsDirectory={Boolean(
                importWorkflow.request.localCandidate?.isDirectory || importWorkflow.request.workspaceDirectory,
            )}
            sampleOutput={importWorkflow.request.sampleOutput}
            libraryName={importWorkflow.request.libraryName}
            libraryNameAutoFilled={importWorkflow.request.libraryNameAutoFilled}
            error={importWorkflow.request.error}
            onchoosefiles={() => void importWorkflow.chooseFiles()}
            onchoosefolder={() => void importWorkflow.chooseFolder()}
            onsampleoutput={(value) => importWorkflow.setSampleOutput(value)}
            onlibraryname={(value) => importWorkflow.setLibraryName(value)}
            onconfirm={() => void importWorkflow.start()}
            oncancel={() => void importWorkflow.cancel()}
        />
    {:else if importWorkflow.request.phase === 'running' || importWorkflow.request.phase === 'error'}
        {@const libraryPart = importWorkflow.request.libraryName.trim()
            ? ` · Library: ${importWorkflow.request.libraryName.trim()}`
            : ''}
        <ConvertWithMossProgressDialog
            mode="import"
            title={importWorkflow.request.phase === 'running'
                ? `Importing ${importWorkflow.request.format.label} via ConvertWithMoss`
                : `Import ${importWorkflow.request.format.label} via ConvertWithMoss`}
            phase={importWorkflow.request.phase}
            percent={importWorkflow.request.percent}
            phaseLabel={importWorkflow.request.phaseLabel}
            detailLabel={importWorkflow.request.detailLabel}
            retainedSummary={`Source: ${importWorkflow.selectedSourceLabel()}${libraryPart} · Output: ${
                importWorkflow.request.sampleOutput === 'EFFECT1' ? 'Effect 1' : 'Stereo Out'
            }`}
            cancelling={importWorkflow.request.cancelling}
            error={importWorkflow.request.error}
            consoleLines={importWorkflow.request.consoleLines}
            consoleTruncated={importWorkflow.request.consoleTruncated}
            stagingCleanedUp={importWorkflow.request.stagingCleanedUp}
            oncancel={() => void importWorkflow.cancel()}
            onretry={() => importWorkflow.backToPrompt()}
        />
    {/if}
{/if}

{#if exportWorkflow.request}
    {#if exportWorkflow.request.phase === 'choosing-destination' && pickerRequest?.parentDialog !== 'convert-with-moss-export' && isDesktop && connectionMode === 'remote'}
        <ConvertWithMossExportDestinationDialog
            formatLabel={exportWorkflow.request.format.label}
            sourceLabel={exportWorkflow.request.sourceLabel}
            desktop={isDesktop}
            onworkspace={() => void exportWorkflow.chooseWorkspace()}
            onlocal={() => void exportWorkflow.chooseLocalComputer()}
            oncancel={() => void exportWorkflow.cancel()}
        />
    {:else if exportWorkflow.request.phase === 'running' || exportWorkflow.request.phase === 'completed' || exportWorkflow.request.phase === 'error'}
        <ConvertWithMossProgressDialog
            mode="export"
            title={exportWorkflow.request.phase === 'running'
                ? `Exporting to ${exportWorkflow.request.format.label} via ConvertWithMoss`
                : `Export to ${exportWorkflow.request.format.label} via ConvertWithMoss`}
            phase={exportWorkflow.request.phase}
            percent={exportWorkflow.request.percent}
            phaseLabel={exportWorkflow.request.phaseLabel}
            detailLabel={exportWorkflow.request.detailLabel}
            retainedSummary={`Source: ${exportWorkflow.request.sourceLabel} · Format: ${exportWorkflow.request.format.label}`}
            cancelling={exportWorkflow.request.cancelling}
            error={exportWorkflow.request.error}
            completion={exportWorkflow.request.completion}
            consoleLines={exportWorkflow.request.consoleLines}
            consoleTruncated={exportWorkflow.request.consoleTruncated}
            oncancel={() => void exportWorkflow.cancel()}
            onretry={() => void exportWorkflow.retry()}
            onreveal={() => void exportWorkflow.reveal()}
        />
    {/if}
{/if}
