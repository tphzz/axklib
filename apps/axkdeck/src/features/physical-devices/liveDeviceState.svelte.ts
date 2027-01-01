import type { DeviceService, DeviceSession } from '../../lib/httpDevices';
import type { ImageLocation } from '../../lib/storageLocations';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import { userFacingMessage } from '../../lib/userFacingMessage';

export type LiveDeviceAccess = 'read-only' | 'read-write' | null;

export class LiveDeviceState {
    sessionId = $state('');
    targetId = $state('');
    access = $state<LiveDeviceAccess>(null);
    model = $state('');
    serial = $state('');
    devicePath = $state('');
    targetLabel = $state('');
    targetSizeBytes = $state(0);
    targetSectorSize = $state(0);
    canAuthorizeWrites = $state(false);
    readOnlyReason = $state('');
    capabilityVersion = $state(0);
    upgradeModalOpen = $state(false);
    upgradeAcknowledged = $state(false);
    authorizing = $state(false);
    upgradeStatus = $state('');
    upgradeError = $state('');
    private syncGeneration = 0;
    private sessionEpoch = 0;

    constructor(
        private readonly service: DeviceService,
        private readonly images: ImageSessionWorkflow,
    ) {}

    get isPhysicalDevice(): boolean {
        return this.access !== null;
    }

    get readOnlyHasIntegrityDetails(): boolean {
        if (!this.readOnlyReason) return false;
        if ((this.images.integrityIssues?.length ?? 0) > 0) return true;
        return /\b(SFS|partition|allocation|superblock|root directory|geometry|cluster)\b/i.test(this.readOnlyReason);
    }

    get canSubmitUpgrade(): boolean {
        return (
            this.access === 'read-only' &&
            this.canAuthorizeWrites &&
            this.upgradeAcknowledged &&
            !this.authorizing &&
            !!this.sessionId &&
            !!this.targetId
        );
    }

    async sync(location: ImageLocation | null): Promise<void> {
        const generation = ++this.syncGeneration;
        if (!location || location.kind !== 'device') {
            this.clear();
            return;
        }
        const { sessionId, targetId } = location.reference;
        const switched = this.sessionId !== sessionId || this.targetId !== targetId;
        if (switched) {
            this.clear();
            this.access = 'read-only';
        }
        this.sessionId = sessionId;
        this.targetId = targetId;
        try {
            const session = await this.service.status(sessionId);
            if (generation !== this.syncGeneration) return;
            this.applySession(session, targetId);
        } catch {
            if (generation !== this.syncGeneration) return;
            this.access = 'read-only';
            this.canAuthorizeWrites = false;
        }
    }

    applySession(session: DeviceSession, targetId: string): void {
        const target = session.targets.find((item) => item.id === targetId);
        this.sessionId = session.sessionId;
        this.targetId = targetId;
        this.model = session.candidate.model;
        this.serial = session.candidate.serial;
        this.devicePath = session.candidate.identity.devicePath;
        this.targetLabel = target?.label ?? '';
        this.targetSizeBytes = target?.sizeBytes ?? session.candidate.sizeBytes;
        this.targetSectorSize = target?.sectorSize ?? session.candidate.sectorSize;
        this.access = session.writesAuthorized ? 'read-write' : 'read-only';
        const formatSupportsWrites = this.images.imageFormat === undefined || this.images.imageFormat === 'sfs';
        this.canAuthorizeWrites =
            !session.writesAuthorized &&
            !session.invalidated &&
            session.writesSupported &&
            formatSupportsWrites &&
            Boolean(target && !target.readOnly);
        const readOnlyNotices =
            !session.writesAuthorized && target?.readOnly
                ? target.notices
                      .map((notice) => notice.match(/^Read-only:\s*(.+)$/i)?.[1]?.trim() ?? '')
                      .filter((body) => body.length > 0)
                : [];
        this.readOnlyReason =
            readOnlyNotices.find((body) =>
                /\b(SFS|partition|allocation|superblock|root directory|geometry|cluster)\b/i.test(body),
            ) ??
            readOnlyNotices[0] ??
            '';
    }

    clear(): void {
        this.sessionEpoch += 1;
        this.sessionId = '';
        this.targetId = '';
        this.access = null;
        this.model = '';
        this.serial = '';
        this.devicePath = '';
        this.targetLabel = '';
        this.targetSizeBytes = 0;
        this.targetSectorSize = 0;
        this.canAuthorizeWrites = false;
        this.readOnlyReason = '';
        this.upgradeModalOpen = false;
        this.upgradeAcknowledged = false;
        this.authorizing = false;
        this.upgradeStatus = '';
        this.upgradeError = '';
    }

    openUpgradeModal(): void {
        if (this.access !== 'read-only' || !this.canAuthorizeWrites || this.authorizing) return;
        this.upgradeAcknowledged = false;
        this.upgradeStatus = 'Ready to authorize write access';
        this.upgradeError = '';
        this.upgradeModalOpen = true;
    }

    closeUpgradeModal(): void {
        if (this.authorizing) return;
        this.upgradeModalOpen = false;
        this.upgradeAcknowledged = false;
        this.upgradeError = '';
        this.upgradeStatus = '';
    }

    async confirmUpgrade(): Promise<void> {
        if (!this.canSubmitUpgrade) return;
        const sessionId = this.sessionId;
        const targetId = this.targetId;
        const epoch = this.sessionEpoch;
        this.authorizing = true;
        this.upgradeError = '';
        this.upgradeStatus = 'Requesting write permission (approve OS prompt if requested)';
        try {
            await this.service.authorize(sessionId, targetId, (progress) => {
                if (this.authorizing && epoch === this.sessionEpoch && progress.label)
                    this.upgradeStatus = progress.label;
            });
            if (epoch !== this.sessionEpoch || this.sessionId !== sessionId || this.targetId !== targetId) return;
            const updated = await this.service.status(sessionId);
            if (epoch !== this.sessionEpoch || this.sessionId !== sessionId || this.targetId !== targetId) return;
            this.applySession(updated, targetId);
            await this.images.refresh();
            if (epoch !== this.sessionEpoch || this.sessionId !== sessionId || this.targetId !== targetId) return;
            this.capabilityVersion += 1;
            this.upgradeModalOpen = false;
            this.upgradeAcknowledged = false;
            this.upgradeStatus = '';
            this.images.setStatus('Live USB write access enabled. Eject device before unplugging.');
        } catch (error) {
            if (epoch !== this.sessionEpoch || this.sessionId !== sessionId || this.targetId !== targetId) return;
            this.upgradeError = userFacingMessage(error);
            this.upgradeStatus = 'Device remains open read-only';
            try {
                const updated = await this.service.status(sessionId);
                if (epoch !== this.sessionEpoch || this.sessionId !== sessionId || this.targetId !== targetId) return;
                this.applySession(updated, targetId);
                if (updated.invalidated) this.upgradeStatus = 'Device session disconnected; eject and reopen.';
            } catch {
                // Retain last known read-only state if status check fails.
            }
        } finally {
            if (epoch === this.sessionEpoch) this.authorizing = false;
        }
    }
}
