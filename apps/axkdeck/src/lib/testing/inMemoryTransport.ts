import type {
    AudioImportOptions,
    AllocationMapReference,
    AudioImportItem,
    VolumeImportDestination,
    AudioImportTarget,
    AudioSourceInfo,
    AudioImportCapabilities,
    AuditionBundleDescriptor,
    ClientDownload,
    CompanionSelection,
    ContentPage,
    HardDiskCreationProfile,
    HardDiskCreationProfileId,
    ImageTransport,
    ImageSessionPackageExportDestination,
    ImageSessionVolumePackageExportDestination,
    ImageSessionVolumePackageExportInspection,
    ImageSessionVolumePackageExportTarget,
    ImageSessionVolumeFloppyExportDestination,
    ImageSessionVolumeFloppyExportInspection,
    ImageSessionExportRoot,
    ImageSessionAudioExportDestination,
    ImageSessionAudioExportInspection,
    ImageSessionAudioExportSelectionMode,
    ImageSessionSequenceExportDestination,
    ImageSessionMediaConversionDestination,
    ImageSessionExtentLayoutRepairDestination,
    ImageSessionMediaConversionInspection,
    ImageSessionMediaConversionSelection,
    ImageSessionPackageImportDestination,
    ImageSessionPackageImportPlan,
    InputBinding,
    JobState,
    ObjectPage,
    ObjectPageFilter,
    ObjectDetail,
    ObjectDeletionInspection,
    ObjectRenameMutation,
    OpenedImage,
    PackageImportDestination,
    PackageImportPlan,
    PackageInspection,
    PackageOpaqueSequenceDecision,
    PackageProgramSlotAssignment,
    PackageRename,
    ProgramGenerationInspection,
    ProgramGenerationSelection,
    ProgramAssignmentCleanupInspection,
    ProgramAssignmentCleanupSelection,
    RetainedDownload,
    PartitionMutation,
    PlanSummary,
    PlacementRepairInspection,
    PlacementRepairScope,
    PreviewEnvelope,
    RelationshipPage,
    RelationshipPageFilter,
    SystemProgramContexts,
    SampleBankAssignment,
    SampleBankCreation,
    SequenceImportItem,
    SequenceSystemExclusivePolicy,
    MidiInspection,
    VolumeMutation,
    VolumeDeletionInspection,
    VolumeCapacityInspection,
    VolumeDeletionTarget,
    WaveDataOrphanInspection,
} from '../transport';
import type {
    ClientUploadLocation,
    DirectoryListing,
    DirectoryLocation,
    DirectoryRef,
    FileLocation,
    ImageLocation,
    FileRef,
    InputFileLocation,
    SandboxRoot,
    UploadKind,
} from '../storageLocations';
import type { ClientUploadSource } from '../clientUploadSource';

export interface InMemoryImageTransportOptions {
    storageMode?: ImageTransport['storageMode'];
    connectionMode?: ImageTransport['connectionMode'];
    supportsClientUploads?: boolean;
    opened: Omit<
        OpenedImage,
        | 'sessionId'
        | 'revision'
        | 'companionSources'
        | 'floppySet'
        | 'volumeMutationsAvailable'
        | 'partitionMutationsAvailable'
        | 'objectRenameAvailable'
        | 'objectDeletionAvailable'
        | 'waveDataCleanupAvailable'
        | 'programGenerationAvailable'
        | 'programAssignmentCleanupAvailable'
        | 'packageImportAvailable'
        | 'packageExportAvailable'
        | 'volumePackageExportAvailable'
        | 'volumeFloppyExportAvailable'
        | 'audioExportAvailable'
        | 'sequenceExportAvailable'
        | 'mediaConversionAvailable'
        | 'extentLayoutRepairAvailable'
        | 'allocationInspectionAvailable'
    > & {
        revision?: number;
        volumeMutationsAvailable?: boolean;
        partitionMutationsAvailable?: boolean;
        objectRenameAvailable?: boolean;
        objectDeletionAvailable?: boolean;
        waveDataCleanupAvailable?: boolean;
        programGenerationAvailable?: boolean;
        programAssignmentCleanupAvailable?: boolean;
        packageImportAvailable?: boolean;
        packageExportAvailable?: boolean;
        volumePackageExportAvailable?: boolean;
        volumeFloppyExportAvailable?: boolean;
        audioExportAvailable?: boolean;
        sequenceExportAvailable?: boolean;
        mediaConversionAvailable?: boolean;
        extentLayoutRepairAvailable?: boolean;
        allocationInspectionAvailable?: boolean;
        companionSources?: ImageLocation[];
        floppySet?: OpenedImage['floppySet'];
    };
    preview?: PreviewEnvelope;
    onClose?: (sessionId: number) => void;
    operations?: Partial<ImageTransport>;
}

export class InMemoryImageTransport implements ImageTransport {
    audioIdentity(sessionId: number): ReturnType<ImageTransport['audioIdentity']> {
        const configured = this.options.operations?.audioIdentity;
        if (configured) return configured(sessionId);
        if (this.options.preview) {
            const { imageId, documentId, revision } = this.options.preview;
            return { imageId, documentId, revision };
        }
        throw this.unsupported('audioIdentity');
    }
    selectDocument(
        sessionId: number,
        documentId: string | null | undefined,
        sourceMemberId?: string,
    ): Promise<OpenedImage> {
        return this.invoke('selectDocument', [sessionId, documentId, sourceMemberId]);
    }
    resolveDocuments(sessionId: number, selectedFormats: string[]): Promise<OpenedImage> {
        return this.invoke('resolveDocuments', [sessionId, selectedFormats]);
    }
    nativeContent(sessionId: number): ReturnType<ImageTransport['nativeContent']> {
        return this.invoke('nativeContent', [sessionId]);
    }
    nativeObjects(sessionId: number): ReturnType<ImageTransport['nativeObjects']> {
        return this.invoke('nativeObjects', [sessionId]);
    }
    nativeRelationships(sessionId: number): ReturnType<ImageTransport['nativeRelationships']> {
        return this.invoke('nativeRelationships', [sessionId]);
    }
    nativeObjectDetail(sessionId: number, objectId: string): ReturnType<ImageTransport['nativeObjectDetail']> {
        return this.invoke('nativeObjectDetail', [sessionId, objectId]);
    }
    inspectImportCapacity(
        sessionId: number,
        request: import('../importCapacity').CapacityImport,
        policy: import('../importCapacity').CapacityPolicy,
    ): Promise<import('../importCapacity').CapacityAdmission> {
        return this.invoke('inspectImportCapacity', [sessionId, request, policy]);
    }
    startFloppyInspection(sources: import('../floppyImport').FloppyInputLocation[]): Promise<JobState> {
        return this.invoke('startFloppyInspection', [sources]);
    }
    releaseFloppyInspection(token: string): Promise<void> {
        return this.invoke('releaseFloppyInspection', [token]);
    }
    planFloppyImport(
        sessionId: number,
        request: import('../floppyImport').FloppyPlanRequest,
    ): Promise<ImageSessionPackageImportPlan> {
        return this.invoke('planFloppyImport', [sessionId, request]);
    }
    startFloppyImport(token: string): Promise<JobState> {
        return this.invoke('startFloppyImport', [token]);
    }
    inspectFilesystemExport(
        sessionId: number,
        expectedRevision: number,
        entryIds: string[],
        layout: import('../filesystemExport').FilesystemExportLayout = 'SELECTED_ENTRIES',
    ): Promise<import('../filesystemExport').FilesystemExportInspection> {
        return this.invoke('inspectFilesystemExport', [sessionId, expectedRevision, entryIds, layout]);
    }
    startFilesystemExport(
        sessionId: number,
        expectedRevision: number,
        entryIds: string[],
        destination: import('../filesystemExport').FilesystemExportDestination,
        layout: import('../filesystemExport').FilesystemExportLayout = 'SELECTED_ENTRIES',
    ): Promise<JobState> {
        return this.invoke('startFilesystemExport', [sessionId, expectedRevision, entryIds, destination, layout]);
    }
    filesystem(
        sessionId: number,
        query?: import('../filesystem').FilesystemQuery,
    ): Promise<import('../filesystem').FilesystemPage> {
        if (this.options.operations?.filesystem) return this.invoke('filesystem', [sessionId, query]);
        return Promise.resolve({
            revision: this.options.opened.revision ?? 1,
            available: false,
            filesystemName: '',
            deviceView: 'a-series',
            items: [],
            totalCount: 0,
            rootCapabilities: [],
        });
    }
    startFilesystemImportInspection(
        sessionId: number,
        expectedRevision: number,
        parentEntryId: string,
        entries: import('../filesystem').FilesystemImportEntry[],
    ): Promise<JobState> {
        return this.invoke('startFilesystemImportInspection', [sessionId, expectedRevision, parentEntryId, entries]);
    }
    startFilesystemInputInspection(inputs: InputFileLocation[]): Promise<JobState> {
        return this.invoke('startFilesystemInputInspection', [inputs]);
    }
    startFilesystemImageInspection(source: InputFileLocation): Promise<JobState> {
        return this.invoke('startFilesystemImageInspection', [source]);
    }
    releaseFilesystemImageInspection(token: string): Promise<void> {
        return this.invoke('releaseFilesystemImageInspection', [token]);
    }
    startSu700Import(request: import('../su700Import').Su700Request): Promise<JobState> {
        return this.invoke('startSu700Import', [request]);
    }
    startFilesystemEdits(
        sessionId: number,
        expectedRevision: number,
        edits: import('../filesystem').FilesystemEdit[],
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<JobState> {
        return this.invoke('startFilesystemEdits', [sessionId, expectedRevision, edits, policy]);
    }
    readonly storageMode: ImageTransport['storageMode'];
    readonly connectionMode: ImageTransport['connectionMode'];
    readonly supportsClientUploads: boolean;
    readonly calls: string[] = [];
    private nextSessionId = 1;

    constructor(private readonly options: InMemoryImageTransportOptions) {
        this.storageMode = options.storageMode ?? 'server';
        this.connectionMode = options.connectionMode ?? 'remote';
        this.supportsClientUploads = options.supportsClientUploads ?? false;
    }

    sandboxRoots(): Promise<SandboxRoot[]> {
        return this.invoke('sandboxRoots', []);
    }

    sandboxDirectory(directory: DirectoryRef, cursor?: string): Promise<DirectoryListing> {
        return this.invoke('sandboxDirectory', [directory, cursor]);
    }

    inspectSandboxMediaSource(directory: DirectoryRef): Promise<'DIRECTORY' | null> {
        return this.invoke('inspectSandboxMediaSource', [directory]);
    }

    createSandboxDirectory(parent: DirectoryRef, name: string): Promise<void> {
        return this.invoke('createSandboxDirectory', [parent, name]);
    }

    renameSandboxEntry(entry: FileRef, name: string): Promise<void> {
        return this.invoke('renameSandboxEntry', [entry, name]);
    }

    deleteSandboxEntry(entry: FileRef): Promise<void> {
        return this.invoke('deleteSandboxEntry', [entry]);
    }

    async openImage(source: ImageLocation[]): Promise<OpenedImage> {
        this.calls.push('openImage');
        const configured = this.options.operations?.openImage;
        if (configured) return configured(source);
        return {
            ...this.options.opened,
            sessionId: this.nextSessionId++,
            revision: this.options.opened.revision ?? 1,
            companionSources: this.options.opened.companionSources ?? [],
            floppySet: this.options.opened.floppySet ?? null,
            volumeMutationsAvailable: this.options.opened.volumeMutationsAvailable ?? false,
            partitionMutationsAvailable: this.options.opened.partitionMutationsAvailable ?? false,
            objectRenameAvailable: this.options.opened.objectRenameAvailable ?? false,
            objectDeletionAvailable: this.options.opened.objectDeletionAvailable ?? false,
            waveDataCleanupAvailable: this.options.opened.waveDataCleanupAvailable ?? false,
            programGenerationAvailable: this.options.opened.programGenerationAvailable ?? false,
            programAssignmentCleanupAvailable: this.options.opened.programAssignmentCleanupAvailable ?? false,
            packageImportAvailable: this.options.opened.packageImportAvailable ?? false,
            packageExportAvailable: this.options.opened.packageExportAvailable ?? false,
            volumePackageExportAvailable: this.options.opened.volumePackageExportAvailable ?? false,
            volumeFloppyExportAvailable: this.options.opened.volumeFloppyExportAvailable ?? false,
            audioExportAvailable: this.options.opened.audioExportAvailable ?? false,
            sequenceExportAvailable: this.options.opened.sequenceExportAvailable ?? false,
            mediaConversionAvailable: this.options.opened.mediaConversionAvailable ?? false,
            extentLayoutRepairAvailable: this.options.opened.extentLayoutRepairAvailable ?? false,
            allocationInspectionAvailable: this.options.opened.allocationInspectionAvailable ?? false,
        };
    }

    async refreshImage(sessionId: number): Promise<OpenedImage> {
        this.calls.push('refreshImage');
        const configured = this.options.operations?.refreshImage;
        if (configured) return configured(sessionId);
        return {
            ...this.options.opened,
            sessionId,
            revision: this.options.opened.revision ?? 1,
            companionSources: this.options.opened.companionSources ?? [],
            floppySet: this.options.opened.floppySet ?? null,
            volumeMutationsAvailable: this.options.opened.volumeMutationsAvailable ?? false,
            partitionMutationsAvailable: this.options.opened.partitionMutationsAvailable ?? false,
            objectRenameAvailable: this.options.opened.objectRenameAvailable ?? false,
            objectDeletionAvailable: this.options.opened.objectDeletionAvailable ?? false,
            waveDataCleanupAvailable: this.options.opened.waveDataCleanupAvailable ?? false,
            programGenerationAvailable: this.options.opened.programGenerationAvailable ?? false,
            programAssignmentCleanupAvailable: this.options.opened.programAssignmentCleanupAvailable ?? false,
            packageImportAvailable: this.options.opened.packageImportAvailable ?? false,
            packageExportAvailable: this.options.opened.packageExportAvailable ?? false,
            volumePackageExportAvailable: this.options.opened.volumePackageExportAvailable ?? false,
            volumeFloppyExportAvailable: this.options.opened.volumeFloppyExportAvailable ?? false,
            audioExportAvailable: this.options.opened.audioExportAvailable ?? false,
            sequenceExportAvailable: this.options.opened.sequenceExportAvailable ?? false,
            mediaConversionAvailable: this.options.opened.mediaConversionAvailable ?? false,
            extentLayoutRepairAvailable: this.options.opened.extentLayoutRepairAvailable ?? false,
            allocationInspectionAvailable: this.options.opened.allocationInspectionAvailable ?? false,
        };
    }

    async keepImageAlive(sessionId: number): Promise<void> {
        this.calls.push('keepImageAlive');
        await this.options.operations?.keepImageAlive?.(sessionId);
    }

    attachCompanions(sessionId: number, selection: CompanionSelection): Promise<OpenedImage> {
        return this.invoke('attachCompanions', [sessionId, selection]);
    }

    contentChildren(sessionId: number, parentId: string, offset: number, limit: number): Promise<ContentPage> {
        return this.invoke('contentChildren', [sessionId, parentId, offset, limit]);
    }

    validationIssues(sessionId: number): ReturnType<ImageTransport['validationIssues']> {
        return this.invoke('validationIssues', [sessionId]);
    }

    objectPage(sessionId: number, offset: number, limit: number, filter?: ObjectPageFilter): Promise<ObjectPage> {
        return this.invoke('objectPage', [sessionId, offset, limit, filter]);
    }

    objectDetail(sessionId: number, objectId: string): Promise<ObjectDetail> {
        return this.invoke('objectDetail', [sessionId, objectId]);
    }

    relationshipPage(
        sessionId: number,
        offset: number,
        limit: number,
        filter?: RelationshipPageFilter,
    ): Promise<RelationshipPage> {
        return this.invoke('relationshipPage', [sessionId, offset, limit, filter]);
    }

    systemProgramContexts(sessionId: number, partitionIndex: number): Promise<SystemProgramContexts> {
        return this.invoke('systemProgramContexts', [sessionId, partitionIndex]);
    }

    allocationMapReference(sessionId: number): Promise<AllocationMapReference> {
        return Promise.resolve({
            imageId: `in-memory-${sessionId}`,
            sourceMemberId: 'source-1',
            revision: this.options.opened.revision ?? 1,
        });
    }

    async closeImage(sessionId: number): Promise<void> {
        this.calls.push('closeImage');
        const configured = this.options.operations?.closeImage;
        if (configured) return configured(sessionId);
        this.options.onClose?.(sessionId);
    }

    startVolumeMutations(sessionId: number, mutations: VolumeMutation[]): Promise<JobState> {
        return this.invoke('startVolumeMutations', [sessionId, mutations]);
    }

    startPartitionMutation(sessionId: number, mutation: PartitionMutation): Promise<JobState> {
        return this.invoke('startPartitionMutation', [sessionId, mutation]);
    }

    startObjectRename(sessionId: number, mutation: ObjectRenameMutation): Promise<JobState> {
        return this.invoke('startObjectRename', [sessionId, mutation]);
    }

    programEditorCatalog(): Promise<import('../objectEditing').ProgramEditorCatalog> {
        return this.invoke('programEditorCatalog', []);
    }

    startObjectParameterEdit(
        sessionId: number,
        edit: import('../objectEditing').ObjectParameterEdit,
    ): Promise<JobState> {
        return this.invoke('startObjectParameterEdit', [sessionId, edit]);
    }
    startSampleDuplication(
        sessionId: number,
        edit: import('../objectEditing').SampleDuplicationRequest,
    ): Promise<JobState> {
        return this.invoke('startSampleDuplication', [sessionId, edit]);
    }
    startObjectFormatConversion(
        sessionId: number,
        edit: import('../objectEditing').ObjectFormatConversionRequest,
    ): Promise<JobState> {
        return this.invoke('startObjectFormatConversion', [sessionId, edit]);
    }

    inspectVolumeDeletion(sessionId: number, targets: VolumeDeletionTarget[]): Promise<VolumeDeletionInspection> {
        return this.invoke('inspectVolumeDeletion', [sessionId, targets]);
    }
    inspectVolumeCapacity(sessionId: number, contentScopeId: string): Promise<VolumeCapacityInspection> {
        return this.invoke('inspectVolumeCapacity', [sessionId, contentScopeId]);
    }

    inspectPlacement(
        sessionId: number,
        scope: PlacementRepairScope,
        recoveryVolumeName?: string,
    ): Promise<PlacementRepairInspection> {
        return this.invoke('inspectPlacement', [sessionId, scope, recoveryVolumeName]);
    }

    startPlacementRepair(
        sessionId: number,
        scope: PlacementRepairScope,
        recoveryVolumeName?: string,
    ): Promise<JobState> {
        return this.invoke('startPlacementRepair', [sessionId, scope, recoveryVolumeName]);
    }

    inspectObjectDeletion(
        sessionId: number,
        targetObjectIds: string[],
        referrerObjectIds: string[],
        cleanupObjectIds: string[],
    ): Promise<ObjectDeletionInspection> {
        return this.invoke('inspectObjectDeletion', [sessionId, targetObjectIds, referrerObjectIds, cleanupObjectIds]);
    }

    inspectWaveDataOrphans(sessionId: number, contentScopeId: string): Promise<WaveDataOrphanInspection> {
        return this.invoke('inspectWaveDataOrphans', [sessionId, contentScopeId]);
    }

    startObjectDeletion(
        sessionId: number,
        targetObjectIds: string[],
        referrerObjectIds: string[],
        cleanupObjectIds: string[],
    ): Promise<JobState> {
        return this.invoke('startObjectDeletion', [sessionId, targetObjectIds, referrerObjectIds, cleanupObjectIds]);
    }

    inspectProgramGeneration(sessionId: number, contentScopeId: string): Promise<ProgramGenerationInspection> {
        return this.invoke('inspectProgramGeneration', [sessionId, contentScopeId]);
    }

    startProgramGeneration(
        sessionId: number,
        contentScopeId: string,
        programs: ProgramGenerationSelection[],
    ): Promise<JobState> {
        return this.invoke('startProgramGeneration', [sessionId, contentScopeId, programs]);
    }

    inspectProgramAssignmentCleanup(
        sessionId: number,
        contentScopeId: string,
    ): Promise<ProgramAssignmentCleanupInspection> {
        return this.invoke('inspectProgramAssignmentCleanup', [sessionId, contentScopeId]);
    }

    startProgramAssignmentCleanup(
        sessionId: number,
        contentScopeId: string,
        assignments: ProgramAssignmentCleanupSelection[],
    ): Promise<JobState> {
        return this.invoke('startProgramAssignmentCleanup', [sessionId, contentScopeId, assignments]);
    }

    async preview(
        sessionId: number,
        objectKey: string,
        binCount: number,
        options: import('../audioReadOptions').PreviewReadOptions,
    ): Promise<PreviewEnvelope> {
        this.calls.push('preview');
        const configured = this.options.operations?.preview;
        if (configured) return configured(sessionId, objectKey, binCount, options);
        if (this.options.preview) return this.options.preview;
        throw this.unsupported('preview');
    }

    prepareAuditionBundle(
        sessionId: number,
        objectKeys: readonly string[],
        options: import('../audioReadOptions').AuditionReadOptions,
    ): Promise<AuditionBundleDescriptor> {
        return this.invoke('prepareAuditionBundle', [sessionId, objectKeys, options]);
    }

    readAuditionContent(
        auditionId: string,
        contentSizeBytes: number,
        options: import('../audioReadOptions').AuditionContentOptions,
    ): Promise<ArrayBuffer> {
        return this.invoke('readAuditionContent', [auditionId, contentSizeBytes, options]);
    }

    deleteAudition(auditionId: string): Promise<void> {
        return this.invoke('deleteAudition', [auditionId]);
    }

    uploadClientFile(
        file: ClientUploadSource,
        kind: UploadKind,
        onProgress?: (sent: number, total: number) => void,
        signal?: AbortSignal,
    ): Promise<ClientUploadLocation> {
        return this.invoke('uploadClientFile', [file, kind, onProgress, signal]);
    }

    releaseClientUpload(source: ClientUploadLocation): Promise<void> {
        return this.invoke('releaseClientUpload', [source]);
    }

    audioImportCapabilities(): Promise<AudioImportCapabilities> {
        return this.invoke('audioImportCapabilities', []);
    }

    inspectAudio(source: InputFileLocation, targetSampleRate?: number): Promise<AudioSourceInfo> {
        return this.invoke('inspectAudio', [source, targetSampleRate]);
    }

    inspectMidi(source: InputFileLocation): Promise<MidiInspection> {
        return this.invoke('inspectMidi', [source]);
    }

    resolveCompanionSources: ImageTransport['resolveCompanionSources'] = (...args) =>
        this.invoke('resolveCompanionSources', args);
    conversionProfiles: ImageTransport['conversionProfiles'] = (...args) => this.invoke('conversionProfiles', args);
    inspectConversion: ImageTransport['inspectConversion'] = (...args) => this.invoke('inspectConversion', args);
    readConversionDownload: ImageTransport['readConversionDownload'] = (...args) =>
        this.invoke('readConversionDownload', args);
    prepareConversion: ImageTransport['prepareConversion'] = (...args) => this.invoke('prepareConversion', args);
    conversionPlan: ImageTransport['conversionPlan'] = (...args) => this.invoke('conversionPlan', args);
    releaseConversion: ImageTransport['releaseConversion'] = (...args) => this.invoke('releaseConversion', args);
    executeConversion: ImageTransport['executeConversion'] = (...args) => this.invoke('executeConversion', args);
    conversionExecution: ImageTransport['conversionExecution'] = (...args) => this.invoke('conversionExecution', args);

    startAudioImport(
        sessionId: number,
        target: VolumeImportDestination,
        items: AudioImportItem[],
        options: AudioImportOptions,
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<JobState> {
        return this.invoke('startAudioImport', [sessionId, target, items, options, policy]);
    }

    startSampleBankCreation(
        sessionId: number,
        creation: SampleBankCreation,
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<JobState> {
        return this.invoke(
            'startSampleBankCreation',
            policy === undefined ? [sessionId, creation] : [sessionId, creation, policy],
        );
    }

    startSampleBankAssignment(
        sessionId: number,
        assignment: SampleBankAssignment,
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<JobState> {
        return this.invoke(
            'startSampleBankAssignment',
            policy === undefined ? [sessionId, assignment] : [sessionId, assignment, policy],
        );
    }

    startSequenceImport(
        sessionId: number,
        target: VolumeImportDestination,
        items: SequenceImportItem[],
        systemExclusivePolicy: SequenceSystemExclusivePolicy,
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<JobState> {
        return this.invoke('startSequenceImport', [sessionId, target, items, systemExclusivePolicy, policy]);
    }

    startImageSequenceExport(
        sessionId: number,
        objectIds: string[],
        destination: ImageSessionSequenceExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImageSequenceExport', [sessionId, objectIds, destination]);
    }

    inspectImageMediaConversion(
        sessionId: number,
        selection: ImageSessionMediaConversionSelection,
    ): Promise<ImageSessionMediaConversionInspection> {
        return this.invoke('inspectImageMediaConversion', [sessionId, selection]);
    }

    startImageMediaConversion(
        sessionId: number,
        selection: ImageSessionMediaConversionSelection,
        destination: ImageSessionMediaConversionDestination,
    ): Promise<JobState> {
        return this.invoke('startImageMediaConversion', [sessionId, selection, destination]);
    }

    startExtentLayoutRepair(
        sessionId: number,
        destination: ImageSessionExtentLayoutRepairDestination,
    ): Promise<JobState> {
        return this.invoke('startExtentLayoutRepair', [sessionId, destination]);
    }

    downloadFile(source: FileLocation): Promise<ClientDownload> {
        return this.invoke('downloadFile', [source]);
    }

    downloadDirectory(source: DirectoryLocation): Promise<ClientDownload> {
        return this.invoke('downloadDirectory', [source]);
    }

    inspectPackage(source: InputFileLocation, verify: boolean): Promise<PackageInspection> {
        return this.invoke('inspectPackage', [source, verify]);
    }

    planPackageImport(
        target: FileLocation,
        output: FileLocation,
        packages: InputFileLocation[],
        destinations: PackageImportDestination[],
        overwrite: boolean,
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<PackageImportPlan> {
        return this.invoke('planPackageImport', [target, output, packages, destinations, overwrite, policy]);
    }

    startPackageImport(planToken: string): Promise<JobState> {
        return this.invoke('startPackageImport', [planToken]);
    }

    planImagePackageImport(
        sessionId: number,
        sources: import('../storageLocations').PackageImportSourceLocation[],
        destination: ImageSessionPackageImportDestination,
        renames?: PackageRename[],
        programSlotAssignments?: PackageProgramSlotAssignment[],
        replacePlanToken?: string,
        opaqueSequenceDecisions?: PackageOpaqueSequenceDecision[],
        policy?: import('../importCapacity').CapacityPolicy,
    ): Promise<ImageSessionPackageImportPlan> {
        return this.invoke('planImagePackageImport', [
            sessionId,
            sources,
            destination,
            renames,
            programSlotAssignments,
            replacePlanToken,
            opaqueSequenceDecisions,
            policy,
        ]);
    }

    releaseImagePackageImportPlan(planToken: string): Promise<void> {
        return this.invoke('releaseImagePackageImportPlan', [planToken]);
    }

    startImagePackageImport(planToken: string): Promise<JobState> {
        return this.invoke('startImagePackageImport', [planToken]);
    }

    startImagePackageExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        destination: ImageSessionPackageExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImagePackageExport', [sessionId, roots, destination]);
    }

    inspectImageVolumePackageExport(
        sessionId: number,
        scopeId: string,
    ): Promise<ImageSessionVolumePackageExportInspection> {
        return this.invoke('inspectImageVolumePackageExport', [sessionId, scopeId]);
    }

    startImageVolumePackageExport(
        sessionId: number,
        target: ImageSessionVolumePackageExportTarget,
        destination: ImageSessionVolumePackageExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImageVolumePackageExport', [sessionId, target, destination]);
    }

    inspectImageVolumeFloppyExport(
        sessionId: number,
        scopeId: string,
    ): Promise<ImageSessionVolumeFloppyExportInspection> {
        return this.invoke('inspectImageVolumeFloppyExport', [sessionId, scopeId]);
    }

    startImageVolumeFloppyExport(
        sessionId: number,
        scopeId: string,
        destination: ImageSessionVolumeFloppyExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImageVolumeFloppyExport', [sessionId, scopeId, destination]);
    }

    inspectImageAudioExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        selectionMode: ImageSessionAudioExportSelectionMode,
    ): Promise<ImageSessionAudioExportInspection> {
        return this.invoke('inspectImageAudioExport', [sessionId, roots, selectionMode]);
    }

    startImageAudioExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        selectionMode: ImageSessionAudioExportSelectionMode,
        format: 'SFZ' | 'WAV',
        destination: ImageSessionAudioExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImageAudioExport', [sessionId, roots, selectionMode, format, destination]);
    }

    deleteRetainedPackage(download: RetainedDownload): Promise<void> {
        return this.invoke('deleteRetainedPackage', [download]);
    }

    hardDiskCreationProfiles(): Promise<HardDiskCreationProfile[]> {
        return this.invoke('hardDiskCreationProfiles', []);
    }

    planHardDiskCreation(
        profileId: HardDiskCreationProfileId,
        partitionCount: number,
        output: FileLocation,
    ): Promise<PlanSummary> {
        return this.invoke('planHardDiskCreation', [profileId, partitionCount, output]);
    }

    startHardDiskCreation(planToken: string): Promise<JobState> {
        return this.invoke('startHardDiskCreation', [planToken]);
    }

    planFloppyCreation(output: FileLocation): Promise<PlanSummary> {
        return this.invoke('planFloppyCreation', [output]);
    }

    startFloppyCreation(planToken: string): Promise<JobState> {
        return this.invoke('startFloppyCreation', [planToken]);
    }

    planCreate(
        manifest: InputFileLocation,
        output: FileLocation,
        overwrite: boolean,
        inputBindings?: InputBinding[],
    ): Promise<PlanSummary> {
        return this.invoke('planCreate', [manifest, output, overwrite, inputBindings]);
    }

    planAlter(
        source: FileLocation,
        manifest: InputFileLocation,
        output: FileLocation,
        overwrite: boolean,
        inputBindings?: InputBinding[],
    ): Promise<PlanSummary> {
        return this.invoke('planAlter', [source, manifest, output, overwrite, inputBindings]);
    }

    startCreate(
        manifest: InputFileLocation,
        output: FileLocation,
        overwrite: boolean,
        inputBindings?: InputBinding[],
    ): Promise<JobState> {
        return this.invoke('startCreate', [manifest, output, overwrite, inputBindings]);
    }

    startAlter(
        source: FileLocation,
        manifest: InputFileLocation,
        output: FileLocation,
        inputBindings?: InputBinding[],
    ): Promise<JobState> {
        return this.invoke('startAlter', [source, manifest, output, inputBindings]);
    }

    startExport(
        sessionId: number,
        outputDirectory: DirectoryLocation,
        overwrite: boolean,
        includeSfz: boolean,
    ): Promise<JobState> {
        return this.invoke('startExport', [sessionId, outputDirectory, overwrite, includeSfz]);
    }

    jobStatus(jobId: number): Promise<JobState> {
        return this.invoke('jobStatus', [jobId]);
    }

    waitForJob(jobId: number, onUpdate: (job: JobState) => void): Promise<JobState> {
        return this.invoke('waitForJob', [jobId, onUpdate]);
    }

    cancelJob(jobId?: number): Promise<void> {
        return this.invoke('cancelJob', [jobId]);
    }

    convertWithMossSettings() {
        return this.invoke<import('../convertWithMoss').ConvertWithMossSettings>('convertWithMossSettings', []);
    }

    updateConvertWithMossSettings(input: import('../convertWithMoss').ConvertWithMossSettingsUpdateRequest) {
        return this.invoke<import('../convertWithMoss').ConvertWithMossSettings>('updateConvertWithMossSettings', [
            input,
        ]);
    }

    refreshConvertWithMossSettings() {
        return this.invoke<import('../convertWithMoss').ConvertWithMossSettings>('refreshConvertWithMossSettings', []);
    }

    startConvertWithMossImport(request: import('../convertWithMoss').ConvertWithMossImportRequest) {
        return this.invoke<JobState>('startConvertWithMossImport', [request]);
    }

    releaseConvertWithMossStagedImport(stagedImportId: string): Promise<void> {
        return this.invoke('releaseConvertWithMossStagedImport', [stagedImportId]);
    }

    startImageConvertWithMossExport(
        sessionId: number,
        destinationFormat: string,
        roots: import('../convertWithMoss').ImageSessionConvertWithMossExportRoot[],
        destination: import('../convertWithMoss').ConvertWithMossExportDestination,
    ): Promise<JobState> {
        return this.invoke('startImageConvertWithMossExport', [sessionId, destinationFormat, roots, destination]);
    }

    adoptServerJob(serverJobId: string, operationId: string): JobState {
        const operation = this.options.operations?.adoptServerJob;
        if (typeof operation === 'function') return operation(serverJobId, operationId);
        return { jobId: 1, serverJobId, kind: operationId, status: 'queued' };
    }

    private invoke<Result>(name: keyof ImageTransport, arguments_: unknown[]): Promise<Result> {
        this.calls.push(String(name));
        const operation = this.options.operations?.[name];
        if (typeof operation !== 'function') return Promise.reject(this.unsupported(String(name)));
        return Reflect.apply(operation, this.options.operations, arguments_) as Promise<Result>;
    }

    private unsupported(operation: string): Error {
        return new Error(`${operation} is not configured`);
    }
}
