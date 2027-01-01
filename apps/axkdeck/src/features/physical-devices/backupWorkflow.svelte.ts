import type { DeviceService, DeviceSession } from '../../lib/httpDevices';
import type { DeviceBackupInspection, DeviceBackupResult, DeviceBackupScope } from '../../lib/httpDeviceImaging';
import { revealLocalDeviceBackupFile, selectLocalDeviceBackupDestination } from '../../lib/nativeDeviceImaging';
import type { FileLocation } from '../../lib/storageLocations';
import type { JobState } from '../../lib/transport';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { PickerController } from '../dialogs/picker';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import { DeviceTargetSelection, type DeviceTargetTab } from './deviceTargetSelection.svelte';

export type BackupPhase = 'setup' | 'inspecting' | 'running' | 'cancelling' | 'complete' | 'cancelled' | 'error';

function sanitizeFileStem(raw: string): string {
    const cleaned = raw
        .trim()
        .replace(/[^A-Za-z0-9._-]+/g, '_')
        .replace(/^_+|_+$/g, '');
    return cleaned.slice(0, 48) || 'device_backup';
}

export class DeviceBackupWorkflow {
    readonly selection: DeviceTargetSelection;
    visible = $state(false);
    phase = $state<BackupPhase>('setup');
    inspection = $state<DeviceBackupInspection | null>(null);
    scope = $state<DeviceBackupScope>('LOGICAL_SFS');
    destinationKind = $state<'computer' | 'workspace'>('computer');
    localCandidateId = $state('');
    localDisplayPath = $state('');
    workspaceDestination = $state<FileLocation | null>(null);
    computeSha256 = $state(true);
    jobId = $state<number | null>(null);
    phaseLabel = $state('Reading physical media…');
    completedBytes = $state(0);
    totalBytes = $state(0);
    startedAtMs = $state(0);
    revealToken = $state('');
    result = $state<DeviceBackupResult | null>(null);
    cancelledBytes = $state(0);
    error = $state('');
    status = $state('');
    copiedSha = $state(false);

    constructor(
        private readonly service: DeviceService,
        private readonly images: ImageSessionWorkflow,
        private readonly picker?: PickerController,
    ) {
        this.selection = new DeviceTargetSelection(service, () => {
            this.inspection = null;
            this.error = '';
            this.status = '';
        });
    }

    get imaging() {
        return this.service.imaging;
    }

    get locked(): boolean {
        return ['running', 'cancelling'].includes(this.phase);
    }

    get busy() {
        return (
            this.selection.busy ||
            this.phase === 'inspecting' ||
            this.phase === 'running' ||
            this.phase === 'cancelling'
        );
    }

    get canDismiss() {
        return !['inspecting', 'running', 'cancelling'].includes(this.phase) && !this.selection.busy;
    }

    get effectiveTotalBytes(): number {
        if (!this.inspection) return this.selection.target?.sizeBytes ?? 0;
        if (
            this.scope === 'LOGICAL_SFS' &&
            this.inspection.sfsExtent.available &&
            this.inspection.sfsExtent.sizeBytes
        ) {
            return this.inspection.sfsExtent.sizeBytes;
        }
        return this.inspection.rawExtent.sizeBytes;
    }

    get destinationDisplay(): string {
        if (this.destinationKind === 'computer') return this.localDisplayPath;
        return this.workspaceDestination?.displayName ?? '';
    }

    get hasDestination(): boolean {
        return this.destinationKind === 'computer'
            ? Boolean(this.localCandidateId && this.localDisplayPath)
            : Boolean(this.workspaceDestination);
    }

    get canStart(): boolean {
        return Boolean(
            this.imaging &&
            this.phase === 'setup' &&
            !this.busy &&
            this.selection.connection &&
            this.selection.target &&
            this.inspection &&
            this.hasDestination &&
            (this.scope === 'FULL_RAW' || this.inspection.sfsExtent.available),
        );
    }

    get suggestedFileName(): string {
        const model = this.selection.connection?.candidate.model || 'a_series_card';
        const target = this.selection.target;
        const scsiPart = target?.scsi ? `_scsi${target.scsi.id}` : '';
        const date = new Date().toISOString().slice(0, 10);
        const ext = this.scope === 'LOGICAL_SFS' ? 'hds' : 'img';
        return `${sanitizeFileStem(model)}${scsiPart}_${date}.${ext}`;
    }

    async open(borrowed?: { session: DeviceSession; targetId: string }): Promise<void> {
        if (this.visible || this.busy) return;
        this.visible = true;
        this.phase = 'setup';
        this.inspection = null;
        this.scope = 'LOGICAL_SFS';
        this.destinationKind = '__TAURI_INTERNALS__' in window ? 'computer' : 'workspace';
        this.localCandidateId = '';
        this.localDisplayPath = '';
        this.workspaceDestination = null;
        this.computeSha256 = true;
        this.jobId = null;
        this.completedBytes = 0;
        this.totalBytes = 0;
        this.revealToken = '';
        this.result = null;
        this.cancelledBytes = 0;
        this.error = '';
        this.status = '';
        this.copiedSha = false;
        await this.selection.initialize(borrowed);
        if (this.selection.connection && this.selection.target) {
            await this.inspect();
        }
    }

    async activateTab(tab: DeviceTargetTab): Promise<void> {
        await this.selection.activate(tab);
    }

    async selectCandidate(candidateId: string): Promise<void> {
        await this.selection.select(candidateId);
        if (this.selection.connection && this.selection.target) {
            await this.inspect();
        }
    }

    async selectTarget(targetId: string): Promise<void> {
        this.selection.selectTarget(targetId);
        if (this.selection.connection && this.selection.target) {
            await this.inspect();
        }
    }

    async inspect(): Promise<void> {
        const imaging = this.imaging;
        if (!imaging || !this.selection.connection || !this.selection.target || this.busy) return;
        this.phase = 'inspecting';
        this.error = '';
        this.status = 'Inspecting media layout…';
        try {
            const inspected = await imaging.inspectBackup(
                this.selection.connection.sessionId,
                this.selection.target.id,
                (progress) => {
                    if (progress.label) this.status = progress.label;
                },
            );
            this.inspection = inspected;
            this.scope = inspected.recommendedScope;
            this.status = '';
        } catch (error) {
            this.error = userFacingMessage(error);
            this.status = this.error;
        } finally {
            if (this.phase === 'inspecting') this.phase = 'setup';
        }
    }

    setScope(scope: DeviceBackupScope): void {
        if (this.busy) return;
        if (scope === 'LOGICAL_SFS' && !this.inspection?.sfsExtent.available) return;
        this.scope = scope;
    }

    setDestinationKind(kind: 'computer' | 'workspace'): void {
        if (this.busy) return;
        this.destinationKind = kind;
    }

    async browseDestination(): Promise<void> {
        if (this.busy) return;
        this.error = '';
        if (this.destinationKind === 'computer') {
            try {
                const picked = await selectLocalDeviceBackupDestination(
                    this.suggestedFileName,
                    this.scope,
                    this.localDisplayPath || null,
                );
                if (!picked) return;
                this.localCandidateId = picked.candidateId;
                this.localDisplayPath = picked.displayPath;
            } catch (error) {
                this.error = userFacingMessage(error);
            }
            return;
        }
        if (!this.picker) return;
        const extensions = this.scope === 'LOGICAL_SFS' ? ['hds', 'hda'] : ['img', 'hds', 'bin'];
        const chosen = await this.picker.chooseLocation(
            'save-file',
            'Choose backup image destination',
            extensions,
            this.suggestedFileName,
            { parentDialog: 'device-backup', requireWritableDirectory: true },
        );
        if (chosen?.kind === 'server-file') {
            this.workspaceDestination = chosen;
        }
    }

    async start(): Promise<void> {
        const imaging = this.imaging;
        if (!this.canStart || !imaging || !this.selection.connection || !this.selection.target) return;
        this.phase = 'running';
        this.error = '';
        this.result = null;
        this.completedBytes = 0;
        this.totalBytes = this.effectiveTotalBytes;
        this.startedAtMs = Date.now();
        this.phaseLabel = 'Reading physical media…';
        this.status = 'Starting backup…';
        this.revealToken = '';
        try {
            let job: JobState;
            if (this.destinationKind === 'computer') {
                const started = await imaging.startLocalBackup({
                    candidateId: this.localCandidateId,
                    sessionId: this.selection.connection.sessionId,
                    targetId: this.selection.target.id,
                    scope: this.scope,
                    overwrite: true,
                    computeSha256: this.computeSha256,
                });
                job = started.job;
                this.revealToken = started.revealToken;
            } else {
                job = await imaging.startWorkspaceBackup({
                    sessionId: this.selection.connection.sessionId,
                    targetId: this.selection.target.id,
                    scope: this.scope,
                    file: this.workspaceDestination!.reference,
                    overwrite: false,
                    computeSha256: this.computeSha256,
                });
            }
            this.jobId = job.jobId;
            this.applyProgress(job);
            const finalJob = await imaging.wait(job.jobId, (update) => this.applyProgress(update));
            this.jobId = null;
            if (finalJob.status === 'completed' && finalJob.result) {
                this.result = finalJob.result as DeviceBackupResult;
                this.completedBytes = this.result.bytesRead;
                this.totalBytes = this.result.bytesRead;
                this.phase = 'complete';
                this.status = 'Backup complete';
            } else if (finalJob.status === 'cancelled' || finalJob.errorCode === 'operation_cancelled') {
                this.cancelledBytes = this.completedBytes;
                this.phase = 'cancelled';
                this.status = 'Backup cancelled cleanly';
            } else {
                this.error = finalJob.error || 'Backup failed';
                this.phase = 'error';
                this.status = 'Backup failed';
            }
        } catch (error) {
            this.jobId = null;
            this.error = userFacingMessage(error);
            this.phase = 'error';
            this.status = 'Backup failed';
        }
    }

    async cancel(): Promise<void> {
        if (this.phase !== 'running' || this.jobId === null || !this.imaging) return;
        this.phase = 'cancelling';
        this.status = 'Cancelling after current 1 MiB chunk…';
        try {
            await this.imaging.cancel(this.jobId);
        } catch (error) {
            if (this.phase === 'cancelling') this.phase = 'running';
            this.status = userFacingMessage(error);
        }
    }

    async copySha256(): Promise<void> {
        if (!this.result?.sha256 || !navigator.clipboard?.writeText) return;
        try {
            await navigator.clipboard.writeText(this.result.sha256);
            this.copiedSha = true;
            setTimeout(() => (this.copiedSha = false), 1500);
        } catch {
            // Clipboard unavailable in restricted contexts.
        }
    }

    async revealResult(): Promise<void> {
        if (!this.revealToken) return;
        try {
            await revealLocalDeviceBackupFile(this.revealToken);
        } catch (error) {
            this.status = userFacingMessage(error);
        }
    }

    async openWorkspaceResult(): Promise<void> {
        if (!this.workspaceDestination) return;
        const target = this.workspaceDestination;
        await this.close();
        await this.images.open([target]);
    }

    async backToSetup(): Promise<void> {
        this.phase = 'setup';
        this.error = '';
        this.status = '';
        if (this.selection.connection?.invalidated) {
            await this.selection.refresh();
        }
    }

    async close(): Promise<void> {
        if (!this.canDismiss) return;
        if (!(await this.selection.release())) return;
        this.visible = false;
        this.inspection = null;
        this.result = null;
        this.error = '';
        this.status = '';
    }

    private applyProgress(job: JobState): void {
        const p = job.progress;
        if (!p) return;
        if (p.completed !== undefined) this.completedBytes = p.completed;
        if (p.total !== undefined && p.total > 0) this.totalBytes = p.total;
        const label = p.label || '';
        if (/publish|flush/i.test(label)) {
            this.phaseLabel = 'Flushing and publishing image…';
        } else if (label) {
            this.phaseLabel = label.endsWith('…') ? label : `${label}…`;
        }
        this.status = this.phaseLabel;
    }
}
