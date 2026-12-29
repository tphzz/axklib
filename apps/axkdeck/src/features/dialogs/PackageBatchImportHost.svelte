<script lang="ts">
    import PackageBatchImportDialog from '../../lib/components/PackageBatchImportDialog.svelte';
    import type { PackageBatchImportWorkflow } from '../import/packageBatchWorkflow.svelte';

    interface Props {
        desktop: boolean;
        workflow: PackageBatchImportWorkflow;
    }

    let { desktop, workflow }: Props = $props();
</script>

{#if workflow.request}
    <PackageBatchImportDialog
        completion={workflow.completion}
        onrecover={() => void workflow.recoverCompletion()}
        {desktop}
        canChangeSources={workflow.request.canChangeSources}
        stagedConvertWithMossOrigin={workflow.request.stagedConvertWithMossOrigin}
        items={workflow.request.items}
        filterQuery={workflow.request.filterQuery}
        plannedPackages={workflow.request.plannedPackages}
        plannedSelectionKey={workflow.request.plannedSelectionKey}
        plan={workflow.request.plan}
        destinationStrategy={workflow.request.destinationStrategy}
        destinationMode={workflow.request.destinationMode}
        destinationPartitionIndex={workflow.request.destinationPartitionIndex}
        destinationVolumeName={workflow.request.destinationVolumeName}
        partitionOptions={workflow.partitionOptions()}
        volumeOptions={workflow.volumeOptions()}
        separateVolumesAvailable={workflow.canUseSeparateVolumes()}
        volumeNames={workflow.request.volumeNames}
        renames={workflow.request.renames}
        programSlots={workflow.request.programSlots}
        opaqueSequenceActions={workflow.request.opaqueSequenceActions}
        hasUnvalidatedChanges={workflow.request.hasUnvalidatedChanges}
        status={workflow.request.status}
        completedFiles={workflow.request.completedFiles}
        totalFiles={workflow.request.totalFiles}
        progress={workflow.request.progress}
        error={workflow.request.error}
        errorStage={workflow.request.errorStage}
        onchooseworkspace={() => void workflow.chooseWorkspace()}
        onchooselocal={() => void workflow.chooseLocal()}
        ondestinationstrategy={(strategy) => workflow.setDestinationStrategy(strategy)}
        ondestinationmode={(mode) => workflow.setDestinationMode(mode)}
        ondestinationvolume={(partitionIndex, volumeName) => workflow.setExistingVolume(partitionIndex, volumeName)}
        ondestinationpartition={(partitionIndex) => workflow.setDestinationPartition(partitionIndex)}
        ondestinationname={(name) => workflow.setDestinationVolumeName(name)}
        onrenamevolume={(itemId, name) => workflow.renameVolume(itemId, name)}
        onrename={(itemId, nodeId, name) => workflow.rename(itemId, nodeId, name)}
        onprogramslot={(itemId, nodeId, slot) => workflow.programSlot(itemId, nodeId, slot)}
        onprogramstart={(placementId, start) => workflow.programStart(placementId, start)}
        ontoggleselected={(itemId, selected) => workflow.setSelected(itemId, selected)}
        ontoggleall={(selected) => workflow.setAllSelected(selected)}
        onsetitemsselected={(itemIds, selected) => workflow.setItemsSelected(itemIds, selected)}
        onfilterquery={(query) => workflow.setFilterQuery(query)}
        ongranularity={(granularity) => workflow.setConvertWithMossGranularity(granularity)}
        onopaquesequenceaction={(itemId, nodeId, action) => workflow.opaqueSequenceAction(itemId, nodeId, action)}
        onreplan={() => workflow.replan()}
        oncancel={() => void workflow.close()}
        onconfirm={() => void workflow.apply()}
    />
{/if}
