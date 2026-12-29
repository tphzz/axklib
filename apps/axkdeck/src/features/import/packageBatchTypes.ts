import type { StagedConvertWithMossItem, StagedConvertWithMossObjectCounts } from '../../lib/convertWithMoss';
import type { ClientUploadLocation, PackageImportSourceLocation } from '../../lib/storageLocations';
import type { ImageSessionPackageImportPlan, ImageTransport, PackageOpaqueSequenceDecision } from '../../lib/transport';
import type { DiskTreeItem } from '../../lib/types';
import type { PickerController } from '../dialogs/picker';
import type { JobController } from '../jobs/actions';
import type { ImportDestinationMode } from './packageDestinations';
import type { PackagePickerHistory } from './packagePickerHistory';

export type PackageBatchDestinationStrategy = 'shared' | 'separate';
export type ConvertWithMossReviewGranularity = 'programs' | 'volumes';
export type PackageBatchErrorStage = 'choosing' | 'review' | 'apply';

export interface BatchPackageSummary {
    packageId: string;
    packageKind: StagedConvertWithMossItem['packageKind'];
    rootKind: StagedConvertWithMossItem['rootKind'] | null;
    rootDisplayName: string;
    objectCount: number;
    objectCounts: StagedConvertWithMossObjectCounts | null;
    totalPayloadBytes: number;
    sourceVolumeName: string;
    sourceImageIndex: number | null;
    stagedItemId: string | null;
    valid: boolean;
}

export interface BatchPackageItem {
    id: string;
    selected: boolean;
    source: PackageImportSourceLocation;
    sourceName: string;
    summary: BatchPackageSummary;
    upload: ClientUploadLocation | null;
    localPath: string | null;
}

export interface StagedConvertWithMossOrigin {
    stagedImportId: string;
    sourceFormatLabel: string;
    libraryName: string;
    volumes: readonly StagedConvertWithMossItem[];
    items: readonly StagedConvertWithMossItem[];
    granularity: ConvertWithMossReviewGranularity;
    warnings: string[];
}

export interface PackageBatchImportRequest {
    item: DiskTreeItem | null;
    canChangeSources: boolean;
    stagedConvertWithMossOrigin?: StagedConvertWithMossOrigin | null;
    items: BatchPackageItem[];
    filterQuery: string;
    plannedPackages: BatchPackageItem[];
    plannedSelectionKey: string | null;
    plan: ImageSessionPackageImportPlan | null;
    destinationStrategy: PackageBatchDestinationStrategy;
    destinationMode: ImportDestinationMode;
    destinationPartitionIndex: number | null;
    destinationVolumeName: string;
    volumeNames: Record<string, string>;
    renames: Record<string, string>;
    programSlots: Record<string, number>;
    opaqueSequenceActions: Record<string, PackageOpaqueSequenceDecision['action']>;
    hasUnvalidatedChanges: boolean;
    status: 'choosing' | 'loading' | 'planning' | 'ready' | 'applying';
    completedFiles: number;
    totalFiles: number;
    progress: number;
    error: string;
    errorStage: PackageBatchErrorStage | null;
}

export interface PackageBatchImportDependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    pickerHistory: PackagePickerHistory;
    isDesktop: boolean;
    sessionId: () => number | null;
    invalidateSession: (sessionId: number) => Promise<void>;
    refreshSession: (preferred: { partitionIndex: number; volumeName?: string }) => Promise<void>;
    setStatus: (status: string) => void;
    mutationsAvailable?: () => boolean;
    sourceItems?: () => DiskTreeItem[];
}
