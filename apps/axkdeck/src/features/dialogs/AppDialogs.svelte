<script lang="ts">
    import { onDestroy } from 'svelte';
    import type { DeletionWorkflow } from '../deletion/workflow.svelte';
    import type { PickerRequest } from './picker';
    import { audioInspectionHasFatalIssues, type ExportWorkflow } from '../export/workflow.svelte';
    import type { VolumePackageExportWorkflow } from '../export/volumePackageWorkflow.svelte';
    import type { VolumeFloppyExportWorkflow } from '../export/volumeFloppyWorkflow.svelte';
    import type { MediaExportWorkflow } from '../export/mediaWorkflow.svelte';
    import type { AudioImportWorkflow } from '../import/audioWorkflow.svelte';
    import type { MediaDropWorkflow } from '../import/mediaDropWorkflow.svelte';
    import type { PackageImportWorkflow } from '../import/packageWorkflow.svelte';
    import type { PackageBatchImportWorkflow } from '../import/packageBatchWorkflow.svelte';
    import type { SequenceImportWorkflow } from '../import/sequenceWorkflow.svelte';
    import type { Tx16wImportWorkflow } from '../import/tx16wWorkflow.svelte';
    import type { MutationWorkflow } from '../mutation/workflow.svelte';
    import type { ProgramGenerationWorkflow } from '../program-generation/workflow.svelte';
    import type { ProgramAssignmentCleanupWorkflow } from '../program-assignment-cleanup/workflow.svelte';
    import AudioImportDialog from '../../lib/components/AudioImportDialog.svelte';
    import CompanionDiskDialog from '../../lib/components/CompanionDiskDialog.svelte';
    import CreateDialog from '../create/CreateDialog.svelte';
    import type { CreateWorkflow } from '../create/workflow.svelte';
    import AssignSampleBankDialog from '../../lib/components/AssignSampleBankDialog.svelte';
    import Icon from '../../lib/components/Icon.svelte';
    import ImportUnavailableDialog from '../../lib/components/ImportUnavailableDialog.svelte';
    import ObjectDeletionDialog from '../../lib/components/ObjectDeletionDialog.svelte';
    import ObjectRenameDialog from '../../lib/components/ObjectRenameDialog.svelte';
    import PackageExportDialog from '../../lib/components/PackageExportDialog.svelte';
    import ExportProgressDialog from '../../lib/components/ExportProgressDialog.svelte';
    import PackageImportDialog from '../../lib/components/PackageImportDialog.svelte';
    import FloppyImportDialog from '../../lib/components/FloppyImportDialog.svelte';
    import type { FloppyImportWorkflow } from '../import/floppyWorkflow.svelte';
    import PackageBatchImportDialog from '../../lib/components/PackageBatchImportDialog.svelte';
    import PlacementRepairDialog from '../../lib/components/PlacementRepairDialog.svelte';
    import ProgramGenerationDialog from '../../lib/components/ProgramGenerationDialog.svelte';
    import ProgramAssignmentCleanupDialog from '../../lib/components/ProgramAssignmentCleanupDialog.svelte';
    import MidiExportDialog from '../../lib/components/MidiExportDialog.svelte';
    import MidiImportDialog from '../../lib/components/MidiImportDialog.svelte';
    import Tx16wImportDialog from '../../lib/components/Tx16wImportDialog.svelte';
    import MediaExportDialog from '../../lib/components/MediaExportDialog.svelte';
    import SettingsDialog, { type SettingsTab } from '../../lib/components/SettingsDialog.svelte';
    import SfzExportDialog from '../../lib/components/SfzExportDialog.svelte';
    import VolumeActionDialog from '../../lib/components/VolumeActionDialog.svelte';
    import VolumePackageExportDialog from '../../lib/components/VolumePackageExportDialog.svelte';
    import VolumeFloppyExportDialog from '../../lib/components/VolumeFloppyExportDialog.svelte';
    import WaveDataCleanupDialog from '../../lib/components/WaveDataCleanupDialog.svelte';
    import type { ASeriesPreferences } from '../../lib/aSeriesPreferences.svelte';
    import type { ConnectionActions } from '../connection/actions';
    import type { InterfaceScaleController } from '../../lib/interfaceScale';
    import type { DirectoryLocation, FileLocation, ImageLocation } from '../../lib/storageLocations';
    import type { CompanionSelection, ImageTransport } from '../../lib/transport';
    import {
        directComputerDialogVisible,
        type DirectComputerOperation,
    } from '../file-operations/directComputerWorkflow';
    import { DelayedExportProgressVisibility, type ExportProgressOperation } from '../export/progressVisibility.svelte';

    interface CompanionDialogState {
        sources: ImageLocation[];
        sourceKind: 'file' | 'directory';
        setLabel: string;
        nextRequiredIndex: number | null;
        requirements: import('../../lib/transport').NativeDocumentSummary['companions']['requirements'];
        canSearchNearby: boolean;
        busy: boolean;
        error: string;
    }

    interface Props {
        transport: ImageTransport;
        isDesktop: boolean;
        directComputerOperation: DirectComputerOperation | null;
        pickerRequest: PickerRequest | null;
        companionRequest: CompanionDialogState | null;
        addCompanion: () => void;
        removeCompanion: (source: ImageLocation) => void;
        attachCompanions: (selection: CompanionSelection) => void;
        cancelCompanions: () => void;
        create: CreateWorkflow;
        createDirectory: DirectoryLocation | null;
        chooseCreateDirectory: () => void;
        finishHardDisk: (file: FileLocation) => void;
        openDeviceRecovery: () => void;
        settingsTab: SettingsTab | null;
        preferences: ASeriesPreferences;
        interfaceScaling: InterfaceScaleController | null;
        connectionActions: ConnectionActions;
        closeSettings: () => void;
        mutation: MutationWorkflow;
        packageImport: PackageImportWorkflow;
        floppyImport: FloppyImportWorkflow;
        packageBatchImport: PackageBatchImportWorkflow;
        exports: ExportWorkflow;
        volumePackages: VolumePackageExportWorkflow;
        volumeFloppies: VolumeFloppyExportWorkflow;
        mediaExports: MediaExportWorkflow;
        deletion: DeletionWorkflow;
        programGeneration: ProgramGenerationWorkflow;
        programAssignmentCleanup: ProgramAssignmentCleanupWorkflow;
        mediaDrop: MediaDropWorkflow;
        audioImport: AudioImportWorkflow;
        audioFileInput?: HTMLInputElement;
        sequenceImport: SequenceImportWorkflow;
        tx16wImport: Tx16wImportWorkflow;
        sequenceFileInput?: HTMLInputElement;
        sampleNames: string[];
        sampleBankNames: string[];
        waveDataNames: string[];
    }

    let {
        transport,
        isDesktop,
        directComputerOperation,
        pickerRequest,
        companionRequest,
        addCompanion,
        removeCompanion,
        attachCompanions,
        cancelCompanions,
        create,
        createDirectory,
        chooseCreateDirectory,
        finishHardDisk,
        openDeviceRecovery,
        settingsTab,
        preferences,
        interfaceScaling,
        connectionActions,
        closeSettings,
        mutation,
        packageImport,
        floppyImport,
        packageBatchImport,
        exports,
        volumePackages,
        volumeFloppies,
        mediaExports,
        deletion,
        programGeneration,
        programAssignmentCleanup,
        mediaDrop,
        audioImport,
        audioFileInput,
        sequenceImport,
        tx16wImport,
        sequenceFileInput,
        sampleNames,
        sampleBankNames,
        waveDataNames,
    }: Props = $props();

    function directChoiceVisible(operation: DirectComputerOperation, contentAvailable: boolean): boolean {
        return directComputerDialogVisible(directComputerOperation, operation, contentAvailable);
    }

    function audioExportDialogVisible(): boolean {
        const request = exports.audioRequest;
        if (!request || request.busy || pickerRequest?.parentDialog === 'audio-export' || companionRequest)
            return false;
        if (request.destinationFlow === 'DIRECT_COMPUTER') {
            return !request.loading && (Boolean(request.error) || audioInspectionHasFatalIssues(request.inspection));
        }
        return directChoiceVisible('audio-export', Boolean(request.error));
    }

    function volumePackageDialogVisible(): boolean {
        const request = volumePackages.request;
        if (!request || request.busy || request.picking || pickerRequest?.parentDialog === 'volume-package-export')
            return false;
        if (request.destinationFlow === 'DIRECT_COMPUTER') {
            return request.loading || Boolean(request.error) || request.inspection?.exportableCount === 0;
        }
        return directChoiceVisible('volume-package-export', Boolean(request.error));
    }

    function volumeFloppyDialogVisible(): boolean {
        const request = volumeFloppies.request;
        if (!request || request.busy || pickerRequest?.parentDialog === 'volume-floppy-export') return false;
        if (request.destinationFlow === 'DIRECT_COMPUTER') {
            return !request.loading && (Boolean(request.error) || request.inspection?.exportableCount === 0);
        }
        return directChoiceVisible('volume-floppy-export', Boolean(request.error));
    }

    function mediaExportDialogVisible(): boolean {
        const request = mediaExports.request;
        if (!request || request.busy || pickerRequest?.parentDialog === 'media-export') return false;
        if (request.destinationFlow === 'DIRECT_COMPUTER') {
            return (
                !request.loading &&
                (Boolean(request.error) || Boolean(request.inspection && !request.inspection.canExport))
            );
        }
        return directChoiceVisible('media-export', Boolean(request.error));
    }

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

{#if companionRequest && pickerRequest?.parentDialog !== 'companion-disks'}
    <CompanionDiskDialog
        sources={companionRequest.sources}
        sourceKind={companionRequest.sourceKind}
        setLabel={companionRequest.setLabel}
        nextRequiredIndex={companionRequest.nextRequiredIndex}
        requirements={companionRequest.requirements}
        canSearchNearby={companionRequest.canSearchNearby}
        busy={companionRequest.busy}
        error={companionRequest.error}
        onadd={addCompanion}
        onremove={removeCompanion}
        onnearby={() => attachCompanions({ kind: 'immediate-siblings' })}
        onconfirm={() => attachCompanions({ kind: 'sources', sources: companionRequest.sources })}
        oncancel={cancelCompanions}
    />
{/if}
{#if create.visible}
    <CreateDialog
        {transport}
        workflow={create}
        directory={createDirectory}
        onbrowse={chooseCreateDirectory}
        onsuccess={finishHardDisk}
        onrecovery={openDeviceRecovery}
    />
{/if}
{#if settingsTab}
    <SettingsDialog
        {isDesktop}
        {transport}
        initialTab={settingsTab}
        {preferences}
        {interfaceScaling}
        loadServerSettings={() => connectionActions.load()}
        saveRemoteConnection={(input) => connectionActions.saveRemote(input)}
        switchToLocalConnection={() => connectionActions.useLocal()}
        onclose={closeSettings}
    />
{/if}
{#if mutation.volumeAction}
    {#key `${mutation.volumeAction.action}:${mutation.volumeAction.items.map((item) => item.id).join(':')}`}
        <VolumeActionDialog
            action={mutation.volumeAction.action}
            items={mutation.volumeAction.items}
            busy={mutation.volumeActionBusy}
            phase={mutation.volumeActionPhase}
            locked={mutation.volumeActionLocked}
            canDismiss={mutation.volumeActionCanDismiss}
            recovery={mutation.volumeActionRecovery}
            onrecover={() => void mutation.recoverVolumeAction()}
            error={mutation.volumeActionError}
            deletionInspection={mutation.volumeDeletionInspection}
            oncancel={() => mutation.cancelVolumeAction()}
            onsubmit={(name) => void mutation.submitVolumeAction(name)}
        />
    {/key}
{/if}
{#if mutation.placementRepairRequest}
    {#key mutation.placementRepairRequest.item.id}
        <PlacementRepairDialog
            item={mutation.placementRepairRequest.item}
            inspection={mutation.placementRepairRequest.inspection}
            busy={mutation.placementRepairRequest.busy}
            phase={mutation.placementRepairRequest.phase}
            error={mutation.placementRepairRequest.error}
            message={mutation.placementRepairRequest.message}
            oncancel={() => mutation.cancelPlacementRepair()}
            onsubmit={(recoveryVolumeName) => void mutation.submitPlacementRepair(recoveryVolumeName)}
        />
    {/key}
{/if}
{#if mutation.objectRenameRequest}
    {#key mutation.objectRenameRequest.target.object.key}
        <ObjectRenameDialog
            target={mutation.objectRenameRequest.target}
            busy={mutation.objectRenameBusy}
            phase={mutation.objectRenamePhase}
            canDismiss={mutation.objectRenameCanDismiss}
            recovery={mutation.objectRenameRecovery}
            error={mutation.objectRenameError}
            onrecover={() => void mutation.recoverObjectRename()}
            oncancel={() => mutation.cancelObjectRename()}
            onsubmit={(name) => void mutation.submitObjectRename(name)}
        />
    {/key}
{/if}
{#if mutation.sampleBankAssignmentRequest}
    {#key mutation.sampleBankAssignmentRequest}
        <AssignSampleBankDialog
            initialSampleFormat={mutation.sampleBankAssignmentRequest.initialSampleFormat}
            volumeName={mutation.sampleBankAssignmentRequest.volumeName}
            sampleCount={mutation.sampleBankAssignmentRequest.samples.length}
            assignedSampleCount={mutation.sampleBankAssignmentRequest.assignedSampleCount}
            options={mutation.sampleBankAssignmentRequest.options}
            blockers={mutation.sampleBankAssignmentRequest.blockers}
            busy={mutation.sampleBankAssignmentRequest.busy}
            error={mutation.sampleBankAssignmentRequest.error}
            capacityAvailable={mutation.sampleBankAssignmentRequest.capacityAvailable}
            capacityTarget={mutation.sampleBankAssignmentRequest.capacityTarget}
            capacityStatus={mutation.sampleBankAssignmentRequest.capacityStatus}
            capacityAdmission={mutation.sampleBankAssignmentRequest.capacityAdmission}
            capacityError={mutation.sampleBankAssignmentRequest.capacityError}
            capacityKey={mutation.sampleBankAssignmentRequest.capacityKey}
            oninspectcapacity={(check, target, options) =>
                void mutation.inspectSampleBankAssignmentCapacity(check, target, options)}
            oncancel={() => mutation.cancelSampleBankAssignment()}
            onsubmit={(target) => void mutation.submitSampleBankAssignment(target)}
        />
    {/key}
{/if}
{#if floppyImport.request && pickerRequest?.parentDialog !== 'floppy-import'}<FloppyImportDialog
        workflow={floppyImport}
    />{/if}
{#if packageImport.request && pickerRequest?.parentDialog !== 'package-import' && directChoiceVisible('package-import', packageImport.request.status !== 'choosing' || Boolean(packageImport.request.sourceName || packageImport.request.error))}
    <PackageImportDialog
        completion={packageImport.completion}
        onrecover={() => void packageImport.recoverCompletion()}
        targetName={packageImport.targetName()}
        destinationMode={packageImport.request.destinationMode}
        destinationPartitionIndex={packageImport.request.destinationPartitionIndex}
        destinationVolumeName={packageImport.request.destinationVolumeName}
        partitionOptions={packageImport.partitionOptions()}
        volumeOptions={packageImport.volumeOptions()}
        desktop={isDesktop}
        canChangeSource={packageImport.request.canChangeSource}
        sourceName={packageImport.request.sourceName}
        inspection={packageImport.request.inspection}
        plan={packageImport.request.plan}
        renames={packageImport.request.renames}
        programSlots={packageImport.request.programSlots}
        opaqueSequenceActions={packageImport.request.opaqueSequenceActions}
        hasUnvalidatedChanges={packageImport.request.hasUnvalidatedChanges}
        status={packageImport.request.status}
        progress={packageImport.request.progress}
        error={packageImport.request.error}
        onchooseworkspace={() => void packageImport.chooseWorkspace()}
        onchooselocal={() => void packageImport.chooseLocal()}
        onchange={() => void packageImport.resetSource()}
        ondestinationmode={(mode) => packageImport.setDestinationMode(mode)}
        ondestinationvolume={(partitionIndex, volumeName) =>
            packageImport.setExistingVolume(partitionIndex, volumeName)}
        ondestinationpartition={(partitionIndex) => packageImport.setDestinationPartition(partitionIndex)}
        ondestinationname={(name) => packageImport.setDestinationVolumeName(name)}
        onrename={(nodeId, name) => packageImport.rename(nodeId, name)}
        onprogramslot={(nodeId, slot) => packageImport.programSlot(nodeId, slot)}
        onprogramstart={(placementId, start) => packageImport.programStart(placementId, start)}
        onopaquesequenceaction={(nodeId, action) => packageImport.opaqueSequenceAction(nodeId, action)}
        onreplan={() => void packageImport.replan()}
        oncancel={() => void packageImport.close()}
        onconfirm={() => void packageImport.apply()}
    />
{/if}
{#if packageBatchImport.request && pickerRequest?.parentDialog !== 'package-import' && directChoiceVisible('package-batch-import', packageBatchImport.request.status !== 'choosing' || packageBatchImport.request.items.length > 0 || Boolean(packageBatchImport.request.error))}
    <PackageBatchImportDialog
        completion={packageBatchImport.completion}
        onrecover={() => void packageBatchImport.recoverCompletion()}
        desktop={isDesktop}
        canChangeSources={packageBatchImport.request.canChangeSources}
        stagedConvertWithMossOrigin={packageBatchImport.request.stagedConvertWithMossOrigin}
        items={packageBatchImport.request.items}
        plan={packageBatchImport.request.plan}
        destinationStrategy={packageBatchImport.request.destinationStrategy}
        destinationMode={packageBatchImport.request.destinationMode}
        destinationPartitionIndex={packageBatchImport.request.destinationPartitionIndex}
        destinationVolumeName={packageBatchImport.request.destinationVolumeName}
        partitionOptions={packageBatchImport.partitionOptions()}
        volumeOptions={packageBatchImport.volumeOptions()}
        separateVolumesAvailable={packageBatchImport.canUseSeparateVolumes()}
        volumeNames={packageBatchImport.request.volumeNames}
        renames={packageBatchImport.request.renames}
        programSlots={packageBatchImport.request.programSlots}
        opaqueSequenceActions={packageBatchImport.request.opaqueSequenceActions}
        hasUnvalidatedChanges={packageBatchImport.request.hasUnvalidatedChanges}
        status={packageBatchImport.request.status}
        completedFiles={packageBatchImport.request.completedFiles}
        totalFiles={packageBatchImport.request.totalFiles}
        progress={packageBatchImport.request.progress}
        error={packageBatchImport.request.error}
        onchooseworkspace={() => void packageBatchImport.chooseWorkspace()}
        onchooselocal={() => void packageBatchImport.chooseLocal()}
        ondestinationstrategy={(strategy) => packageBatchImport.setDestinationStrategy(strategy)}
        ondestinationmode={(mode) => packageBatchImport.setDestinationMode(mode)}
        ondestinationvolume={(partitionIndex, volumeName) =>
            packageBatchImport.setExistingVolume(partitionIndex, volumeName)}
        ondestinationpartition={(partitionIndex) => packageBatchImport.setDestinationPartition(partitionIndex)}
        ondestinationname={(name) => packageBatchImport.setDestinationVolumeName(name)}
        onrenamevolume={(itemId, name) => packageBatchImport.renameVolume(itemId, name)}
        onrename={(itemId, nodeId, name) => packageBatchImport.rename(itemId, nodeId, name)}
        onprogramslot={(itemId, nodeId, slot) => packageBatchImport.programSlot(itemId, nodeId, slot)}
        onprogramstart={(placementId, start) => packageBatchImport.programStart(placementId, start)}
        ontoggleselected={(itemId, selected) => packageBatchImport.setSelected(itemId, selected)}
        ontoggleall={(selected) => packageBatchImport.setAllSelected(selected)}
        onopaquesequenceaction={(itemId, nodeId, action) =>
            packageBatchImport.opaqueSequenceAction(itemId, nodeId, action)}
        onreplan={() => packageBatchImport.replan()}
        oncancel={() => void packageBatchImport.close()}
        onconfirm={() => void packageBatchImport.apply()}
    />
{/if}
{#if exports.packageRequest && !exports.packageRequest.busy && pickerRequest?.parentDialog !== 'package-export' && !companionRequest && directChoiceVisible('package-export', Boolean(exports.packageRequest.error))}
    <PackageExportDialog
        items={exports.packageRequest.items}
        desktop={isDesktop}
        error={exports.packageRequest.error}
        onworkspace={() => void exports.packageToWorkspace()}
        onlocal={() => void exports.packageToComputer()}
        oncancel={() => exports.closePackage()}
    />
{/if}
{#if volumePackages.request && volumePackageDialogVisible()}
    <VolumePackageExportDialog
        scopeName={volumePackages.request.scope.name}
        inspection={volumePackages.request.inspection}
        desktop={isDesktop}
        destinationFlow={volumePackages.request.destinationFlow}
        loading={volumePackages.request.loading}
        picking={volumePackages.request.picking}
        error={volumePackages.request.error}
        onworkspace={() => void volumePackages.toWorkspace()}
        onlocal={() => void volumePackages.toComputer()}
        onretry={() => void volumePackages.retryToComputer()}
        oncancel={() => volumePackages.cancel()}
    />
{/if}
{#if volumeFloppies.request && volumeFloppyDialogVisible()}
    <VolumeFloppyExportDialog
        scopeName={volumeFloppies.request.scope.name}
        inspection={volumeFloppies.request.inspection}
        desktop={isDesktop}
        destinationFlow={volumeFloppies.request.destinationFlow}
        loading={volumeFloppies.request.loading}
        error={volumeFloppies.request.error}
        onworkspace={() => void volumeFloppies.toWorkspace()}
        onlocal={() => void volumeFloppies.toComputer()}
        oncancel={() => volumeFloppies.cancel()}
    />
{/if}
{#if exports.audioRequest && audioExportDialogVisible()}
    <SfzExportDialog
        items={exports.audioRequest.items}
        inspection={exports.audioRequest.inspection}
        desktop={isDesktop}
        loading={exports.audioRequest.loading}
        error={exports.audioRequest.error}
        format={exports.audioRequest.format}
        selectionMode={exports.audioRequest.selectionMode}
        destinationFlow={exports.audioRequest.destinationFlow}
        onformatchange={(format) => exports.setAudioFormat(format)}
        onworkspace={() => void exports.audioToWorkspace()}
        onlocal={() => void exports.audioToComputer()}
        oncancel={() => exports.cancelAudio()}
    />
{/if}
{#if exports.sequenceRequest && !exports.sequenceRequest.busy && pickerRequest?.parentDialog !== 'sequence-export' && directChoiceVisible('sequence-export', Boolean(exports.sequenceRequest.error))}
    <MidiExportDialog
        items={exports.sequenceRequest.items}
        desktop={isDesktop}
        error={exports.sequenceRequest.error}
        onworkspace={() => void exports.sequenceToWorkspace()}
        onlocal={() => void exports.sequenceToComputer()}
        oncancel={() => exports.cancelSequence()}
    />
{/if}
{#if mediaExports.request && mediaExportDialogVisible()}
    <MediaExportDialog
        request={mediaExports.request}
        desktop={isDesktop}
        onworkspace={() => void mediaExports.toWorkspace()}
        onlocal={() => void mediaExports.toComputer()}
        oncancel={() => mediaExports.cancel()}
    />
{/if}
{#if exportProgressVisibility.operation === 'package-export' && exports.packageRequest?.busy}
    <ExportProgressDialog
        title="Export package"
        progressLabel={exports.packageRequest.progressLabel || 'Exporting package…'}
        cancellable={false}
        oncancel={() => undefined}
    />
{:else if exportProgressVisibility.operation === 'volume-package-export' && volumePackages.request?.busy}
    <ExportProgressDialog
        title="Export volume packages"
        progressLabel={volumePackages.request.progressLabel || 'Exporting packages…'}
        cancellable={true}
        oncancel={() => volumePackages.cancel()}
    />
{:else if exportProgressVisibility.operation === 'volume-floppy-export' && volumeFloppies.request?.busy}
    <ExportProgressDialog
        title="Export volumes to floppies"
        progressLabel={volumeFloppies.request.progressLabel || 'Exporting floppy sets…'}
        cancellable={true}
        oncancel={() => volumeFloppies.cancel()}
    />
{:else if exportProgressVisibility.operation === 'audio-export' && exports.audioRequest?.busy}
    <ExportProgressDialog
        title={exports.audioRequest.selectionMode === 'SELECTED_AUDIO_OBJECTS' ? 'Export WAV' : 'Export audio'}
        progressLabel={exports.audioRequest.progressLabel || 'Exporting audio…'}
        cancellable={true}
        oncancel={() => exports.cancelAudio()}
    />
{:else if exportProgressVisibility.operation === 'sequence-export' && exports.sequenceRequest?.busy}
    <ExportProgressDialog
        title="Export MIDI"
        progressLabel={exports.sequenceRequest.progressLabel || 'Exporting MIDI…'}
        cancellable={true}
        oncancel={() => exports.cancelSequence()}
    />
{:else if exportProgressVisibility.operation === 'media-export' && mediaExports.request?.busy}
    <ExportProgressDialog
        title="Export sampler media"
        progressLabel={mediaExports.request.progressLabel || 'Exporting sampler media…'}
        cancellable={true}
        oncancel={() => mediaExports.cancel()}
    />
{/if}
{#if deletion.objectRequest}
    <ObjectDeletionDialog
        inspection={deletion.objectRequest.inspection}
        loading={deletion.objectRequest.loading}
        busy={deletion.objectRequest.busy}
        error={deletion.objectRequest.error}
        onselectionchange={(role, objectId, selected) => deletion.updateObjectSelection(role, objectId, selected)}
        onselectall={(role, selected) => deletion.updateAllObjectSelections(role, selected)}
        oncancel={() => deletion.cancelObjects()}
        onconfirm={() => void deletion.submitObjects()}
    />
{/if}
{#if deletion.cleanupRequest}
    <WaveDataCleanupDialog
        volumeName={deletion.cleanupRequest.volumeName}
        inspection={deletion.cleanupRequest.inspection}
        selectedObjectIds={deletion.cleanupRequest.selectedObjectIds}
        loading={deletion.cleanupRequest.loading}
        busy={deletion.cleanupRequest.busy}
        error={deletion.cleanupRequest.error}
        onselectionchange={(objectId, selected) => deletion.updateCleanupSelection(objectId, selected)}
        onselectall={(selected) => deletion.updateAllCleanup(selected)}
        oncancel={() => deletion.cancelCleanup()}
        onconfirm={() => void deletion.submitCleanup()}
    />
{/if}
{#if programAssignmentCleanup.request}
    <ProgramAssignmentCleanupDialog
        volumeName={programAssignmentCleanup.request.volumeName}
        inspection={programAssignmentCleanup.request.inspection}
        rows={programAssignmentCleanup.request.rows}
        loading={programAssignmentCleanup.request.loading}
        busy={programAssignmentCleanup.request.busy}
        error={programAssignmentCleanup.request.error}
        onselectall={(selected) => programAssignmentCleanup.setAllSelected(selected)}
        onprogramselectionchange={(objectId, selected) =>
            programAssignmentCleanup.setProgramSelected(objectId, selected)}
        onselectionchange={(objectId, ordinal, selected) =>
            programAssignmentCleanup.setAssignmentSelected(objectId, ordinal, selected)}
        oncancel={() => programAssignmentCleanup.close()}
        onconfirm={() => void programAssignmentCleanup.submit()}
    />
{/if}
{#if programGeneration.request}
    <ProgramGenerationDialog
        volumeName={programGeneration.request.volumeName}
        inspection={programGeneration.request.inspection}
        rows={programGeneration.request.rows}
        loading={programGeneration.request.loading}
        busy={programGeneration.request.busy}
        error={programGeneration.request.error}
        onselectionchange={(objectId, selected) => programGeneration.setSelected(objectId, selected)}
        onnamechange={(objectId, name) => programGeneration.setProgramName(objectId, name)}
        onselectall={(selected) => programGeneration.setAllSelected(selected)}
        oncancel={() => programGeneration.close()}
        onconfirm={() => void programGeneration.submit()}
    />
{/if}
{#if audioImport.request && pickerRequest?.parentDialog !== 'audio-import' && directChoiceVisible('audio-import', audioImport.request.files.length > 0)}
    <AudioImportDialog
        completion={audioImport.completion}
        {transport}
        files={audioImport.request.files}
        bind:sampleFormat={audioImport.sampleFormat}
        target={audioImport.destination()}
        destinationMode={audioImport.request.destinationMode}
        destinationPartitionIndex={audioImport.request.destinationPartitionIndex}
        destinationVolumeName={audioImport.request.destinationVolumeName}
        partitionOptions={audioImport.partitionOptions()}
        volumeOptions={audioImport.volumeOptions()}
        existingSampleNames={audioImport.request.destinationMode === 'existing' ? sampleNames : []}
        existingSampleBankNames={audioImport.request.destinationMode === 'existing' ? sampleBankNames : []}
        existingWaveformNames={audioImport.request.destinationMode === 'existing' ? waveDataNames : []}
        onchooseworkspace={() => void audioImport.chooseWorkspace()}
        onchooselocal={transport.supportsClientUploads && audioFileInput
            ? () => audioImport.chooseLocal(audioFileInput)
            : undefined}
        ondestinationmode={(mode) => audioImport.setDestinationMode(mode)}
        ondestinationvolume={(partitionIndex, volumeName) =>
            void audioImport.setExistingVolume(partitionIndex, volumeName)}
        ondestinationpartition={(partitionIndex) => audioImport.setDestinationPartition(partitionIndex)}
        ondestinationname={(volumeName) => audioImport.setDestinationVolumeName(volumeName)}
        oncommit={(items, grouping, reviewedWarnings) => audioImport.commit(items, grouping, reviewedWarnings)}
        oncancel={() => (audioImport.request = null)}
    />
{/if}
{#if sequenceImport.request && pickerRequest?.parentDialog !== 'sequence-import' && directChoiceVisible('sequence-import', sequenceImport.request.files.length > 0)}
    <MidiImportDialog
        completion={sequenceImport.completion}
        {transport}
        files={sequenceImport.request.files}
        target={sequenceImport.destination()}
        destinationMode={sequenceImport.request.destinationMode}
        destinationPartitionIndex={sequenceImport.request.destinationPartitionIndex}
        destinationVolumeName={sequenceImport.request.destinationVolumeName}
        partitionOptions={sequenceImport.partitionOptions()}
        volumeOptions={sequenceImport.volumeOptions()}
        destinationBusy={sequenceImport.destinationBusy}
        existingSequenceNames={sequenceImport.existingSequenceNames()}
        onchooseworkspace={() => void sequenceImport.chooseWorkspace()}
        onchooselocal={transport.supportsClientUploads && sequenceFileInput
            ? () => sequenceImport.chooseLocal(sequenceFileInput)
            : undefined}
        ondestinationmode={(mode) => sequenceImport.setDestinationMode(mode)}
        ondestinationvolume={(partitionIndex, volumeName) =>
            void sequenceImport.setExistingVolume(partitionIndex, volumeName)}
        ondestinationpartition={(partitionIndex) => sequenceImport.setDestinationPartition(partitionIndex)}
        ondestinationname={(volumeName) => sequenceImport.setDestinationVolumeName(volumeName)}
        oncommit={(items, systemExclusivePolicy) => sequenceImport.commit(items, systemExclusivePolicy)}
        oncancel={() => (sequenceImport.request = null)}
    />
{/if}
{#if tx16wImport.request && pickerRequest?.parentDialog !== 'conversion-destination'}
    <Tx16wImportDialog
        completion={tx16wImport.completion}
        onrecover={() => void tx16wImport.recoverCompletion()}
        request={tx16wImport.request}
        destinations={tx16wImport.destinations()}
        ontarget={(target, typing) => void tx16wImport.selectTarget(target, typing)}
        onbrowse={() => void tx16wImport.browseNativeDestination()}
        onmode={(mode) => void tx16wImport.selectImportMode(mode)}
        onfidelity={(fidelity) => void tx16wImport.selectFidelity(fidelity)}
        onsources={(ids) => void tx16wImport.selectSources(ids)}
        onprepare={() => void tx16wImport.reprepare()}
        onadd={(files) => void tx16wImport.addFiles(files)}
        onremove={(memberId) => tx16wImport.removeMember(memberId)}
        onconfirm={() => void tx16wImport.commit()}
        oncancel={() => void tx16wImport.close()}
    />
{/if}
{#if mediaDrop.notice}
    <ImportUnavailableDialog
        title={mediaDrop.notice.title}
        message={mediaDrop.notice.message}
        onclose={() => mediaDrop.closeNotice()}
    />
{/if}
{#if mediaDrop.dragActive && !audioImport.request && !sequenceImport.request && !tx16wImport.request && !packageImport.request}
    <div class="media-drop-overlay" aria-hidden="true">
        <Icon name="upload" size={24} />
        {#if mediaDrop.dragKind === 'mixed'}
            <strong>Drop one media type at a time</strong>
            <span>Use one media type per drop</span>
        {:else if mediaDrop.dragKind === 'floppy'}
            <strong
                >{mediaDrop.dragTarget
                    ? `Import floppy into ${mediaDrop.dragTarget.volumeName}`
                    : 'Import floppy images'}</strong
            >
            <span>Floppy image or companion disk set (.img, .ima)</span>
        {:else if mediaDrop.dragKind === 'midi'}
            <strong
                >{mediaDrop.dragTarget
                    ? `Import MIDI into ${mediaDrop.dragTarget.volumeName}`
                    : 'Select a writable volume'}</strong
            >
            <span>Standard MIDI Files (.mid, .midi)</span>
        {:else if mediaDrop.dragKind === 'package'}
            <strong>Import package or A3K archive</strong>
            <span>Choose an existing volume or create a new one after dropping</span>
        {:else}
            <strong
                >{mediaDrop.dragTarget
                    ? `Import audio into ${mediaDrop.dragTarget.volumeName}`
                    : 'Choose a target volume after dropping'}</strong
            >
            <span>WAV, FLAC, and AIFF</span>
        {/if}
    </div>
{/if}
