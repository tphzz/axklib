import type { ConversionInput, ConversionPlan, ConversionProfile } from '../lib/conversions';
import type { JobState, RetainedDownload } from '../lib/transport';
import type { DirectoryRef, FileRef } from '../lib/storageLocations';

export const waveSource = { kind: 'DOCUMENT' as const, sessionId: 7, documentId: 'a-series', expectedRevision: 4 };
export const waveProfile: ConversionProfile = {
    id: 'fixture-wave-profile',
    sourceFormat: 'yamaha.a-series',
    destinationFormat: 'yamaha.tx16w',
    outputKind: 'NEW_IMAGE',
    name: 'Yamaha Wave disk',
    optionsSchema: {},
    route: {
        medium: 'fat12-720k',
        targetLabel: 'TX16W · Yamaha Wave disk',
        intents: ['WAVE_DATA'],
        editorCapabilities: ['ordered-wave-selection', 'new-image-file'],
        priority: 0,
    },
};
export const waveSetProfile: ConversionProfile = {
    id: 'fixture-wave-set-profile',
    sourceFormat: 'yamaha.a-series',
    destinationFormat: 'yamaha.tx16w',
    outputKind: 'NEW_IMAGE_SET',
    name: 'Yamaha Wave disk set',
    optionsSchema: {},
    route: {
        medium: 'fat12-720k-set',
        targetLabel: 'TX16W · Yamaha Wave disk set',
        intents: ['WAVE_DATA'],
        editorCapabilities: ['ordered-wave-selection', 'new-image-set'],
        priority: 1,
    },
};
export const waveRows = ['Piano Low', 'Piano Mid', 'Piano High'].map((name, i) => ({
    id: 'wave-' + i,
    name,
    type: 'SMPL',
    volumeName: 'Studio',
}));
export const waveDownload: RetainedDownload = {
    archiveId: 'fixture',
    filename: 'conversion.img',
    sizeBytes: 737280,
    expiresInSeconds: 300,
    contentPath: '/api/v1/download-archives/fixture/content',
};
export const waveSetDownload: RetainedDownload = {
    archiveId: 'fixture-set',
    filename: 'conversion.tar',
    sizeBytes: 1478656,
    expiresInSeconds: 300,
    contentPath: '/api/v1/download-archives/fixture-set/content',
};

export interface WaveFixtureOptions {
    profiles?: ConversionProfile[];
    rows?: typeof waveRows;
    overflowSingle?: boolean;
    blockedIds?: string[];
    oversizedIds?: string[];
    clustersById?: Record<string, number>;
    extraDetailsById?: Record<string, { label: string; value: string }[]>;
    clustersPerWave?: number;
}

export function waveFixturePlan(input: ConversionInput, options: WaveFixtureOptions = {}): ConversionPlan {
    const ids = input.options.waveIds as string[];
    const rows = options.rows ?? waveRows;
    const isSet = 'destination' in input && input.destination.kind === 'NEW_IMAGE_SET';
    const blockedSet = new Set(options.blockedIds ?? []);
    const oversizedSet = new Set(options.oversizedIds ?? []);
    const defaultClusters = options.clustersPerWave ?? 64;
    const issues: NonNullable<ConversionPlan['report']>['issues'] = [];
    const actions: NonNullable<ConversionPlan['report']>['actions'] = [];
    const diskClusters: number[] = [];
    let totalClusters = 0;

    ids.forEach((id, i) => {
        const row = rows.find((item) => item.id === id);
        const name = (row?.name ?? 'WAVE')
            .toUpperCase()
            .replaceAll(/[^A-Z0-9]+/g, '_')
            .slice(0, 8);
        const filename = `${name}.W${String(i + 1).padStart(2, '0')}`;
        if (blockedSet.has(id)) {
            actions.push({
                name: filename,
                sourceObject: id,
                kind: 'wave',
                action: 'create',
                details: [
                    { label: 'Source name', value: row?.name ?? 'WAVE' },
                    { label: 'Wave slot', value: String(i + 1) },
                ],
            });
            issues.push({
                id: `blocked-${id}`,
                impact: 'BLOCKER',
                code: 'tx16w.playback',
                message: 'Only unlooped forward playback and forward loops without release tails can be written',
                sourceObject: id,
                sourceParameter: 'playback',
                targetObject: filename,
                targetParameter: 'playback',
            });
            return;
        }
        const clusters = options.clustersById?.[id] ?? (oversizedSet.has(id) ? 800 : defaultClusters);
        totalClusters += clusters;
        let diskName: string | undefined;
        if (isSet) {
            if (!diskClusters.length || (diskClusters.at(-1)! > 0 && diskClusters.at(-1)! + clusters > 713))
                diskClusters.push(0);
            diskClusters[diskClusters.length - 1] += clusters;
            diskName = `DISK${String(diskClusters.length).padStart(2, '0')}.IMG`;
            if (clusters > 713) {
                issues.push({
                    id: `oversized-${id}`,
                    impact: 'BLOCKER',
                    code: 'tx16w.disk-space',
                    message: 'This Wave cannot fit intact on an empty floppy',
                    sourceObject: id,
                    sourceParameter: 'disk-space',
                    targetObject: filename,
                    targetParameter: 'disk-space',
                });
            }
        }
        actions.push({
            name: filename,
            sourceObject: id,
            kind: 'wave',
            action: 'create',
            details: [
                { label: 'Source name', value: row?.name ?? 'WAVE' },
                ...(diskName ? [{ label: 'Disk', value: diskName }] : []),
                { label: 'Sample rate', value: '33333' },
                { label: 'Data clusters', value: String(clusters) },
                ...(options.extraDetailsById?.[id] ?? []),
            ],
        });
    });

    if (!isSet && (options.overflowSingle || totalClusters > 713)) {
        issues.push({
            id: 'disk-space',
            impact: 'BLOCKER',
            code: 'tx16w.disk-space',
            message: `Selected Waves require ${Math.max(totalClusters, 2004)} data clusters; 713 available`,
            sourceObject: '',
            sourceParameter: 'disk-space',
            targetObject: '',
            targetParameter: 'disk-space',
        });
    }
    if (ids.length) {
        issues.push({
            id: 'precision',
            impact: 'LOSS',
            code: 'tx16w.precision',
            message: 'Audio is rounded to the nearest 12-bit level.',
            sourceObject: ids[0],
            sourceParameter: 'Wave Data',
            targetObject: 'Wave',
            targetParameter: 'Precision',
        });
    }

    const hasBlocker = issues.some((issue) => issue.impact === 'BLOCKER');
    const executable = !hasBlocker && input.fidelity !== 'STRICT';
    const file = 'destination' in input && input.destination.kind === 'NEW_IMAGE' ? input.destination.file : undefined;
    const directory =
        'destination' in input && input.destination.kind === 'NEW_IMAGE_SET' ? input.destination.directory : undefined;
    const destination = isSet
        ? {
              kind: 'NEW_IMAGE_SET' as const,
              ...(directory ? { directory } : {}),
              members: diskClusters.map((_, idx) => ({
                  filename: `DISK${String(idx + 1).padStart(2, '0')}.IMG`,
                  sizeBytes: 737280,
                  sha256: '0'.repeat(64),
              })),
          }
        : {
              kind: 'NEW_IMAGE' as const,
              ...(file ? { file } : {}),
              sizeBytes: 737280,
              sha256: null,
          };

    return {
        planId: isSet ? 'wave-set-plan' : 'wave-plan',
        expiresAt: Date.now() + 60000,
        jobId: null,
        state: 'READY',
        report: {
            profileId: input.profileId,
            fidelity: input.fidelity,
            executable,
            offset: 0,
            capacity: null,
            actionCount: actions.length,
            issueCount: issues.length,
            destination,
            actions,
            issues,
        },
    };
}

export function waveFixtureTransport(options: WaveFixtureOptions = {}) {
    const profiles = options.profiles ?? [waveProfile, waveSetProfile];
    const rows = options.rows ?? waveRows;
    let file: FileRef | undefined;
    let directory: DirectoryRef | undefined;
    let isSet = false;
    let planId = 'wave-plan';
    return {
        conversionProfiles: async () => profiles,
        inspectConversion: async () => ({
            sourceFormat: waveProfile.sourceFormat,
            documentId: waveSource.documentId,
            offset: 0,
            total: rows.length,
            profileIds: profiles.map((profile) => profile.id),
            items: rows,
        }),
        prepareConversion: async (input: ConversionInput) => {
            isSet = 'destination' in input && input.destination.kind === 'NEW_IMAGE_SET';
            file =
                'destination' in input && input.destination.kind === 'NEW_IMAGE' ? input.destination.file : undefined;
            directory =
                'destination' in input && input.destination.kind === 'NEW_IMAGE_SET'
                    ? input.destination.directory
                    : undefined;
            const plan = waveFixturePlan(input, options);
            planId = plan.planId;
            return plan;
        },
        executeConversion: async (): Promise<JobState> => ({ jobId: 1, kind: 'conversion', status: 'queued' }),
        conversionExecution: async (): Promise<JobState | null> => ({ jobId: 1, kind: 'conversion', status: 'queued' }),
        waitForJob: async (): Promise<JobState> => ({
            jobId: 1,
            kind: 'conversion',
            status: 'completed',
            result: isSet
                ? { planId, ...(directory ? { directory } : { download: waveSetDownload }) }
                : { planId, ...(file ? { file } : { download: waveDownload }) },
        }),
        releaseConversion: async () => {},
        deleteRetainedPackage: async () => {},
    };
}
