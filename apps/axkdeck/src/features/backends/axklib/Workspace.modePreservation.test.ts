import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import { CatalogWorkflow } from '../../catalog/workflow.svelte';
import type { ImageTransport } from '../../../lib/transport';
import type { DiskTreeItem } from '../../../lib/types';
import type { FilesystemEntry } from '../../../lib/filesystem';
import { nativeWorkspaceFixture } from '../../../test/nativeWorkspaceFixture';
import { inspectorRelationshipFixture } from '../../../test/inspectorRelationshipFixture';
import Workspace from './Workspace.svelte';
import type { WorkspaceProps } from './workspaceProps';

describe('Workspace Device <-> Files mode preservation', () => {
    it('preserves active volume and selected sample bank across To Files -> Device toggle and preserves Files selection across Files -> Device -> Files', async () => {
        const partition: DiskTreeItem = {
            id: 'partition-0',
            name: '001 PARTITION 1',
            kind: 'partition',
            partitionIndex: 0,
            childCount: 1,
            children: [],
        };
        const volume: DiskTreeItem = {
            id: 'volume-a-foo',
            name: 'a_foo',
            kind: 'volume',
            partitionIndex: 0,
            volumeName: 'a_foo',
            childCount: 0,
            children: [],
        };
        partition.children = [volume];

        const baseFixture = nativeWorkspaceFixture();
        const docId = baseFixture.documentId!;
        const memberId = baseFixture.activeSourceMemberId!;
        const rootId = baseFixture.sources[0]!.filesystemRootIds[0]!;
        const rootEntry: FilesystemEntry = {
            id: rootId,
            sourceMemberId: memberId,
            rootId,
            parentId: null,
            ancestorIds: [],
            name: '001 PARTITION 1',
            path: '/',
            kind: 'root',
            sizeBytes: null,
            childCount: 2,
            bindings: [{ documentId: docId, objectId: null, contentScopeId: partition.id }],
            interpretation: '',
            storage: '',
            issue: '',
            filesystemMetadata: false,
            rawAttributes: '',
            attributes: [],
        };
        const bankSelection = inspectorRelationshipFixture('sample-bank');
        if (bankSelection?.kind !== 'sample-bank') throw new Error('Expected sample-bank fixture');
        const bankObjectId = bankSelection.item.objectId;
        const delyEntry: FilesystemEntry = {
            id: 'file-dely',
            sourceMemberId: memberId,
            rootId,
            parentId: rootId,
            ancestorIds: [rootId],
            name: 'Dely Seq',
            path: '/a_foo/SBAC/Dely Seq',
            kind: 'file',
            sizeBytes: 492,
            childCount: 0,
            bindings: [{ documentId: docId, objectId: bankObjectId, contentScopeId: null }],
            interpretation: 'SBAC',
            storage: '',
            issue: '',
            filesystemMetadata: false,
            rawAttributes: '',
            attributes: [],
        };
        const otherEntry: FilesystemEntry = {
            id: 'file-other',
            sourceMemberId: memberId,
            rootId,
            parentId: rootId,
            ancestorIds: [rootId],
            name: 'BEAM LD',
            path: '/a_foo/SBAC/BEAM LD',
            kind: 'file',
            sizeBytes: 492,
            childCount: 0,
            bindings: [],
            interpretation: 'SBAC',
            storage: '',
            issue: '',
            filesystemMetadata: false,
            rawAttributes: '',
            attributes: [],
        };

        const transport = {
            storageMode: 'server',
            filesystem: vi.fn(async (_sessionId: number, query: { objectId?: string; parentId?: string }) => {
                if (query.objectId === bankObjectId) {
                    return {
                        available: true,
                        revision: 1,
                        deviceView: 'a-series',
                        filesystemName: 'SFS',
                        rootCapabilities: [],
                        items: [delyEntry],
                        totalCount: 1,
                        offset: 0,
                        limit: 2,
                    };
                }
                if (query.parentId === rootId) {
                    return {
                        available: true,
                        revision: 1,
                        deviceView: 'a-series',
                        filesystemName: 'SFS',
                        rootCapabilities: [],
                        items: [delyEntry, otherEntry],
                        totalCount: 2,
                        offset: 0,
                        limit: 200,
                    };
                }
                return {
                    available: true,
                    revision: 1,
                    deviceView: 'a-series',
                    filesystemName: 'SFS',
                    rootCapabilities: [],
                    items: [rootEntry],
                    totalCount: 1,
                    offset: 0,
                    limit: 200,
                };
            }),
        } as unknown as ImageTransport;

        const catalog = new CatalogWorkflow({
            transport,
            sessionId: () => 1,
            stopPlayback: async () => {},
            resetPreviews: () => {},
            resetCleanup: () => {},
            setStatus: () => {},
        });
        catalog.activeVolumeId = volume.id;
        catalog.sampleBanks = [bankSelection.item];
        catalog.selectedBankId = bankObjectId;
        catalog.inspectorObjectId = bankObjectId;
        catalog.editorObjectIds['sample-banks'] = bankObjectId;

        const selectSource = vi.fn();
        const props: WorkspaceProps = {
            ...baseFixture,
            switchingDocument: false,
            selectDocument: async () => undefined,
            selectImage: async () => undefined,
            resolveDocuments: async () => undefined,
            transport,
            isDesktop: false,
            workspaceTabs: [{ id: 'sample-banks', label: 'Sample Banks', icon: 'layers' }],
            workspaceView: 'sample-banks',
            imageLocation: null,
            sourceItems: [partition],
            selectedSource: volume,
            selectedVolumeIds: [volume.id],
            imageOpening: false,
            sessionId: 1,
            revision: 1,
            catalog,
            audition: {
                laneQueries: {
                    programs: { primary: '', secondary: '', tertiary: '' },
                    'sample-banks': { primary: '', secondary: '', tertiary: '' },
                    samples: { primary: '', secondary: '', tertiary: '' },
                    'wave-data': { primary: '', secondary: '', tertiary: '' },
                    sequences: { primary: '', secondary: '', tertiary: '' },
                },
                state: { status: 'idle', objectId: null },
                playingSampleBankId: null,
                showOnlyStandaloneSamples: false,
                auditionableSampleObjectIds: new Set<string>(),
                auditionableSampleBankObjectIds: new Set<string>(),
                stereoSampleObjectIds: new Set<string>(),
                selectionReads: { afterForeground: (fn: () => void) => (fn(), () => {}) },
                stop: vi.fn(async () => {}),
                selectBank: vi.fn(),
                navigateToObject: vi.fn(async () => 'sample-banks'),
            } as unknown as WorkspaceProps['audition'],
            mutation: {
                volumeAvailable: false,
                partitionAvailable: false,
                objectRenameAvailable: false,
            } as WorkspaceProps['mutation'],
            audioImport: {} as WorkspaceProps['audioImport'],
            sequenceImport: {} as WorkspaceProps['sequenceImport'],
            importAudio: vi.fn(),
            importMidi: vi.fn(),
            programs: [],
            sampleBanks: catalog.sampleBanks,
            samples: [],
            bankMembers: [],
            bankMemberWaveData: [],
            sampleWaveData: [],
            waveData: [],
            sequences: [],
            inspectorSelection: bankSelection,
            editorSelection: bankSelection,
            packageSelection: { items: [], clear: vi.fn() } as unknown as WorkspaceProps['packageSelection'],
            sourceStatus: 'Ready',
            selectSource,
            selectSourceForContext: vi.fn(),
            openImage: vi.fn(),
            createImage: vi.fn(),
            closeImage: vi.fn(),
            showImageIntegrity: vi.fn(),
            manageLocations: vi.fn(),
            openSettings: vi.fn(),
            clearSelection: vi.fn(),
            setStatus: vi.fn(),
            deleteObjects: vi.fn(),
            convertDocument: vi.fn(),
        } as unknown as WorkspaceProps;

        render(Workspace, { mode: 'device', ...props });

        const toFiles = await screen.findByRole('button', { name: 'To Files' });
        await fireEvent.click(toFiles);
        await waitFor(() => {
            expect(screen.getByRole('row', { selected: true }).getAttribute('data-file-entry')).toBe('file-dely');
        });

        // Click another row in Files, then toggle Device -> Files to ensure stale reveal does not snap back.
        const otherRow = await screen.findByText('BEAM LD');
        await fireEvent.click(otherRow);
        await waitFor(() => {
            expect(screen.getByRole('row', { selected: true }).getAttribute('data-file-entry')).toBe('file-other');
        });

        // Switch back to Device via top-right toggle: must NOT overwrite selectedSource with partition!
        await fireEvent.click(screen.getByRole('button', { name: 'Device' }));
        await waitFor(() => {
            expect(screen.getByRole('button', { name: 'Device' }).getAttribute('aria-pressed')).toBe('true');
        });
        expect(selectSource).not.toHaveBeenCalled();

        // Switch back to Files via top-right toggle: must preserve BEAM LD (not snap back to Dely Seq).
        await fireEvent.click(screen.getByRole('button', { name: 'Files' }));
        await waitFor(() => {
            expect(screen.getByRole('row', { selected: true }).getAttribute('data-file-entry')).toBe('file-other');
        });
    });
});
