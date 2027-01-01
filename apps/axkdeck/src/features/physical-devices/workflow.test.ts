import { deviceIdentity } from '../../test/deviceFixture';
import { describe, expect, it, vi } from 'vitest';
import { DeviceWorkflow } from './workflow.svelte';
import { AxklibApiError } from '../../lib/httpErrors';
import type { DeviceService, DeviceSession } from '../../lib/httpDevices';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';

const connection: DeviceSession = {
    sessionId: 'owned',
    candidate: {
        identity: deviceIdentity,
        id: 'candidate',
        model: 'Test',
        serial: '1',
        sizeBytes: 1024,
        sectorSize: 512,
        removable: true,
        hostVolumes: [],
    },
    targets: [
        {
            recoveryConfirmationText: 'RESTORE /dev/synthetic',
            id: 'disk',
            label: 'Disk',
            sizeBytes: 1024,
            offsetBytes: 0,
            scsi: null,
            sectorSize: 512,
            readOnly: false,
            notices: [],
        },
    ],
    writesSupported: true,
    writesAuthorized: false,
    invalidated: false,
};
function fixture() {
    const service = {
        available: vi.fn(async () => true),
        inspectXml: vi.fn(),
        list: vi.fn(async () => ({ devices: [connection.candidate], writesSupported: true })),
        connect: vi.fn(async () => connection),
        inspectContents: vi.fn(),
        status: vi.fn(async () => connection),
        close: vi.fn(async () => {}),
        authorize: vi.fn(async () => {}),
        abandon: vi.fn(async (operationId: string) => ({
            operationId,
            kind: 'EDIT' as const,
            state: 'ABANDONED' as const,
            model: 'Test',
            serial: '1',
            targetLabel: 'Disk',
            targetSize: 1024,
        })),
        recover: vi.fn(async () => {}),
        operations: vi.fn(async () => ({ operations: [], uncertain: [] })),
    } satisfies DeviceService;
    const images = {
        location: { kind: 'device', reference: { sessionId: 'owned', targetId: 'disk' }, displayName: 'Test' },
        imageFormat: 'sfs',
        refresh: vi.fn(async () => {}),
        setStatus: vi.fn(),
        open: vi.fn(async () => {}),
    } as unknown as ImageSessionWorkflow;
    return { service, images, workflow: new DeviceWorkflow(service, images) };
}
describe('physical device workflow', () => {
    it('does not touch devices during construction and requires an explicit connection and target selection', async () => {
        const { workflow, service } = fixture();
        expect(service.list).not.toHaveBeenCalled();
        await workflow.show();
        expect(workflow.candidateId).toBe('');
        expect(service.connect).not.toHaveBeenCalled();
        workflow.candidateId = 'candidate';
        await workflow.connect();
        expect(workflow.targetId).toBe('');
        expect(service.authorize).not.toHaveBeenCalled();
        await workflow.close();
        expect(service.close).toHaveBeenCalledWith('owned');
    });
    it('never borrows or authorizes the active image connection for recovery', async () => {
        const { workflow, service } = fixture();
        await workflow.show();
        expect(workflow.connection).toBeNull();
        expect(service.status).not.toHaveBeenCalled();
        expect(service.authorize).not.toHaveBeenCalled();
        await workflow.close();
        expect(service.close).not.toHaveBeenCalled();
    });
    it('never reconnects or reopens automatically after explicit recovery', async () => {
        const { workflow, service, images } = fixture();
        workflow.mode = 'recovery';
        workflow.connection = connection;
        workflow.targetId = 'disk';
        workflow.recoveryId = 'interrupted';
        workflow.acknowledged = true;
        await workflow.recover();
        expect(service.recover).toHaveBeenCalledWith('interrupted', 'owned', 'disk', undefined, expect.any(Function));
        expect(service.close).toHaveBeenCalledWith('owned');
        expect(images.open).not.toHaveBeenCalled();
        expect(workflow.connection).toBeNull();
    });
    it('requires new typed consent whenever a recovery operation or target changes', async () => {
        const { workflow, service } = fixture();
        workflow.mode = 'recovery';
        workflow.connection = connection;
        workflow.operations = ['first', 'second'].map((operationId) => ({
            operationId,
            kind: 'FORMAT',
            state: 'RECOVERY_REQUIRED',
            model: 'Test',
            serial: '1',
            targetLabel: 'Disk',
            targetSize: 1024,
        }));
        workflow.selectTarget('disk');
        workflow.selectOperation('first');
        workflow.confirmationText = connection.targets[0]!.recoveryConfirmationText;
        workflow.dataLossAcknowledged = workflow.acknowledged = true;
        expect(workflow.canRecover).toBe(true);
        workflow.selectOperation('second');
        expect(workflow.canRecover).toBe(false);
        expect(workflow.confirmationText).toBe('');
        expect(workflow.dataLossAcknowledged).toBe(false);
        expect(workflow.acknowledged).toBe(false);
        workflow.confirmationText = connection.targets[0]!.recoveryConfirmationText;
        workflow.dataLossAcknowledged = workflow.acknowledged = true;
        workflow.selectTarget('disk');
        await workflow.recover();
        expect(service.recover).not.toHaveBeenCalled();
    });
    it('handles torn-sector rollback by closing the invalidated session and requiring explicit torn-sector consent on retry', async () => {
        const { workflow, service } = fixture();
        workflow.mode = 'recovery';
        workflow.candidates = [connection.candidate];
        workflow.operations = [
            {
                operationId: 'torn-op',
                kind: 'EDIT',
                state: 'RECOVERY_REQUIRED',
                model: 'Test',
                serial: '1',
                targetLabel: 'Disk',
                targetSize: 1024,
            },
        ];
        workflow.candidateId = 'candidate';
        await workflow.connect();
        workflow.selectTarget('disk');
        workflow.selectOperation('torn-op');
        workflow.acknowledged = true;
        service.recover.mockRejectedValueOnce(
            new AxklibApiError('device_recovery_torn_sectors', 'Torn patched sectors detected', 409),
        );
        await workflow.recover();
        expect(workflow.tornSectorsDetected).toBe(true);
        expect(workflow.connection).toBeNull();
        expect(service.close).toHaveBeenCalledWith('owned');

        await workflow.connect();
        workflow.selectTarget('disk');
        workflow.acknowledged = true;
        expect(workflow.tornSectorsDetected).toBe(true);
        expect(workflow.canRecover).toBe(false);
        workflow.allowTornPatchedSectors = true;
        expect(workflow.canRecover).toBe(true);
        await workflow.recover();
        expect(service.recover).toHaveBeenLastCalledWith(
            'torn-op',
            'owned',
            'disk',
            { allowTornPatchedSectors: true },
            expect.any(Function),
        );
        expect(workflow.tornSectorsDetected).toBe(false);
    });
    it('requires checkbox and exact ABANDON confirmation before abandoning an interrupted operation', async () => {
        const { workflow, service } = fixture();
        workflow.mode = 'recovery';
        workflow.operations = [
            {
                operationId: 'stuck-op',
                kind: 'EDIT',
                state: 'RECOVERY_REQUIRED',
                model: 'Test',
                serial: '1',
                targetLabel: 'Disk',
                targetSize: 1024,
            },
        ];
        workflow.selectOperation('stuck-op');
        workflow.openAbandon();
        expect(workflow.abandonModalOpen).toBe(true);
        expect(workflow.canAbandon).toBe(false);
        workflow.abandonAcknowledged = true;
        workflow.abandonConfirmationText = 'abandon';
        expect(workflow.canAbandon).toBe(false);
        workflow.abandonConfirmationText = 'ABANDON';
        expect(workflow.canAbandon).toBe(true);
        await workflow.confirmAbandon();
        expect(service.abandon).toHaveBeenCalledWith('stuck-op');
        expect(workflow.abandonModalOpen).toBe(false);
        expect(workflow.recoveryId).toBe('');
    });
    it('tracks live USB hardware state and upgrades Read-Only to Read & Write without ejecting', async () => {
        const { workflow, service, images } = fixture();
        await workflow.live.sync(images.location);
        expect(workflow.live.access).toBe('read-only');
        expect(workflow.live.canAuthorizeWrites).toBe(true);
        workflow.live.openUpgradeModal();
        expect(workflow.live.upgradeModalOpen).toBe(true);
        workflow.live.upgradeAcknowledged = true;

        service.authorize.mockRejectedValueOnce(new Error('UAC cancelled'));
        await workflow.live.confirmUpgrade();
        expect(workflow.live.access).toBe('read-only');
        expect(workflow.live.upgradeError).toContain('UAC cancelled');
        expect(workflow.live.capabilityVersion).toBe(0);

        service.status.mockResolvedValueOnce({ ...connection, writesAuthorized: true });
        await workflow.live.confirmUpgrade();
        expect(service.authorize).toHaveBeenCalledWith('owned', 'disk', expect.any(Function));
        expect(images.refresh).toHaveBeenCalledOnce();
        expect(workflow.live.access).toBe('read-write');
        expect(workflow.live.canAuthorizeWrites).toBe(false);
        expect(workflow.live.capabilityVersion).toBe(1);
        expect(workflow.live.upgradeModalOpen).toBe(false);
    });
    it('disables inline Read & Write upgrade for non-SFS physical media', async () => {
        const { workflow, images } = fixture();
        (images as unknown as { imageFormat: string }).imageFormat = 'iso9660';
        await workflow.live.sync(images.location);
        expect(workflow.live.access).toBe('read-only');
        expect(workflow.live.canAuthorizeWrites).toBe(false);
    });
    it('resets stale R/W state immediately when switching physical devices even if status fails', async () => {
        const { workflow, service } = fixture();
        service.status.mockResolvedValueOnce({ ...connection, writesAuthorized: true });
        await workflow.live.sync({
            kind: 'device',
            reference: { sessionId: 'owned', targetId: 'disk' },
            displayName: 'Card A',
        });
        expect(workflow.live.access).toBe('read-write');
        expect(workflow.live.model).toBe('Test');

        service.status.mockRejectedValueOnce(new Error('Temporary status error'));
        await workflow.live.sync({
            kind: 'device',
            reference: { sessionId: 'second-device', targetId: 'disk' },
            displayName: 'Card B',
        });
        expect(workflow.live.access).toBe('read-only');
        expect(workflow.live.model).toBe('');
        expect(workflow.live.serial).toBe('');
        expect(workflow.live.canAuthorizeWrites).toBe(false);
        expect(workflow.live.upgradeModalOpen).toBe(false);
    });
    it('ignores late confirmUpgrade completion after switching away and reports disconnected sessions', async () => {
        const { workflow, service, images } = fixture();
        await workflow.live.sync(images.location);
        workflow.live.openUpgradeModal();
        workflow.live.upgradeAcknowledged = true;

        let finishAuth!: () => void;
        service.authorize.mockImplementationOnce(
            () =>
                new Promise<void>((resolve) => {
                    finishAuth = resolve;
                }),
        );
        const upgrading = workflow.live.confirmUpgrade();
        await workflow.live.sync(null);
        finishAuth();
        await upgrading;
        expect(workflow.live.access).toBeNull();
        expect(workflow.live.capabilityVersion).toBe(0);
        expect(images.refresh).not.toHaveBeenCalled();

        await workflow.live.sync(images.location);
        workflow.live.openUpgradeModal();
        workflow.live.upgradeAcknowledged = true;
        service.authorize.mockRejectedValueOnce(new Error('Device unplugged'));
        service.status.mockResolvedValueOnce({ ...connection, invalidated: true });
        await workflow.live.confirmUpgrade();
        expect(workflow.live.upgradeStatus).toContain('disconnected');
    });
});
