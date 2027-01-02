import { describe, expect, it, vi } from 'vitest';
import { fitsCapacity } from '../../test/samplerCapacityFixture';
import { serverFileLocation } from '../../lib/storageLocations';
import type { ImageSessionPackageImportPlan, ImageTransport, PackageInspection } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import { PackageBatchImportWorkflow } from './packageBatchWorkflow.svelte';
import { PackagePickerHistory } from './packagePickerHistory';

function inspection(
    packageId: string,
    name: string,
    programs: number,
    packageKind: Exclude<PackageInspection['packageKind'], 'BUNDLE'> = 'VOLUME',
): PackageInspection {
    const rootKind = packageKind === 'SEQUENCE' ? 'SEQU' : packageKind;
    return {
        schemaVersion: '1.0',
        packageId,
        packageKind,
        requiredExtension: packageKind === 'VOLUME' ? '.axkvol' : '.axkprg',
        sourceMediaKind: 'SFS',
        valid: true,
        payloadsVerified: true,
        totalPayloadBytes: programs * 100,
        roots: [{ kind: rootKind, displayName: name, nodeIds: [] }],
        objects: Array.from({ length: programs }, (_, index) => ({
            nodeId: `${packageId}-${index}`,
            objectType: 'PROG' as const,
            name: String(index + 1).padStart(3, '0'),
            payloadSha256: '',
            normalizedSha256: '',
            semanticSha256: null,
            audioSha256: null,
            payloadSizeBytes: 100,
        })),
        relationships: [],
        relationshipCount: 0,
        issues: [],
    };
}

function plan(names: string[], token: string): ImageSessionPackageImportPlan {
    return {
        schemaVersion: '1.0',
        imageId: 'image-1',
        documentId: 'document-a-series-source-1',
        sourceMemberId: 'source-1',
        revision: 1,
        planToken: token,
        capacity: fitsCapacity,
        expiresInSeconds: 600,
        planId: `${token}-id`,
        targetKind: 'SFS',
        targetSnapshotId: 'snapshot-1',
        packages: names.map((name, packageIndex) => ({
            packageIndex,
            packageId: `package-${packageIndex}`,
            sourceVolumeName: 'Drums',
            destinationVolumeName: name,
            objectCount: packageIndex + 1,
            payloadBytes: (packageIndex + 1) * 100,
            objectCounts: {
                programs: packageIndex + 1,
                sampleBanks: 0,
                samples: 0,
                waveData: 0,
                sequences: 0,
            },
        })),
        valid: true,
        warnings: [],
        conflicts: [],
        actions: [],
        opaqueSequences: [],
        programAssignmentAdjustments: [],
        programSlotPlacements: [],
        allocation: [],
        sfsIndexCapacity: [],
    };
}

describe('PackageBatchImportWorkflow', () => {
    it('clears a shared existing volume without planning when its partition changes', () => {
        const firstVolume: DiskTreeItem = {
            id: 'volume-0',
            name: 'First',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const secondVolume: DiskTreeItem = {
            id: 'volume-1',
            name: 'Second',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 1,
        };
        const planImagePackageImport = vi.fn();
        const workflow = new PackageBatchImportWorkflow({
            transport: { planImagePackageImport } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker: new PickerController(() => undefined),
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn(),
            refreshSession: vi.fn(),
            setStatus: vi.fn(),
            sourceItems: () => [firstVolume, secondVolume],
        });

        workflow.open(firstVolume);
        workflow.setDestinationPartition(1);

        expect(workflow.request).toMatchObject({
            destinationStrategy: 'shared',
            destinationMode: 'existing',
            destinationPartitionIndex: 1,
            destinationVolumeName: '',
            plan: null,
        });
        expect(planImagePackageImport).not.toHaveBeenCalled();
    });

    it('waits for an explicit conflict check after loading packages', async () => {
        const sources = [serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol')];
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['One'], 'explicit-plan'));
        const picker = new PickerController(() => undefined);
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 0,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        expect(planImagePackageImport).not.toHaveBeenCalled();
        expect(workflow.request).toMatchObject({
            plan: null,
            status: 'ready',
            hasUnvalidatedChanges: true,
        });

        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(1);
        expect(workflow.request?.plan?.planToken).toBe('explicit-plan');

        const itemId = workflow.request!.items[0].id;
        workflow.opaqueSequenceAction(itemId, 'sequence-1', 'SKIP');
        workflow.setDestinationPartition(1);
        await Promise.resolve();

        expect(planImagePackageImport).toHaveBeenCalledTimes(1);
        expect(workflow.request).toMatchObject({
            plan: null,
            status: 'ready',
            hasUnvalidatedChanges: true,
        });
    });

    it('checks suggested Program slots once within an explicit batch conflict check', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'pads-1.axkvol' }, 'pads-1.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'pads-2.axkvol' }, 'pads-2.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'pads-3.axkvol' }, 'pads-3.axkvol'),
        ];
        const suggestedPlan = plan(['Pads 1', 'Pads 2', 'Pads 3'], 'suggested-plan');
        suggestedPlan.valid = false;
        suggestedPlan.programSlotPlacements = [
            {
                placementId: 'placement-1',
                partitionIndex: 0,
                volumeName: 'Target',
                mode: 'CONTIGUOUS',
                applied: false,
                suggestedStartSlot: 21,
                requiredSlotCount: 3,
                availableSlotCount: 108,
                occupiedRanges: [{ first: 1, last: 20 }],
                sourceRanges: [{ first: 1, last: 3 }],
                destinationRanges: [{ first: 21, last: 23 }],
                mappings: sources.map((_, packageIndex) => ({
                    packageIndex,
                    nodeId: `package-${packageIndex}-0`,
                    sourceSlot: packageIndex + 1,
                    destinationSlot: packageIndex + 21,
                    requiresUserAction: false,
                })),
            },
        ];
        const checkedPlan = plan(['Pads 1', 'Pads 2', 'Pads 3'], 'checked-plan');
        checkedPlan.programSlotPlacements = suggestedPlan.programSlotPlacements.map((placement) => ({
            ...placement,
            applied: true,
        }));
        const planImagePackageImport = vi.fn().mockResolvedValueOnce(suggestedPlan).mockResolvedValueOnce(checkedPlan);
        const picker = new PickerController(() => undefined);
        const volume: DiskTreeItem = {
            id: 'volume-0',
            name: 'Target',
            kind: 'volume',
            childCount: 20,
            partitionIndex: 0,
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi
                    .fn()
                    .mockResolvedValueOnce(inspection('package-0', 'Pads 1', 1))
                    .mockResolvedValueOnce(inspection('package-1', 'Pads 2', 1))
                    .mockResolvedValueOnce(inspection('package-2', 'Pads 3', 1)),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            sourceItems: () => [volume],
        });

        workflow.open(volume);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;
        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(2);
        expect(planImagePackageImport).toHaveBeenNthCalledWith(
            2,
            17,
            sources,
            { kind: 'EXISTING_VOLUME', partitionIndex: 0, volumeName: 'Target' },
            [],
            sources.map((_, packageIndex) => ({
                packageIndex,
                nodeId: `package-${packageIndex}-0`,
                destinationSlot: packageIndex + 21,
            })),
            'suggested-plan',
            [],
            { target: 'A3000' },
        );
        expect(workflow.request).toMatchObject({
            plan: { planToken: 'checked-plan', valid: true },
            status: 'ready',
            hasUnvalidatedChanges: false,
        });
        expect(Object.values(workflow.request!.programSlots)).toEqual([21, 22, 23]);
    });

    it('limits automatic batch Program slot checks to one replacement plan', async () => {
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol');
        const firstPlan = plan(['One'], 'suggested-plan-1');
        firstPlan.valid = false;
        firstPlan.programSlotPlacements = [
            {
                placementId: 'placement-1',
                partitionIndex: 0,
                volumeName: 'One',
                mode: 'CONTIGUOUS',
                applied: false,
                suggestedStartSlot: 5,
                requiredSlotCount: 1,
                availableSlotCount: 124,
                occupiedRanges: [{ first: 1, last: 4 }],
                sourceRanges: [{ first: 1, last: 1 }],
                destinationRanges: [{ first: 5, last: 5 }],
                mappings: [
                    {
                        packageIndex: 0,
                        nodeId: 'package-0-0',
                        sourceSlot: 1,
                        destinationSlot: 5,
                        requiresUserAction: false,
                    },
                ],
            },
        ];
        const secondPlan = {
            ...firstPlan,
            planToken: 'suggested-plan-2',
            planId: 'suggested-plan-2-id',
        };
        const planImagePackageImport = vi.fn().mockResolvedValueOnce(firstPlan).mockResolvedValueOnce(secondPlan);
        const picker = new PickerController(() => undefined);
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
        });

        workflow.open({
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 0,
            partitionIndex: 0,
        });
        const choosing = workflow.chooseWorkspace();
        picker.finish([source]);
        await choosing;
        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(2);
        expect(workflow.request).toMatchObject({
            plan: { planToken: 'suggested-plan-2', valid: false },
            status: 'ready',
            hasUnvalidatedChanges: false,
        });
    });

    it('previews unique server suggestions, replans edited names, and applies one atomic plan', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axkvol' }, 'two.axkvol'),
        ];
        const planImagePackageImport = vi
            .fn()
            .mockResolvedValueOnce(plan(['Drums', 'Drums 2'], 'initial-plan'))
            .mockResolvedValueOnce(plan(['Drums', 'Percussion'], 'renamed-plan'));
        const releaseImagePackageImportPlan = vi.fn().mockResolvedValue(undefined);
        const startImagePackageImport = vi.fn().mockResolvedValue({ jobId: 8, status: 'queued' });
        const transport = {
            inspectPackage: vi
                .fn()
                .mockResolvedValueOnce(inspection('package-0', 'Drums', 1))
                .mockResolvedValueOnce(inspection('package-1', 'Drums', 2)),
            planImagePackageImport,
            releaseImagePackageImportPlan,
            startImagePackageImport,
        } as unknown as ImageTransport;
        const picker = new PickerController(() => undefined);
        const pickerHistory = new PackagePickerHistory();
        const refreshSession = vi.fn().mockResolvedValue(undefined);
        const workflow = new PackageBatchImportWorkflow({
            transport,
            jobs: {
                run: vi.fn(async (start: () => Promise<unknown>) => {
                    await start();
                    return { status: 'completed' };
                }),
            } as unknown as JobController,
            picker,
            pickerHistory,
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus: vi.fn(),
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        expect(planImagePackageImport).not.toHaveBeenCalled();
        await workflow.replan();

        expect(workflow.request?.plan?.packages.map((item) => item.destinationVolumeName)).toEqual([
            'Drums',
            'Drums 2',
        ]);
        expect(planImagePackageImport).toHaveBeenNthCalledWith(
            1,
            17,
            sources,
            {
                kind: 'CREATE_VOLUMES_FROM_HINTS',
                partitionIndex: 0,
                volumeNameOverrides: [],
            },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );

        const secondItemId = workflow.request!.items[1].id;
        workflow.setSelected(secondItemId, false);
        workflow.setSelected(secondItemId, true);
        workflow.renameVolume(secondItemId, 'Percussion');
        expect(workflow.request?.hasUnvalidatedChanges).toBe(true);
        await workflow.replan();
        expect(planImagePackageImport).toHaveBeenNthCalledWith(
            2,
            17,
            sources,
            {
                kind: 'CREATE_VOLUMES_FROM_HINTS',
                partitionIndex: 0,
                volumeNameOverrides: [
                    { packageIndex: 0, volumeName: 'Drums' },
                    { packageIndex: 1, volumeName: 'Percussion' },
                ],
            },
            [],
            [],
            'initial-plan',
            [],
            { target: 'A3000' },
        );
        expect(releaseImagePackageImportPlan).not.toHaveBeenCalled();

        await workflow.apply();
        expect(startImagePackageImport).toHaveBeenCalledWith('renamed-plan');
        expect(refreshSession).toHaveBeenCalledWith({ partitionIndex: 0, volumeName: 'Drums' });
        expect(pickerHistory.lastImportedWorkspaceFile).toEqual({
            rootId: 'workspace',
            relativePath: 'two.axkvol',
        });
        expect(workflow.completion.phase).toBe('completed');
        expect(workflow.completion.summary?.headline).toBe('Packages imported');
        await workflow.close();
        expect(workflow.request).toBeNull();
    });

    it('accumulates multiple object rename drafts before one explicit replan', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axkvol' }, 'two.axkvol'),
        ];
        const planImagePackageImport = vi
            .fn()
            .mockResolvedValueOnce(plan(['One', 'Two'], 'initial-plan'))
            .mockResolvedValueOnce(plan(['One', 'Two'], 'renamed-plan'));
        const picker = new PickerController(() => undefined);
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi
                    .fn()
                    .mockResolvedValueOnce(inspection('package-0', 'One', 1))
                    .mockResolvedValueOnce(inspection('package-1', 'Two', 1)),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        await workflow.replan();

        const [one, two] = workflow.request!.items;
        workflow.rename(one.id, 'sample-1', 'Kick fixed');
        workflow.rename(two.id, 'sample-2', 'Snare fixed');

        expect(workflow.request?.renames).toEqual({
            [`${one.id}:sample-1`]: 'Kick fixed',
            [`${two.id}:sample-2`]: 'Snare fixed',
        });
        expect(planImagePackageImport).toHaveBeenCalledTimes(1);

        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(2);
        expect(planImagePackageImport.mock.calls[1][3]).toEqual([
            { packageIndex: 0, nodeId: 'sample-1', destinationName: 'Kick fixed' },
            { packageIndex: 1, nodeId: 'sample-2', destinationName: 'Snare fixed' },
        ]);
    });

    it('preserves package state while replanning and importing only selected packages', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axkvol' }, 'two.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'three.axkvol' }, 'three.axkvol'),
        ];
        const initialPlan = plan(['One', 'Two', 'Three'], 'initial-plan');
        initialPlan.valid = false;
        const planImagePackageImport = vi
            .fn()
            .mockResolvedValueOnce(initialPlan)
            .mockResolvedValueOnce(plan(['One', 'Three'], 'subset-plan'));
        const releaseImagePackageImportPlan = vi.fn().mockResolvedValue(undefined);
        const startImagePackageImport = vi.fn().mockResolvedValue({ jobId: 9, status: 'queued' });
        const transport = {
            inspectPackage: vi
                .fn()
                .mockResolvedValueOnce(inspection('package-0', 'One', 1))
                .mockResolvedValueOnce(inspection('package-1', 'Two', 1))
                .mockResolvedValueOnce(inspection('package-2', 'Three', 1)),
            planImagePackageImport,
            releaseImagePackageImportPlan,
            startImagePackageImport,
        } as unknown as ImageTransport;
        const picker = new PickerController(() => undefined);
        const pickerHistory = new PackagePickerHistory();
        const setStatus = vi.fn();
        const workflow = new PackageBatchImportWorkflow({
            transport,
            jobs: {
                run: vi.fn(async (start: () => Promise<unknown>) => {
                    await start();
                    return { status: 'completed' };
                }),
            } as unknown as JobController,
            picker,
            pickerHistory,
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus,
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        await workflow.replan();

        const [one, two, three] = workflow.request!.items;
        expect(workflow.request?.items.every((item) => item.selected)).toBe(true);
        workflow.renameVolume(three.id, 'Three edited');
        workflow.setSelected(two.id, false);

        expect(workflow.request?.items).toHaveLength(3);
        expect(workflow.request?.items[1].selected).toBe(false);
        expect(workflow.request?.volumeNames[three.id]).toBe('Three edited');
        expect(workflow.request?.hasUnvalidatedChanges).toBe(true);

        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenNthCalledWith(
            2,
            17,
            [sources[0], sources[2]],
            {
                kind: 'CREATE_VOLUMES_FROM_HINTS',
                partitionIndex: 0,
                volumeNameOverrides: [
                    { packageIndex: 0, volumeName: 'One' },
                    { packageIndex: 1, volumeName: 'Three edited' },
                ],
            },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );
        expect(releaseImagePackageImportPlan).toHaveBeenCalledWith('initial-plan');
        expect(releaseImagePackageImportPlan.mock.invocationCallOrder[0]).toBeLessThan(
            planImagePackageImport.mock.invocationCallOrder[1],
        );
        expect(workflow.destinationName(one.id)).toBe('One');
        expect(workflow.destinationName(two.id)).toBe('Two');
        expect(workflow.destinationName(three.id)).toBe('Three edited');

        await workflow.apply();

        expect(startImagePackageImport).toHaveBeenCalledWith('subset-plan');
        expect(pickerHistory.lastImportedWorkspaceFile).toEqual({
            rootId: 'workspace',
            relativePath: 'three.axkvol',
        });
        expect(setStatus).toHaveBeenCalledWith('Imported 2 packages');
    });

    it('keeps multiple volume packages targeted at the selected existing volume', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axkvol' }, 'two.axkvol'),
        ];
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['Target', 'Target'], 'volume-plan'));
        const picker = new PickerController(() => undefined);
        const volume: DiskTreeItem = {
            id: 'volume-0',
            name: 'Target',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
            children: [volume],
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi
                    .fn()
                    .mockResolvedValueOnce(inspection('package-0', 'One', 1))
                    .mockResolvedValueOnce(inspection('package-1', 'Two', 1)),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            sourceItems: () => [partition],
        });

        workflow.open(volume);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        expect(workflow.request).toMatchObject({
            destinationStrategy: 'shared',
            destinationMode: 'existing',
            destinationPartitionIndex: 0,
            destinationVolumeName: 'Target',
            plan: null,
            hasUnvalidatedChanges: true,
        });
        expect(workflow.canUseSeparateVolumes()).toBe(true);
        expect(planImagePackageImport).not.toHaveBeenCalled();

        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledWith(
            17,
            sources,
            { kind: 'EXISTING_VOLUME', partitionIndex: 0, volumeName: 'Target' },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );
    });

    it('plans mixed package kinds into one selected existing volume', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkprg' }, 'one.axkprg'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axksbac' }, 'two.axksbac'),
        ];
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['Target', 'Target'], 'mixed-plan'));
        const picker = new PickerController(() => undefined);
        const volume: DiskTreeItem = {
            id: 'volume-0',
            name: 'Target',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
            children: [volume],
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi
                    .fn()
                    .mockResolvedValueOnce(inspection('package-0', 'Program', 1, 'PROGRAM'))
                    .mockResolvedValueOnce(inspection('package-1', 'Bank', 0, 'SBAC')),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            sourceItems: () => [partition],
        });

        workflow.open(volume);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        await workflow.replan();

        expect(workflow.request?.destinationStrategy).toBe('shared');
        expect(workflow.canUseSeparateVolumes()).toBe(false);
        expect(planImagePackageImport).toHaveBeenCalledWith(
            17,
            sources,
            { kind: 'EXISTING_VOLUME', partitionIndex: 0, volumeName: 'Target' },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );
    });

    it('plans multiple portable packages into one explicitly named new volume', async () => {
        const sources = [
            serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkprg' }, 'one.axkprg'),
            serverFileLocation({ rootId: 'workspace', relativePath: 'two.axksbnk' }, 'two.axksbnk'),
        ];
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['Combined', 'Combined'], 'shared-plan'));
        const picker = new PickerController(() => undefined);
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 0,
            partitionIndex: 0,
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi
                    .fn()
                    .mockResolvedValueOnce(inspection('package-0', 'Program', 1, 'PROGRAM'))
                    .mockResolvedValueOnce(inspection('package-1', 'Sample', 0, 'SBNK')),
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: {} as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession: vi.fn().mockResolvedValue(undefined),
            setStatus: vi.fn(),
            sourceItems: () => [partition],
        });

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish(sources);
        await choosing;

        expect(workflow.request?.destinationStrategy).toBe('shared');
        expect(workflow.request?.destinationMode).toBe('create');
        expect(workflow.canUseSeparateVolumes()).toBe(false);
        workflow.setDestinationVolumeName('Combined');
        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(1);
        expect(planImagePackageImport).toHaveBeenCalledWith(
            17,
            sources,
            { kind: 'CREATE_VOLUME', partitionIndex: 0, volumeName: 'Combined' },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );
    });

    it('refreshes and waits for an explicit conflict check when the image changed before apply', async () => {
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol');
        const planImagePackageImport = vi
            .fn()
            .mockResolvedValueOnce(plan(['One'], 'stale-plan'))
            .mockResolvedValueOnce(plan(['One'], 'fresh-plan'));
        const releaseImagePackageImportPlan = vi.fn().mockResolvedValue(undefined);
        const refreshSession = vi.fn().mockResolvedValue(undefined);
        const setStatus = vi.fn();
        const picker = new PickerController(() => undefined);
        const transport = {
            inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
            planImagePackageImport,
            releaseImagePackageImportPlan,
            startImagePackageImport: vi.fn().mockResolvedValue({ jobId: 10, status: 'queued' }),
        } as unknown as ImageTransport;
        const workflow = new PackageBatchImportWorkflow({
            transport,
            jobs: {
                run: vi.fn(async (start: () => Promise<unknown>) => {
                    await start();
                    return {
                        status: 'failed',
                        errorCode: 'image_revision_stale',
                        error: 'image session revision changed',
                    };
                }),
            } as unknown as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus,
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish([source]);
        await choosing;
        await workflow.replan();
        await workflow.apply();

        expect(refreshSession).toHaveBeenCalledWith({ partitionIndex: 0 });
        expect(releaseImagePackageImportPlan).toHaveBeenCalledWith('stale-plan');
        expect(planImagePackageImport).toHaveBeenCalledTimes(1);
        expect(workflow.request).toMatchObject({
            plan: null,
            status: 'ready',
            hasUnvalidatedChanges: true,
        });
        expect(setStatus).toHaveBeenLastCalledWith('Image changed; review the import again');

        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledTimes(2);
        expect(planImagePackageImport).toHaveBeenLastCalledWith(
            17,
            [source],
            {
                kind: 'CREATE_VOLUMES_FROM_HINTS',
                partitionIndex: 0,
                volumeNameOverrides: [{ packageIndex: 0, volumeName: 'One' }],
            },
            [],
            [],
            undefined,
            [],
            { target: 'A3000' },
        );
        expect(workflow.request?.plan?.planToken).toBe('fresh-plan');
        expect(workflow.request?.status).toBe('ready');
    });

    it('retains an already-submitted job until checking its status confirms completion', async () => {
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol');
        const refreshSession = vi.fn().mockResolvedValue(undefined);
        const setStatus = vi.fn();
        const picker = new PickerController(() => undefined);
        const transport = {
            inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
            planImagePackageImport: vi.fn().mockResolvedValue(plan(['One'], 'uncertain-plan')),
            releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            startImagePackageImport: vi.fn().mockResolvedValue({ jobId: 11, status: 'queued' }),
            waitForJob: vi.fn().mockResolvedValue({ jobId: 11, status: 'completed' }),
        } as unknown as ImageTransport;
        const workflow = new PackageBatchImportWorkflow({
            transport,
            jobs: {
                run: vi.fn(async (start: () => Promise<unknown>) => {
                    await start();
                    throw new Error('job result violated its declared schema');
                }),
            } as unknown as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus,
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };

        workflow.open(partition);
        const choosing = workflow.chooseWorkspace();
        picker.finish([source]);
        await choosing;
        await workflow.replan();
        await workflow.apply();

        expect(refreshSession).not.toHaveBeenCalled();
        expect(workflow.completion.phase).toBe('unconfirmed');
        expect(workflow.request?.status).toBe('applying');
        await workflow.recoverCompletion();
        expect(transport.waitForJob).toHaveBeenCalledWith(11, expect.any(Function));
        expect(refreshSession).toHaveBeenCalledWith({ partitionIndex: 0, volumeName: 'One' });
        expect(workflow.completion.phase).toBe('completed');
        expect(setStatus).toHaveBeenLastCalledWith('Imported 1 packages');
        await workflow.close();
        expect(workflow.request).toBeNull();
    });

    it('opens staged ConvertWithMoss volumes directly in PackageBatchImportWorkflow and releases staging on close', async () => {
        const releaseConvertWithMossStagedImport = vi.fn().mockResolvedValue(undefined);
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['Grand Piano'], 'cwm-plan'));
        const transport = {
            planImagePackageImport,
            releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            releaseConvertWithMossStagedImport,
        } as unknown as ImageTransport;
        const workflow = new PackageBatchImportWorkflow({
            transport,
            jobs: {} as JobController,
            picker: new PickerController(() => undefined),
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 17,
            invalidateSession: vi.fn(),
            refreshSession: vi.fn(),
            setStatus: vi.fn(),
        });
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
        };
        const stagedVolume = {
            stagedItemId: 'vol-1',
            sourceImageIndex: 0,
            sourceFilename: 'Grand Piano.hds',
            packageKind: 'VOLUME' as const,
            rootKind: 'VOLUME' as const,
            displayName: 'Grand Piano',
            sourceVolumeName: 'Grand Piano',
            parentVolumeItemId: null,
            objectCount: 2,
            objectCounts: { programs: 1, sampleBanks: 0, samples: 1, waveData: 0, sequences: 0 },
            totalPayloadBytes: 4096,
            valid: true,
            issues: [],
        };
        const stagedProgram = {
            stagedItemId: 'prog-1',
            sourceImageIndex: 0,
            sourceFilename: 'Grand Piano.hds',
            packageKind: 'PROGRAM' as const,
            rootKind: 'PROG' as const,
            displayName: '001 Grand Piano',
            sourceVolumeName: 'Grand Piano',
            parentVolumeItemId: 'vol-1',
            objectCount: 2,
            objectCounts: { programs: 1, sampleBanks: 0, samples: 1, waveData: 0, sequences: 0 },
            totalPayloadBytes: 4096,
            valid: true,
            issues: [],
        };

        workflow.openStagedConvertWithMoss({
            stagedImportId: 'staged-42',
            sourceFormatLabel: 'SoundFont 2',
            libraryName: 'Grand Piano',
            volumes: [stagedVolume],
            items: [stagedProgram],
            warnings: ['Normalized sample rate'],
            target: partition,
        });

        expect(workflow.request?.stagedConvertWithMossOrigin).toEqual({
            stagedImportId: 'staged-42',
            sourceFormatLabel: 'SoundFont 2',
            libraryName: 'Grand Piano',
            volumes: [stagedVolume],
            items: [stagedProgram],
            granularity: 'volumes',
            warnings: ['Normalized sample rate'],
        });
        expect(workflow.request?.items).toHaveLength(1);
        expect(workflow.request?.items[0]?.source).toEqual({
            kind: 'staged-convert-with-moss',
            reference: {
                stagedImportId: 'staged-42',
                stagedItemIds: ['vol-1'],
            },
            displayName: 'Grand Piano',
        });

        await workflow.replan();
        expect(planImagePackageImport).toHaveBeenCalledWith(
            17,
            [
                {
                    kind: 'staged-convert-with-moss',
                    reference: {
                        stagedImportId: 'staged-42',
                        stagedItemIds: ['vol-1'],
                    },
                    displayName: 'Grand Piano',
                },
            ],
            expect.objectContaining({ kind: 'CREATE_VOLUMES_FROM_HINTS', partitionIndex: 0 }),
            expect.any(Array),
            expect.any(Array),
            undefined,
            expect.any(Array),
            expect.any(Object),
        );

        await workflow.close();
        expect(releaseConvertWithMossStagedImport).toHaveBeenCalledWith('staged-42');
        expect(workflow.request).toBeNull();
    });

    it('starts large staged libraries unselected in Programs mode and compiles selected programs into one package per HDS', async () => {
        const planImagePackageImport = vi.fn().mockResolvedValue(plan(['Strings'], 'cwm-bundle-plan'));
        const releaseImagePackageImportPlan = vi.fn().mockResolvedValue(undefined);
        const releaseConvertWithMossStagedImport = vi.fn().mockResolvedValue(undefined);
        const volumeItem: DiskTreeItem = {
            id: 'vol-target',
            name: 'Strings',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const partitionItem: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
            children: [volumeItem],
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                planImagePackageImport,
                releaseImagePackageImportPlan,
                releaseConvertWithMossStagedImport,
            } as never,
            jobs: { run: vi.fn() } as never,
            picker: {} as never,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 21,
            invalidateSession: vi.fn(),
            refreshSession: vi.fn(),
            setStatus: vi.fn(),
            sourceItems: () => [partitionItem],
        });

        const volumes = [
            {
                stagedItemId: 'vol-1',
                sourceImageIndex: 0,
                sourceFilename: 'Akai.hds',
                packageKind: 'VOLUME' as const,
                rootKind: 'VOLUME' as const,
                displayName: 'Akai',
                sourceVolumeName: 'Akai',
                parentVolumeItemId: null,
                objectCount: 200,
                objectCounts: { programs: 40, sampleBanks: 40, samples: 60, waveData: 60, sequences: 0 },
                totalPayloadBytes: 200000,
                valid: true,
                issues: [],
            },
        ];
        const programs = Array.from({ length: 40 }, (_, index) => ({
            stagedItemId: `prog-${index + 1}`,
            sourceImageIndex: 0,
            sourceFilename: 'Akai.hds',
            packageKind: 'PROGRAM' as const,
            rootKind: 'PROG' as const,
            displayName: `Program ${index + 1}`,
            sourceVolumeName: 'Akai',
            parentVolumeItemId: 'vol-1',
            objectCount: 5,
            objectCounts: { programs: 1, sampleBanks: 1, samples: 2, waveData: 1, sequences: 0 },
            totalPayloadBytes: 5000,
            valid: true,
            issues: [],
        }));

        workflow.openStagedConvertWithMoss({
            stagedImportId: 'staged-big',
            sourceFormatLabel: 'Akai S1000 / S3000',
            libraryName: 'Akai',
            volumes,
            items: programs,
            warnings: [],
            target: volumeItem,
        });

        expect(workflow.request?.stagedConvertWithMossOrigin?.granularity).toBe('programs');
        expect(workflow.request?.items).toHaveLength(40);
        expect(workflow.request?.items.every((item) => !item.selected)).toBe(true);
        expect(planImagePackageImport).not.toHaveBeenCalled();

        workflow.setItemsSelected([workflow.request!.items[0]!.id, workflow.request!.items[2]!.id], true);
        await workflow.replan();

        expect(planImagePackageImport).toHaveBeenCalledWith(
            21,
            [
                {
                    kind: 'staged-convert-with-moss',
                    reference: {
                        stagedImportId: 'staged-big',
                        stagedItemIds: ['prog-1', 'prog-3'],
                    },
                    displayName: 'Akai (2 programs)',
                },
            ],
            { kind: 'EXISTING_VOLUME', partitionIndex: 0, volumeName: 'Strings' },
            expect.any(Array),
            expect.any(Array),
            undefined,
            expect.any(Array),
            expect.any(Object),
        );

        workflow.setConvertWithMossGranularity('volumes');
        expect(workflow.request?.stagedConvertWithMossOrigin?.granularity).toBe('volumes');
        expect(workflow.request?.destinationStrategy).toBe('separate');
        expect(workflow.request?.items).toHaveLength(1);
        expect(workflow.request?.items[0]?.selected).toBe(true);
        // Switching granularity must never fire an automatic blocking replan.
        expect(planImagePackageImport).toHaveBeenCalledTimes(1);
    });

    it('switches large multi-volume libraries between Programs and Volumes instantaneously without auto-planning', () => {
        const planImagePackageImport = vi.fn();
        const volumeItem: DiskTreeItem = {
            id: 'vol-target',
            name: 'Target',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const partitionItem: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
            children: [volumeItem],
        };
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
                releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
            } as never,
            jobs: { run: vi.fn() } as never,
            picker: {} as never,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 21,
            invalidateSession: vi.fn(),
            refreshSession: vi.fn(),
            setStatus: vi.fn(),
            sourceItems: () => [partitionItem],
        });

        const volumes = Array.from({ length: 16 }, (_, volIdx) => ({
            stagedItemId: `vol-${volIdx + 1}`,
            sourceImageIndex: Math.floor(volIdx / 4),
            sourceFilename: `Akai ${Math.floor(volIdx / 4) + 1}.hds`,
            packageKind: 'VOLUME' as const,
            rootKind: 'VOLUME' as const,
            displayName: `Akai Vol ${volIdx + 1}`,
            sourceVolumeName: `Akai Vol ${volIdx + 1}`,
            parentVolumeItemId: null,
            objectCount: 500,
            objectCounts: { programs: 125, sampleBanks: 125, samples: 125, waveData: 125, sequences: 0 },
            totalPayloadBytes: 32 * 1024 * 1024,
            valid: true,
            issues: [],
        }));
        const programs = Array.from({ length: 2000 }, (_, idx) => {
            const volIdx = Math.floor(idx / 125);
            return {
                stagedItemId: `prog-${idx + 1}`,
                sourceImageIndex: Math.floor(volIdx / 4),
                sourceFilename: `Akai ${Math.floor(volIdx / 4) + 1}.hds`,
                packageKind: 'PROGRAM' as const,
                rootKind: 'PROG' as const,
                displayName: `${String((idx % 125) + 1).padStart(3, '0')}: Patch ${idx + 1}`,
                sourceVolumeName: `Akai Vol ${volIdx + 1}`,
                parentVolumeItemId: `vol-${volIdx + 1}`,
                objectCount: 4,
                objectCounts: { programs: 1, sampleBanks: 1, samples: 1, waveData: 1, sequences: 0 },
                totalPayloadBytes: 256 * 1024,
                valid: true,
                issues: [],
            };
        });

        workflow.openStagedConvertWithMoss({
            stagedImportId: 'staged-akai-2000',
            sourceFormatLabel: 'Akai S1000 / S3000',
            libraryName: 'Akai-CDROM-1XL',
            volumes,
            items: programs,
            warnings: [],
            target: volumeItem,
        });

        expect(workflow.request?.stagedConvertWithMossOrigin?.granularity).toBe('programs');
        expect(workflow.request?.items).toHaveLength(2000);
        expect(workflow.request?.items.every((item) => !item.selected)).toBe(true);
        expect(workflow.request?.status).toBe('ready');
        expect(planImagePackageImport).not.toHaveBeenCalled();

        // Switching to Volumes on a large multi-volume library must stay unselected, keep separate volumes available,
        // remain immediately ready, and NEVER trigger an automatic server replan across all 16 volumes.
        workflow.setConvertWithMossGranularity('volumes');
        expect(workflow.request?.stagedConvertWithMossOrigin?.granularity).toBe('volumes');
        expect(workflow.request?.items).toHaveLength(16);
        expect(workflow.request?.items.every((item) => !item.selected)).toBe(true);
        expect(workflow.request?.destinationStrategy).toBe('separate');
        expect(workflow.canUseSeparateVolumes()).toBe(true);
        expect(workflow.request?.status).toBe('ready');
        expect(planImagePackageImport).not.toHaveBeenCalled();
    });

    it('clears stale renames and program slot decisions when compiled ConvertWithMoss selection changes', async () => {
        const volumeItem: DiskTreeItem = {
            id: 'volume-0',
            name: 'Strings',
            kind: 'volume',
            childCount: 0,
            partitionIndex: 0,
        };
        const partitionItem: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 1,
            partitionIndex: 0,
            children: [volumeItem],
        };
        const firstPlan = plan(['Strings'], 'plan-prog-a');
        firstPlan.programSlotPlacements = [
            {
                placementId: 'place-1',
                partitionIndex: 0,
                volumeName: 'Strings',
                mode: 'CONTIGUOUS',
                applied: true,
                requiredSlotCount: 1,
                availableSlotCount: 120,
                suggestedStartSlot: 5,
                sourceRanges: [{ first: 1, last: 1 }],
                occupiedRanges: [],
                destinationRanges: [{ first: 5, last: 5 }],
                mappings: [
                    {
                        packageIndex: 0,
                        nodeId: 'node-prog-a',
                        sourceSlot: 1,
                        destinationSlot: 5,
                        requiresUserAction: false,
                    },
                ],
            },
        ];
        const secondPlan = plan(['Strings'], 'plan-prog-b');
        const planImagePackageImport = vi.fn().mockResolvedValueOnce(firstPlan).mockResolvedValueOnce(secondPlan);
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                planImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
                releaseConvertWithMossStagedImport: vi.fn().mockResolvedValue(undefined),
            } as never,
            jobs: { run: vi.fn() } as never,
            picker: {} as never,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 21,
            invalidateSession: vi.fn(),
            refreshSession: vi.fn(),
            setStatus: vi.fn(),
            sourceItems: () => [partitionItem],
        });

        const programs = Array.from({ length: 35 }, (_, idx) => ({
            stagedItemId: `prog-${idx + 1}`,
            sourceImageIndex: 0,
            sourceFilename: 'SynthLib.hds',
            packageKind: 'PROGRAM' as const,
            rootKind: 'PROG' as const,
            displayName: `Program ${idx + 1}`,
            sourceVolumeName: 'SynthLib',
            parentVolumeItemId: 'vol-1',
            objectCount: 3,
            objectCounts: { programs: 1, sampleBanks: 0, samples: 1, waveData: 1, sequences: 0 },
            totalPayloadBytes: 4096,
            valid: true,
            issues: [],
        }));

        workflow.openStagedConvertWithMoss({
            stagedImportId: 'staged-stale',
            sourceFormatLabel: 'SFZ',
            libraryName: 'SynthLib',
            volumes: [],
            items: programs,
            warnings: [],
            target: volumeItem,
        });
        // Select only Program 1, plan it (populating slot + rename on cwm-bundle-0).
        workflow.setSelected(workflow.request!.items[0]!.id, true);
        await workflow.replan();
        workflow.rename('cwm-bundle-0', 'node-prog-a', 'Renamed A');
        expect(Object.keys(workflow.request!.programSlots)).toContain('cwm-bundle-0:node-prog-a');
        expect(Object.keys(workflow.request!.renames)).toContain('cwm-bundle-0:node-prog-a');

        // Switch selection from Program 1 to Program 2 -> stale decisions must be cleared!
        workflow.setSelected(workflow.request!.items[0]!.id, false);
        workflow.setSelected(workflow.request!.items[1]!.id, true);
        expect(workflow.request!.programSlots).toEqual({});
        expect(workflow.request!.renames).toEqual({});

        await workflow.replan();
        expect(planImagePackageImport).toHaveBeenLastCalledWith(
            21,
            [
                {
                    kind: 'staged-convert-with-moss',
                    reference: { stagedImportId: 'staged-stale', stagedItemIds: ['prog-2'] },
                    displayName: 'Program 2',
                },
            ],
            { kind: 'EXISTING_VOLUME', partitionIndex: 0, volumeName: 'Strings' },
            [],
            [],
            undefined,
            [],
            expect.any(Object),
        );
    });

    it('tracks explicit errorStage across choosing, review, confirmed apply failure, DS-10 recovery, and edits', async () => {
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 0,
            partitionIndex: 0,
        };
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol');
        const tooManySources = Array.from({ length: 257 }, (_, idx) =>
            serverFileLocation({ rootId: 'workspace', relativePath: `pkg-${idx}.axkvol` }, `pkg-${idx}.axkvol`),
        );
        const inspectPackage = vi
            .fn()
            .mockResolvedValueOnce({ ...inspection('bad', 'Bad', 0), valid: false })
            .mockResolvedValue(inspection('package-0', 'One', 1));
        const planImagePackageImport = vi
            .fn()
            .mockRejectedValueOnce(new Error('Package closure requires one known PROG_ASSIGNMENT_TO_SBNK relationship'))
            .mockResolvedValue(plan(['One'], 'apply-plan'));
        const startImagePackageImport = vi.fn().mockResolvedValue({ jobId: 42, status: 'queued' });
        const jobsRun = vi
            .fn()
            .mockImplementationOnce(async (start: () => Promise<unknown>) => {
                await start();
                return { jobId: 42, status: 'failed', error: 'Alteration journal storage is full' };
            })
            .mockImplementationOnce(async (start: () => Promise<unknown>) => {
                await start();
                throw new Error('Connection dropped mid-stream');
            })
            .mockImplementationOnce(async (start: () => Promise<unknown>) => {
                await start();
                return { jobId: 43, status: 'completed' };
            });
        const refreshSession = vi.fn().mockRejectedValueOnce(new Error('Refresh timeout'));
        const picker = new PickerController(() => undefined);

        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage,
                planImagePackageImport,
                startImagePackageImport,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run: jobsRun } as unknown as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus: vi.fn(),
        });

        workflow.open(partition);
        expect(workflow.request?.errorStage).toBeNull();

        // 1. Choosing > 256 files sets errorStage = 'choosing'
        const chooseTooMany = workflow.chooseWorkspace();
        picker.finish(tooManySources);
        await chooseTooMany;
        expect(workflow.request).toMatchObject({
            status: 'choosing',
            error: 'Select at most 256 packages at once',
            errorStage: 'choosing',
        });

        // 2. Invalid package inspection sets errorStage = 'choosing'
        const chooseInvalid = workflow.chooseWorkspace();
        picker.finish([source]);
        await chooseInvalid;
        expect(workflow.request).toMatchObject({
            status: 'choosing',
            errorStage: 'choosing',
        });
        expect(workflow.request?.error).toContain('not a valid portable package');

        // 3. Valid load clears errorStage; failed replan sets errorStage = 'review'
        const chooseValid = workflow.chooseWorkspace();
        picker.finish([source]);
        await chooseValid;
        expect(workflow.request?.error).toBe('');
        expect(workflow.request?.errorStage).toBeNull();

        await workflow.replan();
        expect(workflow.request).toMatchObject({
            status: 'ready',
            error: 'Package closure requires one known PROG_ASSIGNMENT_TO_SBNK relationship',
            errorStage: 'review',
        });

        // 4. Editing selection clears both error and errorStage
        const itemId = workflow.request!.items[0]!.id;
        workflow.setSelected(itemId, false);
        expect(workflow.request?.error).toBe('');
        expect(workflow.request?.errorStage).toBeNull();
        workflow.setSelected(itemId, true);

        // 5. Successful replan followed by confirmed failed apply -> phase === 'idle', errorStage === 'apply'
        await workflow.replan();
        expect(workflow.request?.plan?.planToken).toBe('apply-plan');
        await workflow.apply();
        expect(workflow.completion.phase).toBe('idle');
        expect(workflow.request).toMatchObject({
            status: 'ready',
            error: 'Alteration journal storage is full',
            errorStage: 'apply',
        });

        // 6. Uncertain transport failure during apply -> DS-10 phase === 'unconfirmed'
        await workflow.apply();
        expect(workflow.completion.phase).toBe('unconfirmed');
        expect(workflow.request).toMatchObject({
            status: 'applying',
            errorStage: 'apply',
        });
        expect(workflow.request?.error).toContain('Import outcome unconfirmed');

        // 7. Reset into fresh workflow to verify post-write refresh-failed DS-10 phase
        const refreshWorkflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
                planImagePackageImport: vi.fn().mockResolvedValue(plan(['One'], 'refresh-plan')),
                startImagePackageImport: vi.fn().mockResolvedValue({ jobId: 43, status: 'queued' }),
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run: jobsRun } as unknown as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: false,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus: vi.fn(),
        });
        refreshWorkflow.open(partition);
        const chooseRefresh = refreshWorkflow.chooseWorkspace();
        picker.finish([source]);
        await chooseRefresh;
        await refreshWorkflow.replan();
        await refreshWorkflow.apply();
        expect(refreshWorkflow.completion.phase).toBe('refresh-failed');
        expect(refreshWorkflow.request).toMatchObject({
            status: 'applying',
            errorStage: 'apply',
        });
        expect(refreshWorkflow.request?.error).toContain('Import saved; refresh failed');
    });

    it('recovers unconfirmed apply to confirmed failure, preserves ready status on loaded chooseLocal errors, locks drops while applying, and clears errors on inline/destination edits', async () => {
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: 'Partition 1',
            kind: 'partition',
            childCount: 0,
            partitionIndex: 0,
        };
        const source = serverFileLocation({ rootId: 'workspace', relativePath: 'one.axkvol' }, 'one.axkvol');
        const waitForJob = vi.fn().mockResolvedValue({
            jobId: 77,
            kind: 'import',
            status: 'failed',
            error: 'Disk I/O error',
        });
        const jobsRun = vi
            .fn()
            .mockImplementationOnce(async (start: () => Promise<unknown>) => {
                await start();
                throw new Error('Lost socket');
            })
            .mockImplementationOnce(async (start: () => Promise<unknown>) => {
                await start();
                return { jobId: 78, status: 'failed', errorCode: 'image_revision_stale', error: 'Stale revision' };
            });
        const refreshSession = vi.fn().mockRejectedValueOnce(new Error('Session refresh unavailable'));
        const picker = new PickerController(() => undefined);

        const workflow = new PackageBatchImportWorkflow({
            transport: {
                inspectPackage: vi.fn().mockResolvedValue(inspection('package-0', 'One', 1)),
                planImagePackageImport: vi.fn().mockResolvedValue(plan(['One'], 'plan-1')),
                startImagePackageImport: vi.fn().mockResolvedValue({ jobId: 77, status: 'queued' }),
                waitForJob,
                releaseImagePackageImportPlan: vi.fn().mockResolvedValue(undefined),
            } as unknown as ImageTransport,
            jobs: { run: jobsRun } as unknown as JobController,
            picker,
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus: vi.fn(),
            mutationsAvailable: () => true,
        });

        workflow.open(partition);
        const chooseValid = workflow.chooseWorkspace();
        picker.finish([source]);
        await chooseValid;
        await workflow.replan();

        // Failing desktop chooseLocal while items are already loaded keeps status: 'ready' so table edits stay usable.
        await workflow.chooseLocal();
        expect(workflow.request).toMatchObject({
            status: 'ready',
            errorStage: 'choosing',
        });
        expect(workflow.request?.items).toHaveLength(1);
        const itemId = workflow.request!.items[0]!.id;

        // Inline volume rename clears stale error and errorStage.
        workflow.renameVolume(itemId, 'RenamedOne');
        expect(workflow.request?.error).toBe('');
        expect(workflow.request?.errorStage).toBeNull();

        await workflow.replan();
        await workflow.apply();
        expect(workflow.completion.phase).toBe('unconfirmed');
        expect(workflow.request?.status).toBe('applying');

        // Drag-and-drop during DS-10 applying/unconfirmed recovery must be ignored.
        await workflow.requestDroppedFiles([{ name: 'drop.axkvol', size: 12 } as never], partition);
        expect(workflow.completion.phase).toBe('unconfirmed');
        expect(workflow.request?.status).toBe('applying');

        // recoverCompletion settling to confirmed failure returns to status: 'ready', errorStage: 'apply'.
        await workflow.recoverCompletion();
        expect(workflow.completion.phase).toBe('idle');
        expect(workflow.request).toMatchObject({
            status: 'ready',
            error: 'Disk I/O error',
            errorStage: 'apply',
        });

        // Replanning clears the prior apply error cleanly.
        await workflow.replan();
        expect(workflow.request?.error).toBe('');
        expect(workflow.request?.errorStage).toBeNull();

        // Stale-plan refresh failure during apply sets errorStage: 'review'.
        await workflow.apply();
        expect(workflow.request).toMatchObject({
            status: 'ready',
            error: 'Session refresh unavailable',
            errorStage: 'review',
        });

        // Destination update clears review errorStage.
        workflow.setDestinationPartition(0);
        expect(workflow.request?.error).toBe('');
        expect(workflow.request?.errorStage).toBeNull();
    });

    it('builds ConvertWithMoss Stage 2 completion summary with Wave Data counts and preserves staged context across refresh-failed', async () => {
        const releaseStagedImport = vi.fn().mockResolvedValue(undefined);
        const releasePlan = vi.fn().mockResolvedValue(undefined);
        const partitionItem: DiskTreeItem = {
            id: 'partition-0',
            name: 'PARTITION 1',
            kind: 'partition',
            partitionIndex: 0,
            childCount: 0,
        };
        const cwmPlan: ImageSessionPackageImportPlan = {
            ...plan(['Vol 1', 'Vol 2', 'Vol 3', 'Vol 4'], 'plan-cwm'),
            warnings: [
                {
                    code: 'OPAQUE_SEQUENCE_PRESERVED_UNCHANGED',
                    message: 'Raw internal sequence message that must not leak',
                    origin: 'TARGET',
                    nodeId: 'seq-1',
                    packageIndex: null,
                    objectType: 'SEQU',
                    objectName: 'Seq 1',
                    partitionIndex: 0,
                    volumeName: 'Vol 1',
                },
            ],
            packages: ['Vol 1', 'Vol 2', 'Vol 3', 'Vol 4'].map((name, index) => ({
                packageId: `pkg-${index}`,
                packageIndex: index,
                sourceVolumeName: name,
                destinationVolumeName: name,
                objectCount: 5,
                payloadBytes: 2048,
                objectCounts: { programs: 1, sampleBanks: 0, samples: 2, waveData: 2, sequences: 0 },
            })),
        };
        const refreshSession = vi.fn().mockRejectedValueOnce(new Error('Offline')).mockResolvedValueOnce(undefined);
        const workflow = new PackageBatchImportWorkflow({
            transport: {
                planImagePackageImport: vi.fn().mockResolvedValue(cwmPlan),
                startImagePackageImport: vi.fn().mockResolvedValue({ jobId: 88, status: 'queued' }),
                waitForJob: vi.fn().mockResolvedValue({
                    jobId: 88,
                    kind: 'images.package_import',
                    status: 'completed',
                    result: { kind: 'PACKAGE_IMPORT', objectCount: 20 },
                }),
                releaseImagePackageImportPlan: releasePlan,
                releaseConvertWithMossStagedImport: releaseStagedImport,
            } as unknown as ImageTransport,
            jobs: {
                run: vi.fn(async (start: () => Promise<unknown>) => {
                    await start();
                    return {
                        jobId: 88,
                        kind: 'images.package_import',
                        status: 'completed',
                        result: { kind: 'PACKAGE_IMPORT', objectCount: 20 },
                    };
                }),
            } as unknown as JobController,
            picker: new PickerController(() => undefined),
            pickerHistory: new PackagePickerHistory(),
            isDesktop: true,
            sessionId: () => 17,
            invalidateSession: vi.fn().mockResolvedValue(undefined),
            refreshSession,
            setStatus: vi.fn(),
            mutationsAvailable: () => true,
        });

        const stagedVolume = {
            stagedItemId: 'item-1',
            sourceImageIndex: 0,
            sourceFilename: 'Bass Library.hds',
            packageKind: 'VOLUME' as const,
            rootKind: 'VOLUME' as const,
            displayName: 'Vol 1',
            sourceVolumeName: 'Vol 1',
            parentVolumeItemId: null,
            objectCount: 5,
            objectCounts: { programs: 1, sampleBanks: 0, samples: 2, waveData: 2, sequences: 0 },
            totalPayloadBytes: 2048,
            valid: true,
            issues: [],
        };
        workflow.openStagedConvertWithMoss({
            stagedImportId: 'staged-42',
            sourceFormatLabel: 'Akai S1000 / S3000',
            libraryName: 'Bass Library',
            warnings: ['Stage 1 note'],
            volumes: [stagedVolume],
            items: [],
            target: partitionItem,
        });
        await workflow.replan();
        await workflow.apply();

        // refresh-failed retains stagedConvertWithMossOrigin and plan so the review UI stays coherent until Refresh.
        expect(workflow.completion.phase).toBe('refresh-failed');
        expect(workflow.request?.stagedConvertWithMossOrigin?.libraryName).toBe('Bass Library');
        expect(workflow.request?.plan).not.toBeNull();
        expect(releaseStagedImport).toHaveBeenCalledTimes(1);
        expect(releasePlan).toHaveBeenCalledTimes(1);

        await workflow.recoverCompletion();
        expect(workflow.completion.phase).toBe('completed');
        expect(workflow.completion.warnings).toEqual([]);
        expect(workflow.completion.summary).toMatchObject({
            headline: 'Packages imported',
            rows: [
                { label: 'Source', value: 'Akai S1000 / S3000 · Bass Library' },
                { label: 'Imported', value: '4 programs · 8 samples · 8 Wave Data' },
                { label: 'Destination', value: '4 volumes', mono: true },
            ],
            warnings: [],
        });

        // Closing after completion does not double-release the already-released plan or staging handle.
        await workflow.close();
        expect(releaseStagedImport).toHaveBeenCalledTimes(1);
        expect(releasePlan).toHaveBeenCalledTimes(1);
    });
});
