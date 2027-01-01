import type { ImageSessionWorkflow } from '../../image-session/workflow.svelte';
import type { Tx16wImportWorkflow } from '../../import/tx16wWorkflow.svelte';
import type { DeviceWorkflow } from '../../physical-devices/workflow.svelte';
import { userFacingMessage } from '../../../lib/userFacingMessage';

export function sessionCapabilities(workflow: ImageSessionWorkflow) {
    return {
        objectDeletionAvailable: workflow.objectDeletionAvailable,
        waveDataCleanupAvailable: workflow.waveDataCleanupAvailable,
        programGenerationAvailable: workflow.programGenerationAvailable,
        programAssignmentCleanupAvailable: workflow.programAssignmentCleanupAvailable,
        packageImportAvailable: workflow.packageImportAvailable,
        packageExportAvailable: workflow.packageExportAvailable,
        volumePackageExportAvailable: workflow.volumePackageExportAvailable,
        volumeFloppyExportAvailable: workflow.volumeFloppyExportAvailable,
        audioExportAvailable: workflow.audioExportAvailable,
        sequenceExportAvailable: workflow.sequenceExportAvailable,
        mediaConversionAvailable: workflow.mediaConversionAvailable,
        allocationInspectionAvailable: workflow.allocationInspectionAvailable,
        samplerOrderingEnabled: workflow.imageFormat === 'sfs',
    };
}

export function checkRetainedDeviceOperations(
    physicalDevices: DeviceWorkflow | undefined,
    imageSession: ImageSessionWorkflow,
): void {
    if (!physicalDevices) return;
    void physicalDevices
        .checkStatus()
        .then(() => {
            const needsReview =
                physicalDevices.operations.some(
                    (op) =>
                        ['PREPARED', 'RECOVERY_REQUIRED'].includes(op.state) ||
                        (op.kind === 'WRITE_IMAGE' && op.state === 'WRITING'),
                ) || physicalDevices.uncertain.length > 0;
            if (needsReview) {
                imageSession.setStatus('Retained device operations require review. Open Device operation status.');
            }
        })
        .catch((error) => imageSession.setStatus(userFacingMessage(error)));
}

export function requestNativeDocumentConversion(
    imageSession: ImageSessionWorkflow,
    tx16wImport: Tx16wImportWorkflow,
): void {
    if (imageSession.sessionId !== null && imageSession.documentId) {
        void tx16wImport.requestNativeDocument(
            imageSession.sessionId,
            imageSession.documentId,
            imageSession.revision ?? 0,
            imageSession,
        );
    }
}
