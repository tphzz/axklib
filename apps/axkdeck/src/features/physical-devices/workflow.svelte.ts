import { getContext, setContext } from 'svelte';
import type {
    DeviceService,
    DeviceCandidate,
    DeviceSession,
    DeviceLayout,
    DeviceOperation,
} from '../../lib/httpDevices';
import type { PendingDeviceWrite } from '../../lib/deviceWriteTracking';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import type { PickerController } from '../dialogs/picker';
import { AxklibApiError } from '../../lib/httpErrors';
import { userFacingMessage } from '../../lib/userFacingMessage';
import { LiveDeviceState } from './liveDeviceState.svelte';
import { DeviceBackupWorkflow } from './backupWorkflow.svelte';
import { DeviceWriteImageWorkflow } from './writeImageWorkflow.svelte';

const contextKey = Symbol('physical-devices');
export function provideDevices(
    service: DeviceService | undefined,
    images: ImageSessionWorkflow,
    picker?: PickerController,
): DeviceWorkflow | undefined {
    const workflow = service ? new DeviceWorkflow(service, images, picker) : undefined;
    setContext(contextKey, workflow);
    return workflow;
}
export function useDevices(): DeviceWorkflow | undefined {
    return getContext(contextKey);
}

export class DeviceWorkflow {
    readonly live: LiveDeviceState;
    readonly backup: DeviceBackupWorkflow;
    readonly writeImage: DeviceWriteImageWorkflow;
    mode = $state<'recovery' | null>(null);
    busy = $state(false);
    status = $state('');
    candidates = $state<DeviceCandidate[]>([]);
    candidateId = $state('');
    layout = $state<DeviceLayout>('RAW');
    xml = $state('');
    connection = $state<DeviceSession | null>(null);
    targetId = $state('');
    acknowledged = $state(false);
    operations = $state<DeviceOperation[]>([]);
    uncertain = $state<PendingDeviceWrite[]>([]);
    recoveryId = $state('');
    confirmationText = $state('');
    dataLossAcknowledged = $state(false);
    tornSectorsDetected = $state(false);
    allowTornPatchedSectors = $state(false);
    abandonModalOpen = $state(false);
    abandonAcknowledged = $state(false);
    abandonConfirmationText = $state('');
    abandonError = $state('');
    constructor(
        readonly service: DeviceService,
        readonly images: ImageSessionWorkflow,
        picker?: PickerController,
    ) {
        this.live = new LiveDeviceState(service, images);
        this.backup = new DeviceBackupWorkflow(service, images, picker);
        this.writeImage = new DeviceWriteImageWorkflow(service, images, picker);
    }
    get imagingAvailable(): boolean {
        return Boolean(this.service.imaging);
    }
    get hasOpenDialog(): boolean {
        return Boolean(this.mode || this.backup.visible || this.writeImage.visible);
    }
    get operationBlocked(): boolean {
        return this.busy || this.backup.locked || this.writeImage.locked;
    }
    get target() {
        return this.connection?.targets.find((target) => target.id === this.targetId);
    }
    get visibleCandidates(): DeviceCandidate[] {
        return this.candidates;
    }
    get selectedPendingOperation(): DeviceOperation | undefined {
        return this.operations.find(
            (operation) =>
                operation.operationId === this.recoveryId &&
                (['PREPARED', 'RECOVERY_REQUIRED'].includes(operation.state) ||
                    (operation.kind === 'WRITE_IMAGE' && operation.state === 'WRITING')),
        );
    }
    get nonRecoverableWriteOperation(): boolean {
        return this.selectedPendingOperation?.kind === 'WRITE_IMAGE';
    }
    get formatRecovery() {
        return this.operations.find((operation) => operation.operationId === this.recoveryId)?.kind === 'FORMAT';
    }
    get canOpenAbandon(): boolean {
        return Boolean(this.service.abandon && this.selectedPendingOperation && !this.busy);
    }
    get canAbandon(): boolean {
        return Boolean(
            this.abandonModalOpen &&
            this.selectedPendingOperation &&
            this.abandonAcknowledged &&
            this.abandonConfirmationText === 'ABANDON' &&
            !this.busy,
        );
    }
    get canRecover() {
        return (
            !this.nonRecoverableWriteOperation &&
            !!this.connection &&
            !this.connection.invalidated &&
            this.connection.writesSupported &&
            !!this.target &&
            !this.target.readOnly &&
            !!this.recoveryId &&
            this.acknowledged &&
            (!this.tornSectorsDetected || this.allowTornPatchedSectors) &&
            !this.busy &&
            (!this.formatRecovery ||
                (!!this.target.recoveryConfirmationText &&
                    this.confirmationText === this.target.recoveryConfirmationText &&
                    this.dataLossAcknowledged))
        );
    }
    selectTarget(targetId: string) {
        if (this.busy) return;
        this.resetConsent();
        this.targetId = targetId;
    }
    selectOperation(operationId: string) {
        if (this.busy) return;
        this.resetConsent();
        this.tornSectorsDetected = false;
        this.allowTornPatchedSectors = false;
        this.recoveryId = operationId;
    }
    private resetConsent() {
        this.acknowledged = false;
        this.confirmationText = '';
        this.dataLossAcknowledged = false;
        this.allowTornPatchedSectors = false;
    }
    async openBackup(): Promise<void> {
        if (this.live.isPhysicalDevice && this.live.sessionId && this.live.targetId) {
            try {
                const session = await this.service.status(this.live.sessionId);
                if (!session.invalidated) {
                    await this.backup.open({ session, targetId: this.live.targetId });
                    return;
                }
            } catch {
                // Fall back to fresh candidate discovery if the live session is gone.
            }
        }
        await this.backup.open();
    }
    async openWriteImage(): Promise<void> {
        const initial = this.images.activeLocation?.kind === 'server-file' ? this.images.activeLocation : null;
        await this.writeImage.open(initial);
    }
    async show(): Promise<void> {
        this.mode = 'recovery';
        this.status = '';
        this.resetConsent();
        this.tornSectorsDetected = false;
        this.abandonModalOpen = false;
        this.abandonAcknowledged = false;
        this.abandonConfirmationText = '';
        this.abandonError = '';
        this.recoveryId = '';
        this.connection = null;
        this.targetId = '';
        this.candidateId = '';
        await this.refresh();
    }
    async refresh(): Promise<void> {
        await this.run('Reading device list', async () => {
            this.candidates = (await this.service.list()).devices;
            await this.checkStatus();
        });
    }
    async checkStatus(): Promise<void> {
        const result = await this.service.operations();
        this.operations = result.operations;
        this.uncertain = result.uncertain;
    }
    async connect(): Promise<void> {
        if (
            !this.visibleCandidates.some((candidate) => candidate.id === this.candidateId) ||
            this.busy ||
            this.connection
        )
            return;
        await this.run('Connecting read-only (approve OS prompt if requested)', async () => {
            this.resetConsent();
            this.connection = await this.service.connect(this.candidateId, this.layout, this.xml, (progress) => {
                if (progress.label) this.status = progress.label;
            });
            this.targetId = '';
        });
    }
    async recover(): Promise<void> {
        if (!this.canRecover) return;
        await this.run('Recovering device; keep it connected', async () => {
            const sessionId = this.connection!.sessionId;
            const onProgress = (progress: { label?: string }) => {
                if (progress.label) this.status = progress.label;
            };
            try {
                if (this.formatRecovery)
                    await this.service.recover(
                        this.recoveryId,
                        sessionId,
                        this.targetId,
                        {
                            confirmationText: this.confirmationText,
                            dataLossAcknowledged: true,
                            allowTornPatchedSectors: this.allowTornPatchedSectors || undefined,
                        },
                        onProgress,
                    );
                else
                    await this.service.recover(
                        this.recoveryId,
                        sessionId,
                        this.targetId,
                        this.allowTornPatchedSectors ? { allowTornPatchedSectors: true } : undefined,
                        onProgress,
                    );
            } catch (error) {
                if (error instanceof AxklibApiError && error.code === 'device_recovery_torn_sectors') {
                    this.tornSectorsDetected = true;
                    this.allowTornPatchedSectors = false;
                    this.acknowledged = false;
                    await this.service.close(sessionId).catch(() => undefined);
                    this.connection = null;
                    this.targetId = '';
                    this.status = 'Torn-sector consent required';
                    return;
                }
                throw error;
            }
            await this.service.close(sessionId);
            this.connection = null;
            this.targetId = '';
            this.tornSectorsDetected = false;
            this.resetConsent();
            await this.checkStatus();
            this.status = 'Recovery completed. Select and reopen the device explicitly.';
        });
    }
    openAbandon(): void {
        if (!this.canOpenAbandon) return;
        this.abandonAcknowledged = false;
        this.abandonConfirmationText = '';
        this.abandonError = '';
        this.abandonModalOpen = true;
    }
    cancelAbandon(): void {
        if (this.busy) return;
        this.abandonModalOpen = false;
        this.abandonAcknowledged = false;
        this.abandonConfirmationText = '';
        this.abandonError = '';
    }
    async confirmAbandon(): Promise<void> {
        if (!this.canAbandon || !this.service.abandon) return;
        const operationId = this.recoveryId;
        const wasNonJournaled = this.selectedPendingOperation?.kind === 'WRITE_IMAGE';
        this.busy = true;
        this.abandonError = '';
        try {
            await this.service.abandon(operationId);
            this.abandonModalOpen = false;
            this.abandonAcknowledged = false;
            this.abandonConfirmationText = '';
            this.tornSectorsDetected = false;
            this.resetConsent();
            this.recoveryId = '';
            await this.checkStatus();
            this.status = wasNonJournaled
                ? 'Interrupted raw image write abandoned. The carrier lock has been cleared.'
                : 'Interrupted operation abandoned. Its recovery journal was discarded.';
        } catch (error) {
            this.abandonError = userFacingMessage(error);
        } finally {
            this.busy = false;
        }
    }
    async close(): Promise<void> {
        if (this.busy) return;
        if (this.connection) {
            try {
                await this.service.close(this.connection.sessionId);
            } catch (error) {
                this.status = userFacingMessage(error);
                return;
            }
        }
        this.abandonModalOpen = false;
        this.connection = null;
        this.mode = null;
    }
    async run(label: string, action: () => Promise<void>): Promise<void> {
        if (this.busy) return;
        this.busy = true;
        this.status = label;
        try {
            await action();
            if (this.status === label) this.status = '';
        } catch (error) {
            this.status = userFacingMessage(error);
        } finally {
            this.busy = false;
        }
    }
}
