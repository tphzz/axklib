interface ImageSessionDialogState {
    companionRequest: unknown;
}

interface MutationDialogState {
    volumeAction: unknown;
    placementRepairRequest: unknown;
    objectRenameRequest: unknown;
    sampleBankAssignmentRequest: unknown;
}

interface DeletionDialogState {
    objectRequest: unknown;
    cleanupRequest: unknown;
}

interface MediaDropDialogState {
    notice: unknown;
    dragActive: boolean;
}

interface RequestDialogState {
    request: unknown;
}

interface ExportDialogState {
    packageRequest: unknown;
    audioRequest: unknown;
    sequenceRequest: unknown;
}

interface AppDialogState {
    create: { visible: boolean };
    pickerRequest: unknown;
    imageSession: ImageSessionDialogState;
    settingsTab: 'general' | 'external-tools' | 'server' | null;
    mutation: MutationDialogState;
    packageImport: RequestDialogState;
    floppyImport?: RequestDialogState;
    packageBatchImport: RequestDialogState;
    exports: ExportDialogState;
    volumePackages: RequestDialogState;
    volumeFloppies: RequestDialogState;
    mediaExports: RequestDialogState;
    deletion: DeletionDialogState;
    programGeneration: RequestDialogState;
    programAssignmentCleanup: RequestDialogState;
    audioImport: RequestDialogState;
    sequenceImport: RequestDialogState;
    tx16wImport: RequestDialogState;
    convertWithMossImport?: RequestDialogState;
    convertWithMossExport?: RequestDialogState;
    mediaDrop: MediaDropDialogState;
}

export function hasOpenAppDialog(state: AppDialogState): boolean {
    return [
        state.imageSession.companionRequest,
        state.create.visible,
        state.settingsTab,
        state.mutation.volumeAction,
        state.mutation.placementRepairRequest,
        state.mutation.objectRenameRequest,
        state.mutation.sampleBankAssignmentRequest,
        state.packageImport.request,
        state.floppyImport?.request,
        state.packageBatchImport.request,
        state.exports.packageRequest,
        state.volumePackages.request,
        state.volumeFloppies.request,
        state.exports.audioRequest,
        state.exports.sequenceRequest,
        state.mediaExports.request,
        state.deletion.objectRequest,
        state.deletion.cleanupRequest,
        state.programGeneration.request,
        state.programAssignmentCleanup.request,
        state.audioImport.request,
        state.sequenceImport.request,
        state.tx16wImport.request,
        state.convertWithMossImport?.request,
        state.convertWithMossExport?.request,
        state.mediaDrop.notice,
        state.mediaDrop.dragActive,
    ].some(Boolean);
}
