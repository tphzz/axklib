import { assertNativeDocumentCurrent, documentTarget } from './httpNativeDocuments';
import type { components } from './generated/axklibApiV1';
import type { CapacityPolicy } from './importCapacity';
import type { FloppyPlanRequest, FloppyInputLocation } from './floppyImport';
import type { AxklibHttpApiClient } from './httpApiClient';
import type { HttpImageSessions } from './httpImageSessions';
import type { HttpJobController } from './httpJobController';
import { randomIdempotencyKey, serverFile, serverInput } from './httpTransportWire';
import type { FileLocation, InputFileLocation, PackageImportSourceLocation } from './storageLocations';
import type {
    ImageSessionAudioExportDestination,
    ImageSessionAudioExportInspection,
    ImageSessionAudioExportSelectionMode,
    ImageSessionExportRoot,
    ImageSessionPackageExportDestination,
    ImageSessionVolumePackageExportDestination,
    ImageSessionVolumePackageExportInspection,
    ImageSessionVolumePackageExportTarget,
    ImageSessionVolumeFloppyExportDestination,
    ImageSessionVolumeFloppyExportInspection,
    ImageSessionPackageImportPlan,
    ImageSessionPackageImportDestination,
    PackageProgramSlotAssignment,
    PackageRename,
    PackageOpaqueSequenceDecision,
    JobState,
    ImageSessionSequenceExportDestination,
    ImageSessionMediaConversionDestination,
    ImageSessionMediaConversionInspection,
    ImageSessionMediaConversionSelection,
    PackageImportDestination,
    PackageImportPlan,
    PackageInspection,
} from './transport';

export class HttpPackageOperations {
    private readonly planImageIds = new Map<string, string>();

    async startFloppyInspection(sources: FloppyInputLocation[]): Promise<JobState> {
        const job = await this.client.invoke<never>('images.floppy_import.inspect', {
            sources: sources.map((source) =>
                source.kind === 'server-directory' ? { directoryRef: source.reference } : serverInput(source),
            ),
        });
        if (!this.jobs.isJob(job)) throw new Error('Floppy inspection did not return a job');
        return this.jobs.map(job);
    }
    async releaseFloppyInspection(inspectionToken: string): Promise<void> {
        const result = await this.client.invoke('images.floppy_import.release', { inspectionToken });
        if (this.jobs.isJob(result)) throw new Error('Floppy inspection release unexpectedly returned a job');
    }
    async planFloppyImport(sessionId: number, request: FloppyPlanRequest): Promise<ImageSessionPackageImportPlan> {
        const session = this.imageSessions.get(sessionId);
        const result = await this.client.invoke<ImageSessionPackageImportPlan>('images.floppy_import.plan', {
            ...request,
            ...documentTarget(session),
            expectedRevision: session.revision,
        });
        if (this.jobs.isJob(result)) throw new Error('Floppy planning unexpectedly returned a job');
        if (result.planToken) this.planImageIds.set(result.planToken, session.remoteId);
        return result;
    }
    async startFloppyImport(planToken: string): Promise<JobState> {
        const trackedImageId = this.planImageIds.get(planToken);
        this.planImageIds.delete(planToken);
        const job = await this.client.invoke<never>(
            'images.floppy_import',
            { planToken },
            { idempotencyKey: randomIdempotencyKey(), trackedImageId },
        );
        if (!this.jobs.isJob(job)) throw new Error('Floppy import did not return a job');
        return this.jobs.map(job);
    }
    constructor(
        private readonly client: AxklibHttpApiClient,
        private readonly jobs: HttpJobController,
        private readonly imageSessions: HttpImageSessions,
    ) {}

    async inspect(source: InputFileLocation, verify: boolean): Promise<PackageInspection> {
        const result = await this.client.invoke<PackageInspection>(verify ? 'package.verify' : 'package.inspect', {
            package: serverInput(source),
        });
        if (this.jobs.isJob(result)) throw new Error('package inspection unexpectedly returned a job');
        return result;
    }

    async planImport(
        target: FileLocation,
        output: FileLocation,
        packages: InputFileLocation[],
        destinations: PackageImportDestination[],
        overwrite: boolean,
        policy?: CapacityPolicy,
    ): Promise<PackageImportPlan> {
        const result = await this.client.invoke<PackageImportPlan>('package.plan_import', {
            target: serverFile(target).reference,
            output: serverFile(output).reference,
            packages: packages.map((source) => serverInput(source)),
            destinations,
            renames: [],
            programSlotAssignments: [],
            overwrite,
            ...(policy ? { capacityPolicy: policy } : {}),
        });
        if (this.jobs.isJob(result)) throw new Error('package import planning unexpectedly returned a job');
        return result;
    }

    async startImport(planToken: string): Promise<JobState> {
        const job = await this.client.invoke<never>(
            'package.import',
            { planToken },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('package.import did not return a job');
        return this.jobs.map(job);
    }

    async planImageImport(
        sessionId: number,
        sources: PackageImportSourceLocation[],
        destination: ImageSessionPackageImportDestination,
        renames: PackageRename[] = [],
        programSlotAssignments: PackageProgramSlotAssignment[] = [],
        replacePlanToken?: string,
        opaqueSequenceDecisions: PackageOpaqueSequenceDecision[] = [],
        policy?: CapacityPolicy,
    ): Promise<ImageSessionPackageImportPlan> {
        const session = this.imageSessions.get(sessionId);
        if (replacePlanToken) this.planImageIds.delete(replacePlanToken);
        const result = await this.client.invoke<ImageSessionPackageImportPlan>('images.package_import.plan', {
            ...documentTarget(session),
            expectedRevision: session.revision,
            packages: sources.map((source) =>
                source.kind === 'staged-convert-with-moss'
                    ? { stagedConvertWithMossPackage: source.reference }
                    : serverInput(source),
            ),
            destination,
            renames,
            programSlotAssignments,
            opaqueSequenceDecisions,
            ...(policy ? { capacityPolicy: policy } : {}),
            ...(replacePlanToken ? { replacePlanToken } : {}),
        });
        if (this.jobs.isJob(result)) throw new Error('image package import planning unexpectedly returned a job');
        if (result.planToken) this.planImageIds.set(result.planToken, session.remoteId);
        return result;
    }

    async releaseImageImportPlan(planToken: string): Promise<void> {
        this.planImageIds.delete(planToken);
        const result = await this.client.invoke<{ released: true }>('images.package_import.release', { planToken });
        if (this.jobs.isJob(result)) throw new Error('image package plan release unexpectedly returned a job');
    }

    async startImageImport(planToken: string): Promise<JobState> {
        const trackedImageId = this.planImageIds.get(planToken);
        this.planImageIds.delete(planToken);
        const job = await this.client.invoke<never>(
            'images.package_import',
            { planToken },
            { idempotencyKey: randomIdempotencyKey(), trackedImageId },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.package_import did not return a job');
        return this.jobs.map(job);
    }

    async startImageExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        destination: ImageSessionPackageExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.package_export',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                roots,
                destination,
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.package_export did not return a job');
        return this.jobs.map(job);
    }

    async inspectVolumePackageExport(
        sessionId: number,
        scopeId: string,
    ): Promise<ImageSessionVolumePackageExportInspection> {
        const session = { ...this.imageSessions.get(sessionId) };
        const result = await this.client.invoke<ImageSessionVolumePackageExportInspection>(
            'images.volume_package_export.inspect',
            { ...documentTarget(session), expectedRevision: session.revision, scopeId },
        );
        assertNativeDocumentCurrent(this.imageSessions.get(sessionId), session);
        if (this.jobs.isJob(result)) {
            throw new Error('images.volume_package_export.inspect unexpectedly returned a job');
        }
        return result;
    }

    async startVolumePackageExport(
        sessionId: number,
        target: ImageSessionVolumePackageExportTarget,
        destination: ImageSessionVolumePackageExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        if (
            session.remoteId !== target.imageId ||
            session.documentId !== target.documentId ||
            session.revision !== target.expectedRevision
        ) {
            throw new Error('The export source changed. Retry to inspect it again.');
        }
        const job = await this.client.invoke<never>(
            'images.volume_package_export',
            { ...target, destination },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.volume_package_export did not return a job');
        return this.jobs.map(job);
    }

    async inspectVolumeFloppyExport(
        sessionId: number,
        scopeId: string,
    ): Promise<ImageSessionVolumeFloppyExportInspection> {
        const session = this.imageSessions.get(sessionId);
        const result = await this.client.invoke<ImageSessionVolumeFloppyExportInspection>(
            'images.volume_floppy_export.inspect',
            { ...documentTarget(session), expectedRevision: session.revision, scopeId },
        );
        if (this.jobs.isJob(result)) {
            throw new Error('images.volume_floppy_export.inspect unexpectedly returned a job');
        }
        return result;
    }

    async startVolumeFloppyExport(
        sessionId: number,
        scopeId: string,
        destination: ImageSessionVolumeFloppyExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.volume_floppy_export',
            { ...documentTarget(session), expectedRevision: session.revision, scopeId, destination },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.volume_floppy_export did not return a job');
        return this.jobs.map(job);
    }

    async inspectAudioExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        selectionMode: ImageSessionAudioExportSelectionMode,
    ): Promise<ImageSessionAudioExportInspection> {
        const session = this.imageSessions.get(sessionId);
        const result = await this.client.invoke<ImageSessionAudioExportInspection>('images.audio_export.inspect', {
            ...documentTarget(session),
            expectedRevision: session.revision,
            roots,
            selectionMode,
        });
        if (this.jobs.isJob(result)) throw new Error('images.audio_export.inspect unexpectedly returned a job');
        return result;
    }

    async startAudioExport(
        sessionId: number,
        roots: ImageSessionExportRoot[],
        selectionMode: ImageSessionAudioExportSelectionMode,
        format: 'SFZ' | 'WAV',
        destination: ImageSessionAudioExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.audio_export',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                roots,
                selectionMode,
                format,
                destination,
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.audio_export did not return a job');
        return this.jobs.map(job);
    }

    async startSequenceExport(
        sessionId: number,
        objectIds: string[],
        destination: ImageSessionSequenceExportDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.sequence_export',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                objectIds,
                destination,
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.sequence_export did not return a job');
        return this.jobs.map(job);
    }

    async inspectMediaConversion(
        sessionId: number,
        selection: ImageSessionMediaConversionSelection,
    ): Promise<ImageSessionMediaConversionInspection> {
        const session = this.imageSessions.get(sessionId);
        const result = await this.client.invoke<ImageSessionMediaConversionInspection>(
            'images.media_conversion.inspect',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                ...selection,
            },
        );
        if (this.jobs.isJob(result)) throw new Error('images.media_conversion.inspect unexpectedly returned a job');
        return result;
    }

    async startMediaConversion(
        sessionId: number,
        selection: ImageSessionMediaConversionSelection,
        destination: ImageSessionMediaConversionDestination,
    ): Promise<JobState> {
        const session = this.imageSessions.get(sessionId);
        const job = await this.client.invoke<never>(
            'images.media_conversion',
            {
                ...documentTarget(session),
                expectedRevision: session.revision,
                ...selection,
                destination,
            },
            { idempotencyKey: randomIdempotencyKey() },
        );
        if (!this.jobs.isJob(job)) throw new Error('images.media_conversion did not return a job');
        return this.jobs.map(job);
    }

    deleteRetained(download: components['schemas']['RetainedDownload']): Promise<void> {
        return this.client.deleteRetainedDownload(download.contentPath);
    }
}
