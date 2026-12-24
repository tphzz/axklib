import type { DeviceService } from '../../lib/httpDevices';
import type { DeviceInspection, DeviceFormatPlan, DeviceFormatResult } from '../../lib/httpDeviceFormatting';
import { definiteDeviceRefusal } from '../../lib/httpDeviceFormatting';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import type { ImageSessionPreparation } from '../image-session/actions';
import type { JobState } from '../../lib/transport';
import { randomIdempotencyKey } from '../../lib/httpTransportWire';
import { userFacingMessage } from '../../lib/userFacingMessage';
import { formatDeviceDisplayName } from '../dialogs/deviceDisplayName';
import { CreateDeviceSelection } from './deviceSelection.svelte';
import type { SourceTab } from '../dialogs/sourceTabs';

type Phase =
    | 'editing'
    | 'reviewing'
    | 'confirming'
    | 'submitting'
    | 'running'
    | 'checking'
    | 'unconfirmed'
    | 'recovery'
    | 'complete'
    | 'opening';

export class CreateWorkflow {
    visible = $state(false);
    phase = $state<Phase>('editing');
    status = $state('');
    statusIsError = $state(false);
    inspection = $state<DeviceInspection | null>(null);
    plan = $state<DeviceFormatPlan | null>(null);
    partitionCount = $state<number | null>(null);
    confirmationText = $state('');
    dataLossAcknowledged = $state(false);
    exclusiveUseAcknowledged = $state(false);
    operationId = $state('');
    job = $state<JobState | null>(null);
    result = $state<DeviceFormatResult | null>(null);
    imageBusy = $state(false);
    imageCancellable = $state(true);
    cancelImage: (() => Promise<void>) | null = null;
    readonly selection: CreateDeviceSelection;
    constructor(
        service: DeviceService | undefined,
        private readonly images: ImageSessionWorkflow,
    ) {
        this.selection = new CreateDeviceSelection(service, () => this.invalidate());
    }
    get locked() {
        return ['submitting', 'running', 'checking', 'unconfirmed', 'recovery'].includes(this.phase);
    }
    get busy() {
        return (
            this.selection.busy ||
            this.imageBusy ||
            ['reviewing', 'submitting', 'running', 'checking', 'opening'].includes(this.phase)
        );
    }
    get canReview() {
        return (
            this.selection.formattingSupported &&
            this.phase === 'editing' &&
            !this.busy &&
            !!this.inspection &&
            !this.inspection.blockedReasons.length &&
            this.partitionCount !== null &&
            this.inspection.partitionOptions.some((option) => option.partitionCount === this.partitionCount)
        );
    }
    get canFormat() {
        return (
            this.phase === 'confirming' &&
            !!this.plan &&
            this.confirmationText === this.plan.inspection.confirmationText &&
            this.dataLossAcknowledged &&
            this.exclusiveUseAcknowledged
        );
    }
    async show() {
        if (this.visible || this.locked) return;
        this.visible = true;
        this.phase = 'editing';
        this.status = '';
        this.statusIsError = false;
        this.operationId = '';
        this.job = null;
        this.result = null;
        this.selection.tab = 'Image';
        this.invalidate();
        await this.selection.initialize();
    }
    invalidate() {
        this.inspection = null;
        this.plan = null;
        this.partitionCount = null;
        this.confirmationText = '';
        this.dataLossAcknowledged = false;
        this.exclusiveUseAcknowledged = false;
        if (!this.locked) this.phase = 'editing';
    }
    async activate(tab: SourceTab) {
        if (this.busy || this.locked || this.result || this.phase === 'complete') return;
        await this.selection.activate(tab);
    }
    async select(candidateId: string) {
        if (this.busy || this.locked) return;
        await this.selection.select(candidateId);
        if (this.selection.target) await this.inspect();
    }
    async selectTarget(targetId: string) {
        if (this.busy || this.locked) return;
        this.invalidate();
        this.selection.targetId = targetId;
        if (this.selection.target) await this.inspect();
    }
    async inspect() {
        const selection = this.selection;
        if (!selection.connection || !selection.target || this.locked || this.busy) return;
        this.invalidate();
        this.phase = 'reviewing';
        this.statusIsError = false;
        this.status = 'Inspecting device contents read-only...';
        try {
            this.inspection = await selection.service!.formatting!.inspect(
                selection.connection.sessionId,
                selection.targetId,
            );
            this.partitionCount = this.inspection.blockedReasons.length
                ? null
                : (this.inspection.partitionOptions[0]?.partitionCount ?? null);
            this.status = '';
        } catch (error) {
            this.statusIsError = true;
            this.status = userFacingMessage(error);
        } finally {
            this.phase = 'editing';
        }
    }
    setPartitions(value: number) {
        if (this.busy || this.locked || !this.inspection || this.inspection.blockedReasons.length > 0) return;
        this.partitionCount = value;
        this.plan = null;
        this.confirmationText = '';
        this.dataLossAcknowledged = false;
        this.exclusiveUseAcknowledged = false;
        this.phase = 'editing';
    }
    async review() {
        if (!this.canReview) return;
        this.phase = 'reviewing';
        this.statusIsError = false;
        this.status = 'Reviewing current device bytes...';
        try {
            if (!(await this.images.confirmEditorLeave())) {
                this.phase = 'editing';
                this.status = '';
                return;
            }
            this.plan = await this.selection.service!.formatting!.plan(
                this.selection.connection!.sessionId,
                this.inspection!.inspectionToken,
                this.partitionCount!,
            );
            this.inspection = this.plan.inspection;
            this.confirmationText = '';
            this.dataLossAcknowledged = false;
            this.exclusiveUseAcknowledged = false;
            this.phase = 'confirming';
            this.status = '';
        } catch (error) {
            this.plan = null;
            this.phase = 'editing';
            this.statusIsError = true;
            this.status = userFacingMessage(error);
        }
    }
    cancelConfirmation() {
        if (this.phase !== 'confirming') return;
        this.plan = null;
        this.confirmationText = '';
        this.dataLossAcknowledged = false;
        this.exclusiveUseAcknowledged = false;
        this.phase = 'editing';
    }
    async format() {
        if (!this.canFormat) return;
        const plan = this.plan!;
        this.operationId = randomIdempotencyKey();
        this.phase = 'submitting';
        this.statusIsError = false;
        this.status = 'Submitting format request...';
        try {
            this.job = await this.selection.service!.formatting!.start(
                {
                    sessionId: this.selection.connection!.sessionId,
                    planToken: plan.planToken,
                    confirmationText: this.confirmationText,
                    dataLossAcknowledged: true,
                    exclusiveUseAcknowledged: true,
                },
                this.operationId,
                `${plan.inspection.candidate.model} / ${plan.inspection.target.label}`,
            );
            this.phase = 'running';
            await this.observe();
        } catch (error) {
            if (!this.job && definiteDeviceRefusal(error)) {
                this.phase = 'editing';
                this.plan = null;
                this.statusIsError = true;
                this.status = userFacingMessage(error);
            } else this.unconfirmed(error);
        }
    }
    async checkStatus() {
        if (!this.locked || this.busy) return;
        this.phase = 'checking';
        this.statusIsError = false;
        this.status = 'Checking retained operation status...';
        try {
            if (this.job) {
                this.job = await this.selection.service!.formatting!.status(this.job.jobId);
                this.phase = 'running';
                await this.observe();
                return;
            }
            await this.resolveOperation();
        } catch (error) {
            this.unconfirmed(error);
        }
    }
    private async resolveOperation(failureDetail = '') {
        this.phase = 'checking';
        const operation = await this.selection.service!.formatting!.resolve(this.operationId);
        if (operation.kind !== 'FORMAT' && operation.kind !== 'UNSTARTED')
            throw new Error('Operation kind does not match this format request.');
        const prefix = failureDetail ? `${failureDetail}${/[.!?]$/.test(failureDetail) ? '' : '.'} ` : '';
        if (operation.state === 'COMMITTED') {
            if (this.plan)
                this.result = {
                    operationId: this.operationId,
                    sessionId: this.selection.connection?.sessionId ?? this.plan.inspection.sessionId,
                    targetId: this.plan.inspection.target.id,
                    sizeBytes: this.plan.inspection.formattedSizeBytes,
                    partitionCount: this.plan.partitionCount,
                };
            this.phase = 'complete';
            this.status = 'Format verified';
            this.statusIsError = false;
        } else if (['NO_WRITE', 'ROLLED_BACK', 'ABANDONED'].includes(operation.state)) {
            this.phase = 'editing';
            this.invalidate();
            await this.selection.release();
            this.statusIsError = Boolean(failureDetail);
            const outcome =
                operation.state === 'NO_WRITE'
                    ? 'No device write was admitted. Select and inspect the device again.'
                    : operation.state === 'ABANDONED'
                      ? 'Interrupted operation was abandoned. Select and inspect the device again.'
                      : 'Original device bytes were restored. Select and inspect the device again.';
            this.status = `${prefix}${outcome}`;
        } else {
            this.phase = 'recovery';
            await this.selection.release();
            this.statusIsError = true;
            this.status = `${prefix}Recovery is required. Retain the journal and open Device operation status.`;
        }
    }
    async cancel() {
        if (this.imageBusy) {
            await this.cancelImage?.();
            return;
        }
        if (this.locked) {
            if (this.phase === 'running' && this.job) {
                try {
                    await this.selection.service!.formatting!.cancel(this.job.jobId);
                    this.status = 'Cancellation requested; keep the device connected until status is confirmed.';
                } catch (error) {
                    this.unconfirmed(error);
                }
            }
            return;
        }
        if (this.busy) return;
        if (this.phase === 'confirming') {
            this.cancelConfirmation();
            return;
        }
        if (!(await this.selection.release())) return;
        this.visible = false;
        this.invalidate();
    }
    async openFormatted(options: { writable?: boolean } = { writable: true }) {
        if (this.phase !== 'complete' || !this.inspection) return;
        const writable = options.writable ?? true;
        this.phase = 'opening';
        this.statusIsError = false;
        this.status = writable
            ? 'Authorizing write access (approve OS prompt if requested)...'
            : 'Opening formatted device read-only...';
        try {
            // Always reconnect onto a fresh read-only handle after formatting so Read-Only
            // never retains an exclusive format-mode handle and Read & Write authorizes
            // cleanly without a stale initialization claim.
            await this.selection.reconnect(this.inspection);
            const connection = this.selection.connection!;
            const target = this.selection.target!;
            const prepare: ImageSessionPreparation | undefined = writable
                ? async (image, onProgress) => {
                      if (image.format !== 'sfs')
                          throw new Error('The formatted target is not recognized as Yamaha SFS.');
                      this.status = 'Authorizing write access (approve OS prompt if requested)...';
                      await this.selection.service!.authorize(connection.sessionId, target.id, (progress) => {
                          if (progress.label) this.status = progress.label;
                          onProgress?.(progress);
                      });
                  }
                : undefined;
            await this.images.open(
                [
                    {
                        kind: 'device',
                        reference: { sessionId: connection.sessionId, targetId: target.id },
                        displayName: formatDeviceDisplayName(
                            connection.candidate.model,
                            connection.candidate.serial,
                            target.label,
                        ),
                    },
                ],
                undefined,
                prepare
                    ? async (candidate) => {
                          this.images.openProgressCancellable = false;
                          this.images.openProgressLabel = 'Authorizing write access';
                          this.images.openProgressCompleted = 0;
                          this.images.openProgressTotal = undefined;
                          await prepare(candidate, (progress) => {
                              this.images.openProgressLabel = progress.label;
                              this.images.openProgressCompleted = progress.completed;
                              this.images.openProgressTotal = progress.total;
                          });
                      }
                    : undefined,
            );
            if (
                this.images.location?.kind !== 'device' ||
                this.images.location.reference.sessionId !== connection.sessionId ||
                this.images.location.reference.targetId !== target.id
            )
                throw new Error(
                    this.images.status ||
                        'Formatting completed, but reopening failed. Retry Open; do not format again.',
                );
            this.selection.connection = null;
            this.visible = false;
            this.images.setStatus(
                writable
                    ? 'Device formatted as empty Yamaha SFS (Read & Write).'
                    : 'Device formatted as empty Yamaha SFS (Read-Only).',
            );
        } catch (error) {
            await this.images.cleanupOpen?.();
            this.statusIsError = true;
            this.status = userFacingMessage(error);
        } finally {
            this.phase = 'complete';
        }
    }
    private async observe() {
        const formatting = this.selection.service!.formatting!;
        let job = this.job!;
        if (job.status === 'completed') job = await formatting.status(job.jobId);
        if (!['completed', 'failed', 'cancelled'].includes(job.status))
            job = await formatting.wait(job.jobId, (value) => {
                this.job = value;
                this.status = value.progress?.label ?? 'Formatting device; keep it connected...';
            });
        this.job = job;
        if (job.status === 'completed') {
            this.result = job.result as DeviceFormatResult;
            this.phase = 'complete';
            this.status = 'Format verified';
            this.statusIsError = false;
        } else {
            const failureDetail = job.status === 'failed' ? (job.error?.trim() ?? '') : '';
            this.job = null;
            await this.resolveOperation(failureDetail);
        }
    }
    private unconfirmed(error: unknown) {
        this.phase = 'unconfirmed';
        this.statusIsError = true;
        this.status = `${userFacingMessage(error)} Check status before continuing; do not submit another format.`;
    }
}
