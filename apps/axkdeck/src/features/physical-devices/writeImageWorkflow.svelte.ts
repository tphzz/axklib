import type { DeviceService } from '../../lib/httpDevices';
import type {
    DeviceWriteImageInspection,
    DeviceWriteImagePlan,
    DeviceWriteImageResult,
} from '../../lib/httpDeviceImaging';
import { selectLocalDeviceWriteSource } from '../../lib/nativeDeviceImaging';
import { definiteDeviceRefusal } from '../../lib/httpErrors';
import { randomIdempotencyKey } from '../../lib/httpTransportWire';
import type { FileLocation } from '../../lib/storageLocations';
import type { JobState } from '../../lib/transport';
import { userFacingMessage } from '../../lib/userFacingMessage';
import { formatDeviceDisplayName } from '../dialogs/deviceDisplayName';
import type { PickerController } from '../dialogs/picker';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import { DeviceTargetSelection, type DeviceTargetTab } from './deviceTargetSelection.svelte';

export type WriteImagePhase =
    | 'setup'
    | 'inspecting'
    | 'planning'
    | 'confirming'
    | 'submitting'
    | 'writing'
    | 'verifying'
    | 'cancelling'
    | 'unconfirmed'
    | 'checking'
    | 'complete'
    | 'cancelled_partial'
    | 'error'
    | 'opening';

export class DeviceWriteImageWorkflow {
    readonly selection: DeviceTargetSelection;
    visible = $state(false);
    phase = $state<WriteImagePhase>('setup');
    writesSupported = $state(true);
    writesUnavailableReason = $state('');
    sourceKind = $state<'workspace' | 'computer'>('workspace');
    workspaceSource = $state<FileLocation | null>(null);
    localSourceCandidateId = $state('');
    localSourceDisplayPath = $state('');
    localSourceDisplayName = $state('');
    localSourceSizeBytes = $state(0);
    inspection = $state<DeviceWriteImageInspection | null>(null);
    plan = $state<DeviceWriteImagePlan | null>(null);
    verifyReadback = $state(true);
    exclusiveUseAcknowledged = $state(false);
    dataLossAcknowledged = $state(false);
    nonJournaledAcknowledged = $state(false);
    confirmationText = $state('');
    operationId = $state('');
    jobId = $state<number | null>(null);
    phaseLabel = $state('Writing raw image…');
    completedBytes = $state(0);
    totalBytes = $state(0);
    startedAtMs = $state(0);
    partialBytesWritten = $state(0);
    result = $state<DeviceWriteImageResult | null>(null);
    error = $state('');
    status = $state('');
    copiedSha = $state(false);

    constructor(
        private readonly service: DeviceService,
        private readonly images: ImageSessionWorkflow,
        private readonly picker?: PickerController,
    ) {
        this.selection = new DeviceTargetSelection(service, () => {
            this.invalidateReview();
        });
    }

    get imaging() {
        return this.service.imaging;
    }

    get openDeviceActive(): boolean {
        return this.images.activeLocation?.kind === 'device';
    }

    get hasSource(): boolean {
        return this.sourceKind === 'workspace'
            ? Boolean(this.workspaceSource)
            : Boolean(this.localSourceCandidateId && this.localSourceDisplayPath);
    }

    get sourceDisplayPath(): string {
        return this.sourceKind === 'workspace'
            ? (this.workspaceSource?.displayName ?? '')
            : this.localSourceDisplayPath;
    }

    get busy(): boolean {
        return (
            this.selection.busy ||
            this.phase === 'inspecting' ||
            this.phase === 'planning' ||
            this.phase === 'submitting' ||
            this.phase === 'writing' ||
            this.phase === 'verifying' ||
            this.phase === 'cancelling' ||
            this.phase === 'checking' ||
            this.phase === 'opening'
        );
    }

    get locked(): boolean {
        return ['submitting', 'writing', 'verifying', 'cancelling', 'unconfirmed', 'checking'].includes(this.phase);
    }

    get canDismiss(): boolean {
        return !['inspecting', 'planning', 'opening'].includes(this.phase) && !this.locked && !this.selection.busy;
    }

    get canInspect(): boolean {
        return Boolean(
            this.writesSupported &&
            !this.openDeviceActive &&
            this.imaging &&
            !this.busy &&
            this.hasSource &&
            this.selection.connection &&
            this.selection.target,
        );
    }

    get canProceedToReview(): boolean {
        return Boolean(
            this.canInspect && this.phase === 'setup' && this.inspection && this.inspection.blockedReasons.length === 0,
        );
    }

    get canConfirmWrite(): boolean {
        return Boolean(
            this.phase === 'confirming' &&
            this.plan &&
            this.exclusiveUseAcknowledged &&
            this.dataLossAcknowledged &&
            this.nonJournaledAcknowledged &&
            this.confirmationText === this.plan.inspection.confirmationText,
        );
    }

    async open(initialWorkspaceSource?: FileLocation | null): Promise<void> {
        if (this.visible || this.busy || this.locked) return;
        this.visible = true;
        this.phase = 'setup';
        this.writesSupported = true;
        this.writesUnavailableReason = '';
        this.sourceKind = initialWorkspaceSource
            ? 'workspace'
            : '__TAURI_INTERNALS__' in window
              ? 'computer'
              : 'workspace';
        this.workspaceSource = initialWorkspaceSource ?? null;
        this.localSourceCandidateId = '';
        this.localSourceDisplayPath = '';
        this.localSourceDisplayName = '';
        this.localSourceSizeBytes = 0;
        this.invalidateReview();
        this.verifyReadback = true;
        this.result = null;
        this.error = '';
        this.status = '';
        this.copiedSha = false;

        if (this.service.formatting?.availability) {
            try {
                const avail = await this.service.formatting.availability();
                if (!avail.available) {
                    this.writesSupported = false;
                    this.writesUnavailableReason =
                        avail.reason || 'Writing to physical devices is unavailable on this host platform.';
                    return;
                }
            } catch (error) {
                this.writesSupported = false;
                this.writesUnavailableReason = userFacingMessage(error);
                return;
            }
        }
        await this.selection.initialize();
    }

    async ejectOpenDevice(): Promise<void> {
        if (this.busy) return;
        this.error = '';
        try {
            await this.images.close();
            await this.selection.refresh();
        } catch (error) {
            this.error = userFacingMessage(error);
        }
    }

    setSourceKind(kind: 'workspace' | 'computer'): void {
        if (this.busy || kind === this.sourceKind) return;
        this.sourceKind = kind;
        this.invalidateReview();
    }

    async chooseSource(): Promise<void> {
        if (this.busy) return;
        this.error = '';
        if (this.sourceKind === 'computer') {
            try {
                const picked = await selectLocalDeviceWriteSource(this.localSourceDisplayPath || null);
                if (!picked) return;
                this.localSourceCandidateId = picked.candidateId;
                this.localSourceDisplayPath = picked.displayPath;
                this.localSourceDisplayName = picked.displayName;
                this.localSourceSizeBytes = picked.sizeBytes;
                this.invalidateReview();
                if (this.canInspect) await this.inspect();
            } catch (error) {
                this.error = userFacingMessage(error);
            }
            return;
        }
        if (!this.picker) return;
        const chosen = await this.picker.chooseLocation(
            'file',
            'Choose disk image to write',
            ['hds', 'hda', 'img', 'bin'],
            '',
            { parentDialog: 'device-write-image' },
        );
        if (chosen?.kind === 'server-file') {
            this.workspaceSource = chosen;
            this.invalidateReview();
            if (this.canInspect) await this.inspect();
        }
    }

    async activateTab(tab: DeviceTargetTab): Promise<void> {
        await this.selection.activate(tab);
    }

    async selectCandidate(candidateId: string): Promise<void> {
        await this.selection.select(candidateId);
        if (this.canInspect) await this.inspect();
    }

    async selectTarget(targetId: string): Promise<void> {
        this.selection.selectTarget(targetId);
        if (this.canInspect) await this.inspect();
    }

    async inspect(): Promise<void> {
        const imaging = this.imaging;
        if (!this.canInspect || !imaging || !this.selection.connection || !this.selection.target) return;
        this.phase = 'inspecting';
        this.error = '';
        this.plan = null;
        this.status = 'Inspecting source image and target safety…';
        try {
            const onProgress = (p: { label?: string }) => {
                if (p.label) this.status = p.label;
            };
            this.inspection =
                this.sourceKind === 'workspace'
                    ? await imaging.inspectWorkspaceWrite(
                          this.selection.connection.sessionId,
                          this.selection.target.id,
                          this.workspaceSource!.reference,
                          onProgress,
                      )
                    : await imaging.inspectLocalWrite(
                          this.localSourceCandidateId,
                          this.selection.connection.sessionId,
                          this.selection.target.id,
                          onProgress,
                      );
            this.status =
                this.inspection.blockedReasons.length === 0
                    ? 'Safety inspection passed'
                    : 'Resolve safety blocks before writing';
        } catch (error) {
            this.inspection = null;
            this.error = userFacingMessage(error);
            this.status = this.error;
        } finally {
            if (this.phase === 'inspecting') this.phase = 'setup';
        }
    }

    async proceedToReview(): Promise<void> {
        const imaging = this.imaging;
        if (!this.canProceedToReview || !imaging || !this.selection.connection || !this.inspection) return;
        this.phase = 'planning';
        this.error = '';
        this.status = 'Preparing non-journaled write plan…';
        try {
            this.plan = await imaging.planWrite(
                this.selection.connection.sessionId,
                this.inspection.inspectionToken,
                this.verifyReadback,
            );
            this.exclusiveUseAcknowledged = false;
            this.dataLossAcknowledged = false;
            this.nonJournaledAcknowledged = false;
            this.confirmationText = '';
            this.phase = 'confirming';
            this.status = '';
        } catch (error) {
            this.error = userFacingMessage(error);
            this.status = this.error;
            this.phase = 'setup';
        }
    }

    cancelConfirmation(): void {
        if (this.phase !== 'confirming') return;
        this.phase = 'setup';
        this.plan = null;
        this.exclusiveUseAcknowledged = false;
        this.dataLossAcknowledged = false;
        this.nonJournaledAcknowledged = false;
        this.confirmationText = '';
    }

    async startWrite(): Promise<void> {
        const imaging = this.imaging;
        if (!this.canConfirmWrite || !imaging || !this.plan || !this.selection.connection) return;
        this.phase = 'submitting';
        this.error = '';
        this.result = null;
        this.operationId = randomIdempotencyKey();
        this.jobId = null;
        this.completedBytes = 0;
        this.totalBytes = this.plan.inspection.writeBytes;
        this.partialBytesWritten = 0;
        this.startedAtMs = Date.now();
        this.phaseLabel = 'Requesting non-dismounting write access…';
        this.status = this.phaseLabel;
        const displayName = formatDeviceDisplayName(
            this.plan.inspection.candidate.model,
            this.plan.inspection.candidate.serial,
            this.plan.inspection.target.label,
        );
        let acknowledged = false;
        try {
            const job = await imaging.startWrite(
                {
                    sessionId: this.selection.connection.sessionId,
                    planToken: this.plan.planToken,
                    confirmationText: this.confirmationText,
                    exclusiveUseAcknowledged: true,
                    dataLossAcknowledged: true,
                    nonJournaledAcknowledged: true,
                },
                this.operationId,
                displayName,
            );
            acknowledged = true;
            this.jobId = job.jobId;
            this.phase = 'writing';
            this.applyProgress(job);
            const finalJob = await imaging.wait(job.jobId, (update) => this.applyProgress(update));
            this.jobId = null;
            await this.handleTerminalWriteJob(finalJob);
        } catch (error) {
            if (!acknowledged && definiteDeviceRefusal(error)) {
                this.jobId = null;
                this.error = userFacingMessage(error);
                this.phase = 'error';
                this.status = 'Write refused before modifying target';
            } else {
                this.error = userFacingMessage(error);
                this.phase = 'unconfirmed';
                this.status = 'Write status unconfirmed. Keep the device connected and click Check status.';
            }
        }
    }

    async checkStatus(): Promise<void> {
        const imaging = this.imaging;
        if (this.phase !== 'unconfirmed' || !imaging) return;
        this.phase = 'checking';
        this.error = '';
        this.status = 'Checking physical device write status…';
        try {
            if (this.jobId !== null) {
                const job = await imaging.status(this.jobId);
                this.applyProgress(job);
                if (['completed', 'failed', 'cancelled'].includes(job.status)) {
                    this.jobId = null;
                    await this.handleTerminalWriteJob(job);
                    return;
                }
                this.phase = 'writing';
                const finalJob = await imaging.wait(this.jobId, (update) => this.applyProgress(update));
                this.jobId = null;
                await this.handleTerminalWriteJob(finalJob);
                return;
            }
            const op = await imaging.resolveWrite(this.operationId);
            if (op.state === 'COMMITTED') {
                this.result = {
                    operationId: op.operationId,
                    sessionId: this.plan?.inspection.sessionId ?? '',
                    targetId: this.plan?.inspection.target.id ?? '',
                    bytesWritten: op.bytesWritten ?? this.totalBytes,
                    sectorCount: Math.floor((op.bytesWritten ?? this.totalBytes) / 512),
                    sectorSize: 512,
                    unusedTailBytes: this.plan?.inspection.unusedTailBytes ?? 0,
                    sha256: '',
                    verified: false,
                    verificationCancelled: false,
                    durationMs: 0,
                };
                this.phase = 'complete';
                this.status = 'Write confirmed complete';
            } else if (op.state === 'NO_WRITE' || op.state === 'ABANDONED') {
                this.invalidateReview();
                await this.selection.release();
                this.phase = 'setup';
                this.status =
                    op.state === 'NO_WRITE'
                        ? 'No sectors were written. Select and inspect the device again.'
                        : 'Interrupted write was abandoned. Select and inspect the device again.';
            } else if (op.state === 'CANCELLED_PARTIAL' || op.state === 'FAILED_PARTIAL') {
                this.partialBytesWritten = op.bytesWritten ?? 0;
                this.error = 'The raw image write did not finish; the target is partially overwritten.';
                this.phase = 'cancelled_partial';
                this.status = 'Target partially overwritten';
            } else {
                this.phase = 'unconfirmed';
                this.error =
                    'The raw image write is still active or did not close cleanly. Wait or open Device operation status to abandon if the device disconnected.';
                this.status = 'Write status still pending';
            }
        } catch (error) {
            this.error = userFacingMessage(error);
            this.phase = 'unconfirmed';
            this.status = 'Unable to confirm write status; try Check status again.';
        }
    }

    async cancelWrite(): Promise<void> {
        if ((this.phase !== 'writing' && this.phase !== 'verifying') || this.jobId === null || !this.imaging) return;
        const previousPhase = this.phase;
        this.phase = 'cancelling';
        this.status = 'Stopping after current 1 MiB chunk…';
        try {
            await this.imaging.cancel(this.jobId);
        } catch (error) {
            if (this.phase === 'cancelling') this.phase = previousPhase;
            this.status = userFacingMessage(error);
        }
    }

    private async handleTerminalWriteJob(finalJob: JobState): Promise<void> {
        if (finalJob.status === 'completed' && finalJob.result) {
            this.result = finalJob.result as DeviceWriteImageResult;
            this.completedBytes = this.result.bytesWritten;
            this.totalBytes = this.result.bytesWritten;
            this.phase = 'complete';
            this.status = this.result.verified
                ? 'Write and SHA-256 verification complete'
                : this.result.verificationCancelled
                  ? 'Write complete (verification cancelled)'
                  : 'Write complete (verification skipped)';
        } else if (finalJob.errorCode === 'device_write_cancelled_partial') {
            this.partialBytesWritten = this.completedBytes;
            this.error = finalJob.error || 'Write cancelled; target is partially overwritten.';
            this.phase = 'cancelled_partial';
            this.status = 'Target partially overwritten';
        } else if (finalJob.status === 'cancelled' || finalJob.errorCode === 'operation_cancelled') {
            this.invalidateReview();
            await this.selection.release();
            this.phase = 'setup';
            this.status = 'Cancelled before writing any sectors. Select and inspect the device again.';
        } else {
            this.partialBytesWritten = this.completedBytes;
            this.error = finalJob.error || 'Image write failed.';
            this.phase =
                finalJob.errorCode === 'device_write_failed_partial' ||
                finalJob.errorCode === 'device_write_verification_failed'
                    ? 'cancelled_partial'
                    : 'error';
            this.status = 'Write failed';
        }
    }

    async writeAgain(): Promise<void> {
        this.phase = 'setup';
        this.error = '';
        this.result = null;
        this.plan = null;
        this.inspection = null;
        await this.selection.refresh();
    }

    async openWrittenDevice(access: 'read-only' | 'read-write'): Promise<void> {
        if (this.phase !== 'complete' || !this.plan || !this.result) return;
        this.phase = 'opening';
        this.error = '';
        this.status = 'Reconnecting to written device…';
        try {
            const insp = this.plan.inspection;
            await this.selection.reconnect(
                insp.candidate,
                insp.target.id,
                insp.target.offsetBytes,
                insp.target.sizeBytes,
                insp.target.sectorSize,
            );
            const conn = this.selection.connection!;
            const tgt = this.selection.target!;
            const displayName = formatDeviceDisplayName(conn.candidate.model, conn.candidate.serial, tgt.label);
            const prepare =
                access === 'read-write'
                    ? async (candidate: { format?: string }) => {
                          if (candidate.format !== 'sfs')
                              throw new Error('The written target is not recognized as Yamaha SFS.');
                          this.images.openProgressCancellable = false;
                          this.images.openProgressLabel = 'Authorizing write access';
                          this.status = 'Authorizing Read & Write access…';
                          await this.service.authorize(conn.sessionId, tgt.id, (progress) => {
                              if (progress.label) {
                                  this.status = progress.label;
                                  this.images.openProgressLabel = progress.label;
                              }
                          });
                      }
                    : undefined;
            await this.images.open(
                [
                    {
                        kind: 'device',
                        reference: { sessionId: conn.sessionId, targetId: tgt.id },
                        displayName,
                    },
                ],
                undefined,
                prepare,
            );
            if (
                this.images.location?.kind !== 'device' ||
                this.images.location.reference.sessionId !== conn.sessionId ||
                this.images.location.reference.targetId !== tgt.id
            ) {
                throw new Error(
                    this.images.status ||
                        'Write completed, but reopening failed. Close this dialog and open the device manually.',
                );
            }
            this.selection.connection = null;
            this.phase = 'setup';
            this.visible = false;
        } catch (error) {
            await this.images.cleanupOpen?.();
            this.error = userFacingMessage(error);
            this.status = this.error;
            this.phase = 'complete';
        } finally {
            if (this.phase === 'opening') this.phase = 'complete';
        }
    }

    async copySha256(): Promise<void> {
        if (!this.result?.sha256 || !navigator.clipboard?.writeText) return;
        try {
            await navigator.clipboard.writeText(this.result.sha256);
            this.copiedSha = true;
            setTimeout(() => (this.copiedSha = false), 1500);
        } catch {
            // Clipboard unavailable.
        }
    }

    async close(): Promise<void> {
        if (!this.canDismiss) return;
        if (!(await this.selection.release())) return;
        this.visible = false;
        this.invalidateReview();
        this.result = null;
        this.error = '';
        this.status = '';
    }

    private invalidateReview(): void {
        this.inspection = null;
        this.plan = null;
        this.exclusiveUseAcknowledged = false;
        this.dataLossAcknowledged = false;
        this.nonJournaledAcknowledged = false;
        this.confirmationText = '';
    }

    private applyProgress(job: JobState): void {
        const p = job.progress;
        if (!p) return;
        const label = p.label || '';
        if (/verif/i.test(label)) {
            if (this.phase !== 'verifying' && this.phase !== 'cancelling') {
                this.phase = 'verifying';
                this.startedAtMs = Date.now();
            }
            this.phaseLabel = 'Step 2 of 2 · Verifying written bytes (SHA-256)…';
        } else if (/writ/i.test(label)) {
            if (this.phase !== 'cancelling') this.phase = 'writing';
            const totalSteps = this.plan?.verifyReadback ? 2 : 1;
            this.phaseLabel = totalSteps === 2 ? 'Step 1 of 2 · Writing raw image…' : 'Writing raw image…';
        } else if (label) {
            this.phaseLabel = label.endsWith('…') ? label : `${label}…`;
        }
        if (p.completed !== undefined) this.completedBytes = p.completed;
        if (p.total !== undefined && p.total > 0) this.totalBytes = p.total;
        this.status = this.phaseLabel;
    }
}
