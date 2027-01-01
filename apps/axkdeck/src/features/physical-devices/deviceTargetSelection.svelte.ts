import type { DeviceCandidate, DeviceLayout, DeviceService, DeviceSession } from '../../lib/httpDevices';
import { AxklibApiError } from '../../lib/httpErrors';
import { userFacingMessage } from '../../lib/userFacingMessage';

export type DeviceTargetTab = 'Device' | 'SCSI2SDv6' | 'SCSI2SD XML';
export const deviceTargetTabs: readonly DeviceTargetTab[] = ['Device', 'SCSI2SDv6', 'SCSI2SD XML'];

export class DeviceTargetSelection {
    tab = $state<DeviceTargetTab>('Device');
    candidates = $state<DeviceCandidate[]>([]);
    candidateId = $state('');
    targetId = $state('');
    connection = $state<DeviceSession | null>(null);
    borrowedSession = $state(false);
    xml = $state('');
    xmlName = $state('');
    busy = $state(false);
    status = $state('');
    progressStatus = $state('');

    constructor(
        readonly service: DeviceService | undefined,
        private readonly onSelectionChange: () => void,
    ) {}

    get target() {
        return this.connection?.targets.find((item) => item.id === this.targetId);
    }

    get visibleCandidates() {
        return this.candidates.filter((candidate) => this.tab === 'Device' || candidate.sectorSize === 512);
    }

    get layout(): DeviceLayout {
        return this.tab === 'Device' ? 'RAW' : this.tab === 'SCSI2SDv6' ? 'SCSI2SD_V6' : 'SCSI2SD_XML';
    }

    async initialize(borrowed?: { session: DeviceSession; targetId: string }): Promise<void> {
        this.status = '';
        this.progressStatus = '';
        this.xml = '';
        this.xmlName = '';
        this.tab = 'Device';
        this.candidateId = '';
        this.targetId = '';
        this.connection = null;
        this.borrowedSession = false;
        if (!this.service) return;
        await this.run(async () => {
            this.candidates = (await this.service!.list()).devices;
            if (borrowed) {
                this.connection = borrowed.session;
                this.candidateId = borrowed.session.candidate.id;
                this.targetId = borrowed.targetId;
                this.borrowedSession = true;
                if (borrowed.session.targets.some((t) => Boolean(t.scsi))) {
                    this.tab = 'SCSI2SDv6';
                }
            }
        });
    }

    async activate(tab: DeviceTargetTab): Promise<void> {
        if (this.busy || tab === this.tab) return;
        await this.run(async () => {
            if (!(await this.release())) return;
            this.onSelectionChange();
            this.tab = tab;
            this.candidateId = '';
            this.candidates = tab === 'SCSI2SD XML' && !this.xml ? [] : (await this.service!.list()).devices;
        });
    }

    async refresh(): Promise<void> {
        if (this.tab === 'SCSI2SD XML' && !this.xml) return;
        await this.run(async () => {
            if (!(await this.release())) return;
            this.onSelectionChange();
            this.candidateId = '';
            this.candidates = (await this.service!.list()).devices;
        });
    }

    async select(candidateId: string): Promise<void> {
        if (!this.visibleCandidates.some((candidate) => candidate.id === candidateId) && candidateId !== '') return;
        await this.run(async () => {
            if (!(await this.release())) return;
            this.onSelectionChange();
            this.candidateId = candidateId;
            if (!candidateId) return;
            this.progressStatus = 'Connecting read-only (approve OS prompt if requested)';
            this.connection = await this.service!.connect(candidateId, this.layout, this.xml, (progress) => {
                if (progress.label) this.progressStatus = progress.label;
            });
            if (this.layout === 'RAW') this.targetId = this.connection.targets[0]?.id ?? '';
        });
    }

    selectTarget(targetId: string): void {
        if (this.busy || targetId === this.targetId) return;
        this.targetId = targetId;
        this.onSelectionChange();
    }

    async loadXml(file: Pick<File, 'name' | 'size' | 'text'>): Promise<void> {
        await this.run(async () => {
            if (!(await this.release())) return;
            this.onSelectionChange();
            this.candidateId = '';
            this.xml = '';
            this.xmlName = '';
            if (file.size > 262144) throw new Error('Configuration XML exceeds 256 KiB.');
            const xml = await file.text();
            const inspected = await this.service!.inspectXml(xml);
            if (!inspected.targets.some((target) => target.enabled && target.eligible))
                throw new Error('No supported configured target is available.');
            this.xml = xml;
            this.xmlName = file.name;
            this.candidates = (await this.service!.list()).devices;
        });
    }

    async release(): Promise<boolean> {
        if (!this.connection) return true;
        if (this.borrowedSession) {
            this.connection = null;
            this.targetId = '';
            this.borrowedSession = false;
            return true;
        }
        try {
            await this.service!.close(this.connection.sessionId);
            this.connection = null;
            this.targetId = '';
            return true;
        } catch (error) {
            if (error instanceof AxklibApiError && error.code === 'device_session_missing') {
                this.connection = null;
                this.targetId = '';
                return true;
            }
            this.status = userFacingMessage(error);
            return false;
        }
    }

    async reconnect(
        candidate: DeviceCandidate,
        targetId: string,
        expectedOffset: number,
        expectedSize: number,
        expectedSectorSize: number,
    ): Promise<void> {
        if (!(await this.release()))
            throw new Error(this.status || 'The previous device connection could not be released');
        const listed = await this.service!.list();
        if (
            !listed.devices.some(
                (item) =>
                    item.id === candidate.id &&
                    item.sizeBytes === candidate.sizeBytes &&
                    item.model === candidate.model &&
                    item.serial === candidate.serial &&
                    item.identity.devicePath === candidate.identity.devicePath,
            )
        ) {
            throw new Error(
                'Write is complete. The selected device is no longer available; close this dialog and select it through Open.',
            );
        }
        this.connection = await this.service!.connect(candidate.id, this.layout, this.xml);
        const target = this.connection.targets.find(
            (item) =>
                item.id === targetId &&
                item.offsetBytes === expectedOffset &&
                item.sizeBytes === expectedSize &&
                item.sectorSize === expectedSectorSize,
        );
        if (!target) {
            await this.release();
            throw new Error(
                'Write is complete. The target layout changed; close this dialog and select it through Open.',
            );
        }
        this.targetId = target.id;
    }

    private async run(action: () => Promise<void>): Promise<void> {
        if (this.busy || !this.service) return;
        this.busy = true;
        this.status = '';
        this.progressStatus = '';
        try {
            await action();
        } catch (error) {
            this.status = userFacingMessage(error);
        } finally {
            this.progressStatus = '';
            this.busy = false;
        }
    }
}
