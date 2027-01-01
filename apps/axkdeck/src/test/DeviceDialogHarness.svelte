<script lang="ts">
    import { onMount } from 'svelte';
    import { deviceIdentity } from './deviceFixture';
    import DeviceDialog from '../features/physical-devices/DeviceDialog.svelte';
    import { provideDevices } from '../features/physical-devices/workflow.svelte';
    import OpenSourceDialog from '../features/dialogs/OpenSourceDialog.svelte';
    import { storagePickerFixture } from './storagePickerFixture';
    import type { DeviceService, DeviceSession } from '../lib/httpDevices';
    import type { ImageLocation } from '../lib/storageLocations';
    import type { ImageSessionWorkflow } from '../features/image-session/workflow.svelte';
    import type { ImageSessionPreparation } from '../features/image-session/actions';
    import type { OpenedImage } from '../lib/transport';
    import { CreateWorkflow } from '../features/create/workflow.svelte';
    import CreateDialog from '../features/create/CreateDialog.svelte';
    import WorkspaceShell from '../features/workspace/WorkspaceShell.svelte';
    import ImageSelector from '../features/workspace/ImageSelector.svelte';
    import ImageActions from '../lib/components/ImageActions.svelte';
    import ImageIntegrityDialog from '../lib/components/ImageIntegrityDialog.svelte';
    import { AxklibApiError } from '../lib/httpErrors';
    import { deviceFormatInspection, deviceFormatSession } from './deviceFormatFixture';
    import { serverDirectoryLocation } from '../lib/storageLocations';

    const candidate = {
        identity: deviceIdentity,
        id: 'fixture',
        model: 'Synthetic device',
        serial: 'TEST-ONLY',
        sizeBytes: 4194304,
        sectorSize: 512,
        removable: true,
        hostVolumes: [],
    };
    const filteredCandidates = [
        {
            id: 'cf-1',
            model: 'Generic MassStorageClass',
            serial: '000000001210',
            sizeBytes: 256_901_120,
            sectorSize: 512,
            removable: true,
            hostVolumes: [],
            identity: {
                devicePath: '\\\\.\\PhysicalDrive9',
                usbManufacturer: 'Compatible USB storage device',
                usbProduct: 'USB Storage',
                usbSerial: '000000001210',
                usbVendorId: '05e3',
                usbProductId: '0748',
            },
        },
        {
            id: 'thumb-128',
            model: 'Samsung Flash Drive FIT',
            serial: 'AA00000000000489',
            sizeBytes: 128_320_801_792,
            sectorSize: 512,
            removable: true,
            hostVolumes: [
                {
                    device: '/dev/sdb1',
                    mountPoint: '/media/usb/USB_BACKUP',
                    filesystem: 'exFAT',
                    label: 'USB_BACKUP',
                    mounted: true,
                },
            ],
            identity: {
                devicePath: '\\\\.\\PhysicalDrive4',
                usbManufacturer: 'Samsung',
                usbProduct: 'Flash Drive FIT',
                usbSerial: 'AA00000000000489',
                usbVendorId: '090c',
                usbProductId: '1000',
            },
        },
        {
            id: 'ssd-2tb',
            model: 'Samsung SSD 970 EVO 2TB',
            serial: '0000000000000000',
            sizeBytes: 2_000_400_000_000,
            sectorSize: 512,
            removable: false,
            hostVolumes: [
                {
                    device: '/dev/sdc1',
                    mountPoint: '/media/usb/WORK_SSD',
                    filesystem: 'NTFS',
                    label: 'WORK_SSD',
                    mounted: true,
                },
            ],
            identity: {
                devicePath: '\\\\.\\PhysicalDrive2',
                usbManufacturer: 'Samsung',
                usbProduct: 'PSSD Bridge',
                usbSerial: '0000000000000000',
                usbVendorId: '04e8',
                usbProductId: '61f5',
            },
        },
    ];
    const connection: DeviceSession = {
        sessionId: 'fixture-owned',
        candidate,
        targets: [
            {
                recoveryConfirmationText: 'RESTORE /dev/synthetic',
                id: 'disk',
                label: 'Synthetic SFS target',
                sizeBytes: 4194304,
                offsetBytes: 1048576,
                scsi: {
                    id: 0,
                    deviceType: 'FIXED',
                    vendor: 'codesrc',
                    product: 'Synthetic target',
                    revision: '6.0',
                    serial: 'TARGET-TEST',
                },
                sectorSize: 512,
                readOnly: false,
                notices: [],
            },
        ],
        writesSupported: true,
        writesAuthorized: false,
        invalidated: false,
    };
    let calls = $state('');
    const mountedVolume = {
        device: '/dev/synthetic1',
        mountPoint: '/media/Synthetic card',
        filesystem: 'FAT32',
        label: 'OLD DATA',
        mounted: true,
    };
    const params = new URLSearchParams(location.search);
    const mode = params.get('mode');
    const baseCreateSession = deviceFormatSession();
    const createSession: DeviceSession =
        mode === 'create-mounted'
            ? { ...baseCreateSession, candidate: { ...baseCreateSession.candidate, hostVolumes: [mountedVolume] } }
            : baseCreateSession;
    let currentCreateSession = createSession;
    let formatOperation = '';
    const inspectCreate = () => {
        const inspected = deviceFormatInspection(currentCreateSession, currentCreateSession.targets[0]!.id);
        inspected.contents = Array.from({ length: 80 }, (_, index) => ({
            ...inspected.contents[index % 2]!,
            label: `Synthetic old partition ${index + 1}`,
        }));
        if (mode === 'create-mounted') {
            inspected.blockedReasons = ['Unmount all host volumes using the operating system, then inspect again.'];
            inspected.mountedVolumes = [mountedVolume];
        }
        return inspected;
    };
    const service: DeviceService = {
        formatting: {
            available: async () => mode !== 'create-windows-unavailable',
            availability: async () =>
                mode === 'create-windows-unavailable'
                    ? {
                          available: false,
                          platformUnsupported: true,
                          reason: 'Windows formatting is unavailable: complete non-dismounting mount inspection and automatic-remount inhibition are not qualified.',
                      }
                    : { available: true, platformUnsupported: false },
            inspect: async () => inspectCreate(),
            plan: async (_session, _token, count) => ({
                planToken: 'synthetic-plan',
                inspection: inspectCreate(),
                partitionCount: count,
                expiresInSeconds: 900,
            }),
            start: async (_input, operationId) => {
                calls += 'format ';
                formatOperation = operationId;
                if (mode === 'create-unconfirmed') throw new Error('Synthetic lost acknowledgement');
                return { jobId: 1, serverJobId: 'synthetic-format', kind: 'devices.sfs.format', status: 'queued' };
            },
            wait: async () => ({
                jobId: 1,
                serverJobId: 'synthetic-format',
                kind: 'devices.sfs.format',
                status: 'completed',
                result: {
                    operationId: formatOperation,
                    sessionId: currentCreateSession.sessionId,
                    targetId: currentCreateSession.targets[0]!.id,
                    sizeBytes: inspectCreate().formattedSizeBytes,
                    partitionCount: 8,
                },
            }),
            status: async () => {
                throw new Error('No synthetic job is retained');
            },
            cancel: async () => {},
            resolve: async (operationId) => ({
                operationId,
                kind: 'FORMAT',
                state: 'NO_WRITE',
                model: createSession.candidate.model,
                serial: createSession.candidate.serial,
                targetLabel: 'Whole disk',
                targetSize: createSession.candidate.sizeBytes,
            }),
        },
        available: async () => true,
        inspectXml: async () => ({
            targets: [{ ...connection.targets[0]!, id: '0', label: 'SCSI ID 0', enabled: true, eligible: true }],
        }),
        list: async () => {
            calls += 'list ';
            return {
                devices: mode?.startsWith('create-')
                    ? [createSession.candidate]
                    : mode === 'device-filtered'
                      ? filteredCandidates
                      : mode === 'empty'
                        ? []
                        : [candidate],
                writesSupported: true,
            };
        },
        connect: async (id, layout) => {
            if (mode?.startsWith('create-')) {
                currentCreateSession =
                    layout === 'RAW'
                        ? createSession
                        : {
                              ...createSession,
                              targets: [
                                  {
                                      ...createSession.targets[0]!,
                                      id: '0',
                                      label: 'SCSI ID 0',
                                      offsetBytes: 1048576,
                                      sizeBytes: 3_000_000_000,
                                      scsi: {
                                          id: 0,
                                          deviceType: 'FIXED',
                                          vendor: 'codesrc',
                                          product: 'Synthetic target',
                                          revision: '6.0',
                                          serial: 'TARGET-TEST',
                                      },
                                      recoveryConfirmationText: 'RESTORE /dev/synthetic SCSI 0',
                                  },
                              ],
                          };
                return currentCreateSession;
            }
            if (mode === 'v6-invalid') throw new Error('No SCSI2SDv6 configuration found in the final two sectors.');
            if (mode === 'device-filtered') {
                const picked = filteredCandidates.find((entry) => entry.id === id) ?? filteredCandidates[0]!;
                return {
                    ...connection,
                    sessionId: `session-${picked.id}`,
                    candidate: picked,
                    targets: [{ ...connection.targets[0]!, id: 'disk', sizeBytes: picked.sizeBytes }],
                };
            }
            if (mode === 'v6-inspect-damaged' || mode === 'v6-inspect-inconsistent' || mode === 'v6-rw-rejected') {
                return {
                    ...connection,
                    sessionId: 'v6-inspect-session',
                    targets: [
                        {
                            ...connection.targets[0]!,
                            id: '0',
                            label: 'SCSI ID 0',
                            sizeBytes: 2_147_483_136,
                            offsetBytes: 2_147_483_136,
                            readOnly: v6RwRejectedMarkedReadOnly,
                            notices: v6RwRejectedMarkedReadOnly
                                ? [
                                      'Read-only: SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media (4194303 sectors, 2147483136 bytes).',
                                  ]
                                : [],
                        },
                        {
                            ...connection.targets[0]!,
                            id: '2',
                            label: 'SCSI ID 2',
                            sizeBytes: 16_000_000_000,
                            offsetBytes: 4_294_966_272,
                            scsi: { ...connection.targets[0]!.scsi!, id: 2 },
                        },
                    ],
                };
            }
            return { ...connection, targets: [{ ...connection.targets[0]!, id: layout === 'RAW' ? 'disk' : '0' }] };
        },
        inspectContents: async (sessionId, targetId) => {
            calls += 'inspect ';
            if (sessionId === 'session-thumb-128') {
                return {
                    sessionId,
                    targetId,
                    openable: false,
                    writable: false,
                    detectedFormat: 'exFAT',
                    summary:
                        'Cannot open this 128.3 GB device: detected exFAT filesystem (not a supported Yamaha sampler disk) and no validated SFS extent up to 8 GiB.',
                    partitions: [],
                    warnings: [],
                };
            }
            if (mode === 'v6-inspect-damaged' && targetId === '2') {
                return {
                    sessionId,
                    targetId,
                    openable: false,
                    writable: false,
                    detectedFormat: 'Damaged Yamaha SFS',
                    summary:
                        'Cannot open this 16.0 GB target: found a Yamaha SFS header, but its >8 GiB declaration or allocation metadata is damaged or inconsistent.',
                    partitions: [],
                    warnings: [],
                };
            }
            if (mode === 'v6-inspect-inconsistent' && targetId === '0') {
                return {
                    sessionId,
                    targetId,
                    openable: true,
                    writable: false,
                    detectedFormat: 'Yamaha SFS',
                    summary: 'Yamaha SFS · 1 partition: New Partition (0 volumes)',
                    partitions: [{ index: 0, name: 'New Partition', volumeCount: 0, volumeNames: [] }],
                    warnings: [
                        'SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media (4194303 sectors, 2147483136 bytes).',
                        'Partition 1 extends beyond the input image (ends at sector 4194304, media has 4194303 sectors).',
                    ],
                };
            }
            return {
                sessionId,
                targetId,
                openable: true,
                writable: true,
                detectedFormat: 'Yamaha SFS',
                summary: 'Yamaha SFS · 2 partitions: PART A (3 volumes), PART B (1 volume)',
                partitions: [
                    { index: 0, name: 'PART A', volumeCount: 3, volumeNames: ['New Volume', 'VOL_PIANO', 'VOL_DRUMS'] },
                    { index: 1, name: 'PART B', volumeCount: 1, volumeNames: ['VOL_BASS'] },
                ],
                warnings: [],
            };
        },
        status: async (sessionId) => {
            if (mode === 'v6-rw-rejected') {
                return {
                    ...connection,
                    sessionId: 'v6-inspect-session',
                    targets: [
                        {
                            ...connection.targets[0]!,
                            id: '0',
                            label: 'SCSI ID 0',
                            sizeBytes: 2_147_483_136,
                            offsetBytes: 2_147_483_136,
                            readOnly: v6RwRejectedMarkedReadOnly,
                            notices: v6RwRejectedMarkedReadOnly
                                ? [
                                      'Read-only: SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media (4194303 sectors, 2147483136 bytes).',
                                  ]
                                : [],
                        },
                    ],
                };
            }
            if (mode === 'device-filtered') {
                const picked =
                    filteredCandidates.find((entry) => `session-${entry.id}` === sessionId) ?? filteredCandidates[0]!;
                return {
                    ...connection,
                    sessionId,
                    candidate: picked,
                    targets: [{ ...connection.targets[0]!, id: 'disk', sizeBytes: picked.sizeBytes }],
                };
            }
            if (mode === 'live-usb-workspace' || mode === 'live-usb-ro-inconsistent') {
                return {
                    ...connection,
                    sessionId: 'live-usb-1',
                    candidate: filteredCandidates[0]!,
                    targets: [
                        {
                            ...connection.targets[0]!,
                            id: 'disk',
                            label: 'Whole disk',
                            sizeBytes: filteredCandidates[0]!.sizeBytes,
                            readOnly: mode === 'live-usb-ro-inconsistent',
                            notices:
                                mode === 'live-usb-ro-inconsistent'
                                    ? [
                                          'Read-only: SFS superblock declares 8388608 sectors, exceeding this 4194303-sector target.',
                                      ]
                                    : [],
                        },
                    ],
                    writesSupported: true,
                    writesAuthorized: liveWritesAuthorized && mode !== 'live-usb-ro-inconsistent',
                };
            }
            return { ...connection, targets: [{ ...connection.targets[0]!, id: '0' }] };
        },
        close: async () => {
            calls += 'close ';
            if (new URLSearchParams(location.search).has('delayed-close'))
                await new Promise((resolve) => setTimeout(resolve, 400));
        },
        authorize: async () => {
            calls += 'authorize ';
            if (mode === 'denied') throw new Error('Permission declined');
            if (mode === 'v6-rw-rejected') {
                v6RwRejectedMarkedReadOnly = true;
                throw new AxklibApiError(
                    'device_read_only',
                    'Write access is unavailable for this target: SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media (4194303 sectors, 2147483136 bytes). Partition 1 extends beyond the input image (ends at sector 4194304, media has 4194303 sectors). Select Read only to inspect or export surviving partitions.',
                    409,
                );
            }
            if (mode === 'live-usb-workspace') liveWritesAuthorized = true;
        },
        abandon: async (operationId) => {
            calls += 'abandon ';
            abandonedOps.add(operationId);
            return {
                operationId,
                kind: 'EDIT',
                state: 'ABANDONED',
                model: candidate.model,
                serial: candidate.serial,
                targetLabel: connection.targets[0]!.label,
                targetSize: candidate.sizeBytes,
            };
        },
        recover: async (_operationId, _sessionId, _targetId, consent) => {
            calls += 'recover ';
            if (mode === 'recovery-torn-abandon' && !consent?.allowTornPatchedSectors) {
                throw new AxklibApiError(
                    'device_recovery_torn_sectors',
                    'Torn patched sectors detected while untouched guard sectors match.',
                    409,
                );
            }
        },
        operations: async () => ({
            operations:
                mode === 'recovery-torn-abandon'
                    ? [
                          {
                              kind: 'EDIT' as const,
                              operationId: 'torn-op-01',
                              state: 'RECOVERY_REQUIRED' as const,
                              model: candidate.model,
                              serial: candidate.serial,
                              targetLabel: connection.targets[0]!.label,
                              targetSize: candidate.sizeBytes,
                          },
                      ].filter((op) => !abandonedOps.has(op.operationId))
                    : [],
            uncertain: [],
        }),
    };
    let liveWritesAuthorized = $state(false);
    let v6RwRejectedMarkedReadOnly = $state(false);
    const abandonedOps = new Set<string>();
    const liveLocation: ImageLocation = {
        kind: 'device',
        reference: { sessionId: 'live-usb-1', targetId: 'disk' },
        displayName: 'Generic MassStorageClass (000000001210) · Whole disk',
    };
    const images = {
        confirmEditorLeave: async () => true,
        location: (mode === 'live-usb-workspace' ? liveLocation : null) as ImageLocation | null,
        imageFormat: 'sfs',
        openProgressCancellable: false,
        openProgressLabel: '',
        openProgressCompleted: 0,
        openProgressTotal: undefined as number | undefined,
        open: async ([location]: ImageLocation[], _preferred: unknown, prepare?: ImageSessionPreparation) => {
            if (location.kind === 'device' && location.reference.sessionId === 'session-thumb-128') {
                images.status =
                    'Cannot open this 128.3 GB device: detected exFAT filesystem (not a supported Yamaha sampler disk) and no validated SFS extent up to 8 GiB.';
                return;
            }
            await prepare?.({ sessionId: 1, format: 'sfs' } as OpenedImage);
            images.location = location;
            calls += 'open ';
        },
        cleanupOpen: async () => {},
        refresh: async () => {
            calls += 'refresh ';
        },
        setStatus: () => {},
    } as unknown as ImageSessionWorkflow;
    const workflow = provideDevices(service, images)!;
    const transport = storagePickerFixture(true);
    transport.hardDiskCreationProfiles = async () => [
        {
            profileId: 'FLOPPY_SCALE',
            sizeBytes: 1_474_560,
            defaultPartitionCount: 1,
            partitionOptions: [{ partitionCount: 1, partitionSizeBytes: 1_473_024, unusedTailBytes: 0 }],
        },
    ];
    const creation = new CreateWorkflow(service, images);
    let opening = $state(true);
    onMount(() => {
        if (mode?.startsWith('create-')) void creation.show();
        if (mode === 'live-usb-workspace' || mode === 'live-usb-ro-inconsistent') void workflow.live.sync(liveLocation);
    });
    workflow.mode = mode === 'recovery' || mode === 'recovery-torn-abandon' ? 'recovery' : null;
    workflow.candidates = mode === 'empty' ? [] : [candidate];
    if (mode === 'recovery')
        workflow.operations = Array.from({ length: 40 }, (_, index) => ({
            kind: 'EDIT' as const,
            operationId: `synthetic-operation-${index}`,
            state: 'RECOVERY_REQUIRED',
            model: candidate.model,
            serial: candidate.serial,
            targetLabel: connection.targets[0]!.label,
            targetSize: candidate.sizeBytes,
        }));
    if (mode === 'recovery-torn-abandon')
        workflow.operations = [
            {
                kind: 'EDIT' as const,
                operationId: 'torn-op-01',
                state: 'RECOVERY_REQUIRED',
                model: candidate.model,
                serial: candidate.serial,
                targetLabel: connection.targets[0]!.label,
                targetSize: candidate.sizeBytes,
            },
        ];
</script>

{#snippet emptySlot()}{/snippet}
{#snippet liveWorkspaceSidebar()}
    <div style="padding: 8px 10px; color: var(--color-text-muted); font-size: 11px;">PART A · 3 volumes</div>
{/snippet}
{#snippet liveWorkspaceMain()}
    <div style="padding: 16px; color: var(--color-text-muted); font-size: 12px;">Programs · Sample Banks · Samples</div>
{/snippet}
{#snippet liveWorkspaceInspector()}
    <div style="padding: 12px; color: var(--color-text-muted); font-size: 11px;">Inspector details</div>
{/snippet}
{#snippet liveImageActions()}
    <ImageActions
        image={liveLocation}
        opening={false}
        storageLocationsAvailable={true}
        onopen={() => {}}
        oncreate={() => {}}
        onclose={() => {}}
        onmanagelocations={() => {}}
    />
{/snippet}

{#snippet liveDocumentSelector()}
    <ImageSelector
        sources={[
            {
                id: 'source-1',
                source: { kind: 'DEVICE', device: { sessionId: 'live-usb-1', targetId: 'disk' } },
                format: 'sfs',
                filesystemRootIds: [],
                diagnostics: [],
            },
        ]}
        selected="source-1"
        disabled={false}
        deviceLabel="Generic MassStorageClass (000000001210) · Whole disk"
        onselect={async () => {}}
        onerror={() => {}}
    />
{/snippet}

<output aria-label="Fixture calls" style="position:fixed;top:0;left:0;opacity:0;pointer-events:none;font-size:1px;"
    >{calls}</output
>
{#if mode === 'integrity-inconsistent'}
    <ImageIntegrityDialog
        issues={[
            {
                code: 'SFS_CONTAINER_METADATA_INVALID',
                severity: 'error',
                message:
                    'SFS superblock declares 8388608 sectors (4294967296 bytes), exceeding the available media (4194303 sectors, 2147483136 bytes)',
                samplerPath: '',
                objectId: '',
            },
            {
                code: 'SFS_PARTITION_OUT_OF_RANGE',
                severity: 'error',
                message:
                    'partition 1 extends beyond the input image (ends at sector 4194304, media has 4194303 sectors)',
                samplerPath: 'partition 1',
                objectId: '',
            },
        ]}
        loading={false}
        error=""
        repairAvailable={false}
        repairing={false}
        repairLabel=""
        repairError=""
        onrepair={() => {}}
        onclose={() => {}}
    />
{:else if mode === 'live-usb-workspace' || mode === 'live-usb-ro-inconsistent'}
    <WorkspaceShell
        mode="device"
        presentation={{
            navigation: liveWorkspaceSidebar,
            content: liveWorkspaceMain,
            inspector: liveWorkspaceInspector,
            lower: emptySlot,
        }}
        imageActions={liveImageActions}
        documentSelector={liveDocumentSelector}
        imageName="Generic MassStorageClass (000000001210)"
        deviceBadge={workflow.live.access}
        status={workflow.live.access === 'read-write'
            ? 'Live USB write access enabled. Eject device before unplugging.'
            : 'Ready'}
        count="401 objects"
        onmodechange={() => {}}
    />
{:else}
    {#if workflow.mode}<DeviceDialog {workflow} />{/if}
    {#if !workflow.mode && opening && mode !== 'recovery' && mode !== 'recovery-torn-abandon' && !mode?.startsWith('create-')}
        <OpenSourceDialog
            {transport}
            mode="media-source"
            extensions={['hds', 'iso']}
            onselect={() => {}}
            onselectsources={() => {
                opening = false;
                calls += 'image ';
            }}
            oncancel={() => {
                opening = false;
            }}
        />
    {/if}
    {#if creation.visible}<CreateDialog
            workflow={creation}
            {transport}
            directory={params.has('missing-location')
                ? null
                : serverDirectoryLocation({ rootId: 'workspace', relativePath: 'images' }, 'Synthetic images')}
            onbrowse={() => {}}
            onsuccess={() => {}}
            onrecovery={() => {}}
        />{/if}
{/if}
