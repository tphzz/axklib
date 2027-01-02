import { conversionRoutes, preferredConversionRoute } from '../../lib/conversionRoutes';
import {
    jobProgressPercent,
    releaseExportRevealToken,
    runRevealExport,
    type ExportCompletionState,
} from '../../lib/exportCompletion';
import {
    requiredConversionIssues,
    type ConversionFidelity,
    type ConversionInspection,
    type ConversionPlan,
    type ConversionProfile,
    type ConversionResult,
    type ConversionSource,
} from '../../lib/conversions';
import type { DirectoryLocation, FileLocation } from '../../lib/storageLocations';
import type { ImageTransport, RetainedDownload } from '../../lib/transport';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { WaveSourceScope } from './waveSourceScope';
import { collectPages } from '../../lib/pagination';
import {
    deriveFolderName,
    extractBlockedReasons,
    extractPlannedDisks,
    filenameError,
    folderNameError,
    hasDiskSpaceOverflow,
    isDiskSetProfile,
} from './waveDiskHelpers';

export { filenameError, folderNameError };

type DocumentSource = Extract<ConversionSource, { kind: 'DOCUMENT' }>;
export type WaveRow = ConversionInspection['items'][number] & { location?: string; summary?: string };
type Transport = Pick<
    ImageTransport,
    | 'conversionProfiles'
    | 'inspectConversion'
    | 'prepareConversion'
    | 'executeConversion'
    | 'conversionExecution'
    | 'waitForJob'
    | 'releaseConversion'
    | 'deleteRetainedPackage'
>;
export type WaveDiskDelivery =
    | { kind: 'server'; file: FileLocation | null; directory: DirectoryLocation | null }
    | { kind: 'download'; filename: string; folderName: string };
export type WaveDiskDeliveryInput =
    | { kind: 'server'; file?: FileLocation | null; directory?: DirectoryLocation | null }
    | { kind: 'download'; filename?: string; folderName?: string };
export interface WaveDiskPublishOutcome {
    saved: boolean;
    revealToken?: string;
    destinationLabel?: string;
}

export type WaveDiskRequest = {
    source: DocumentSource;
    sourceName: string;
    scopeKind: WaveSourceScope['kind'];
    routes: ConversionProfile[];
    profile?: ConversionProfile;
    rows: WaveRow[];
    selected: string[];
    fidelity: ConversionFidelity;
    delivery: WaveDiskDelivery;
    autoSwitchedToSet: boolean;
    routePinnedByUser: boolean;
    phase: 'inspecting' | 'idle' | 'preparing' | 'ready' | 'executing' | 'completed' | 'unconfirmed' | 'save-again';
    progressLabel: string;
    progressPercent: number | null;
    completion: ExportCompletionState | null;
    error: string;
    plan: ConversionPlan | null;
    retained?: RetainedDownload;
};

export function waveDiskRoutes(profiles: ConversionProfile[], sourceFormat: string) {
    const single = conversionRoutes(profiles, {
        sourceFormat,
        destinationFormat: 'yamaha.tx16w',
        outputKind: 'NEW_IMAGE',
        medium: 'fat12-720k',
        intent: 'WAVE_DATA',
        editorPanels: ['ordered-wave-selection', 'new-image-file'],
    }).filter(({ supported }) => supported);
    const set = conversionRoutes(profiles, {
        sourceFormat,
        destinationFormat: 'yamaha.tx16w',
        outputKind: 'NEW_IMAGE_SET',
        medium: 'fat12-720k-set',
        intent: 'WAVE_DATA',
        editorPanels: ['ordered-wave-selection', 'new-image-set'],
    }).filter(({ supported }) => supported);
    return [...single, ...set].sort(
        (a, b) =>
            a.route.priority - b.route.priority ||
            (a.profile.id < b.profile.id ? -1 : a.profile.id > b.profile.id ? 1 : 0),
    );
}

function normalizeDelivery(current: WaveDiskDelivery, update: WaveDiskDeliveryInput): WaveDiskDelivery {
    if (update.kind === 'server') {
        const prevFile = current.kind === 'server' ? current.file : null;
        const prevDir = current.kind === 'server' ? current.directory : null;
        return {
            kind: 'server',
            file: update.file !== undefined ? update.file : prevFile,
            directory: update.directory !== undefined ? update.directory : prevDir,
        };
    }
    const prevFilename = current.kind === 'download' ? current.filename : 'Waves.img';
    const prevFolder = current.kind === 'download' ? current.folderName : 'TX16W Waves';
    return {
        kind: 'download',
        filename: update.filename !== undefined ? update.filename : prevFilename,
        folderName: update.folderName !== undefined ? update.folderName : prevFolder,
    };
}

function buildDestination(profile: ConversionProfile, delivery: WaveDiskDelivery) {
    if (isDiskSetProfile(profile)) {
        return {
            kind: 'NEW_IMAGE_SET' as const,
            ...(delivery.kind === 'server' && delivery.directory ? { directory: delivery.directory.reference } : {}),
        };
    }
    return {
        kind: 'NEW_IMAGE' as const,
        ...(delivery.kind === 'server' && delivery.file ? { file: delivery.file.reference } : {}),
    };
}

export class WaveDiskWorkflow {
    request = $state<WaveDiskRequest | null>(null);
    private controller?: AbortController;
    private identity = 0;
    constructor(
        private readonly transport: Transport,
        private readonly publish: (
            download: RetainedDownload,
            name: string,
            kind: 'image' | 'set',
        ) => Promise<WaveDiskPublishOutcome>,
        private readonly setStatus: (status: string) => void,
    ) {}

    get locked() {
        return this.request && ['executing', 'completed', 'unconfirmed', 'save-again'].includes(this.request.phase);
    }
    get canCreate() {
        const r = this.request;
        if (!r?.plan?.report?.executable || r.phase !== 'ready' || requiredConversionIssues(r.plan).length)
            return false;
        if (r.plan.report.profileId !== r.profile?.id) return false;
        const dest = r.plan.report.destination;
        if (!dest || !('kind' in dest)) return false;
        if (isDiskSetProfile(r.profile)) {
            if (dest.kind !== 'NEW_IMAGE_SET') return false;
            if (r.delivery.kind === 'download') return !dest.directory && !folderNameError(r.delivery.folderName);
            return (
                !!r.delivery.directory &&
                dest.directory?.rootId === r.delivery.directory.reference.rootId &&
                dest.directory?.relativePath === r.delivery.directory.reference.relativePath
            );
        }
        if (dest.kind !== 'NEW_IMAGE') return false;
        if (r.delivery.kind === 'download') return !dest.file && !filenameError(r.delivery.filename);
        return (
            !!r.delivery.file &&
            dest.file?.rootId === r.delivery.file.reference.rootId &&
            dest.file?.relativePath === r.delivery.file.reference.relativePath
        );
    }
    private invalidate() {
        this.controller?.abort();
        this.controller = new AbortController();
        return ++this.identity;
    }
    private release(plan: ConversionPlan | null | undefined) {
        if (plan) void this.transport.releaseConversion(plan.planId).catch(() => undefined);
    }
    async reveal() {
        const token = this.request?.completion?.revealToken;
        await runRevealExport(token, (message) => {
            if (this.request?.completion) {
                this.request = {
                    ...this.request,
                    completion: { ...this.request.completion, revealError: message },
                };
            }
        });
    }
    close() {
        if (this.request?.phase === 'executing') return;
        this.dispose();
    }
    dispose() {
        this.invalidate();
        const r = this.request;
        releaseExportRevealToken(r?.completion?.revealToken);
        if (r?.retained) void this.transport.deleteRetainedPackage(r.retained).catch(() => undefined);
        if (r?.phase !== 'unconfirmed') this.release(r?.plan);
        this.request = null;
    }
    async open(
        source: DocumentSource,
        sourceName: string,
        sourceFormat: string,
        profiles: ConversionProfile[],
        initialIds: string[],
        scope?: WaveSourceScope,
    ) {
        if (this.locked) return;
        this.close();
        const routes = waveDiskRoutes(profiles, sourceFormat);
        if (!routes.length) return;
        const gen = this.invalidate(),
            { signal } = this.controller!;
        this.request = {
            source,
            sourceName: [sourceName, scope?.label].filter(Boolean).join(' · '),
            scopeKind: scope?.kind ?? 'image',
            routes: [],
            rows: [],
            selected: [],
            fidelity: 'BEST',
            delivery: { kind: 'server', file: null, directory: null },
            autoSwitchedToSet: false,
            routePinnedByUser: false,
            phase: 'inspecting',
            progressLabel: '',
            progressPercent: null,
            completion: null,
            plan: null,
            error: '',
        };
        try {
            let profile: ConversionProfile | undefined;
            let matchedRoutes: ConversionProfile[] = [];
            const inspected = await collectPages(
                async (offset, limit) => {
                    const page = await this.transport.inspectConversion(
                        { source, sourceFormat, objectType: 'SMPL', offset, limit },
                        signal,
                    );
                    signal.throwIfAborted();
                    if (
                        page.documentId !== source.documentId ||
                        page.sourceFormat !== sourceFormat ||
                        page.offset !== offset
                    )
                        throw new Error('The source catalog changed. Reopen Convert to inspect it again.');
                    const matches = routes.filter(({ profile: p }) => page.profileIds.includes(p.id));
                    const match = preferredConversionRoute(matches)?.profile;
                    if (!match || (profile && match.id !== profile.id))
                        throw new Error('No compatible Wave disk converter is available for this source.');
                    profile = match;
                    matchedRoutes = matches.map((m) => m.profile);
                    return { items: page.items, totalCount: page.total };
                },
                { pageSize: 200, key: (row) => row.id, cancelled: () => signal.aborted },
            );
            const meta = scope?.meta ? await scope.meta(signal) : null;
            const locations = meta ? null : await scope?.locations(signal);
            if (gen !== this.identity || !profile) return;
            const rows: WaveRow[] = meta
                ? inspected
                      .filter((row) => meta.has(row.id))
                      .map((row) => ({
                          ...row,
                          location: meta.get(row.id)!.location,
                          summary: meta.get(row.id)!.summary,
                      }))
                : locations
                  ? inspected
                        .filter((row) => locations.has(row.id))
                        .map((row) => ({ ...row, location: locations.get(row.id) }))
                  : inspected;
            const ids = new Set(rows.map((row) => row.id));
            const selected = [...new Set(initialIds)].filter((id) => ids.has(id));
            this.request = { ...this.request!, rows, routes: matchedRoutes, profile, selected, phase: 'idle' };
            await this.prepare();
        } catch (reason) {
            if (gen === this.identity && this.request)
                this.request = { ...this.request, phase: 'idle', error: userFacingMessage(reason) };
        }
    }
    selectProfile(profileId: string) {
        const r = this.request;
        if (!r || this.locked || r.phase === 'inspecting' || r.profile?.id === profileId) return;
        const next = r.routes.find((candidate) => candidate.id === profileId);
        if (!next) return;
        this.request = { ...r, profile: next, routePinnedByUser: true, autoSwitchedToSet: false };
        void this.prepare();
    }
    change(update: { selected?: string[]; fidelity?: ConversionFidelity; delivery?: WaveDiskDeliveryInput }) {
        if (!this.request || this.locked || this.request.phase === 'inspecting') return;
        const delivery = update.delivery
            ? normalizeDelivery(this.request.delivery, update.delivery)
            : this.request.delivery;
        this.request = {
            ...this.request,
            ...(update.selected !== undefined ? { selected: update.selected } : {}),
            ...(update.fidelity !== undefined ? { fidelity: update.fidelity } : {}),
            delivery,
        };
        void this.prepare();
    }
    uncheckBlocked() {
        const r = this.request;
        if (!r || this.locked || r.phase === 'inspecting') return;
        const blocked = extractBlockedReasons(r.plan);
        if (!blocked.size) return;
        this.change({ selected: r.selected.filter((id) => !blocked.has(id)) });
    }
    async prepare() {
        const r = this.request;
        if (!r || this.locked || r.phase === 'inspecting') return;
        const gen = this.invalidate(),
            { signal } = this.controller!;
        this.release(r.plan);
        this.request = { ...r, plan: null, error: '', phase: 'idle' };
        if (!r.profile || !r.selected.length) return;
        this.request = { ...this.request, phase: 'preparing' };
        try {
            const plan = await this.transport.prepareConversion(
                {
                    profileId: r.profile.id,
                    source: r.source,
                    destination: buildDestination(r.profile, r.delivery),
                    options: { documentId: r.source.documentId, waveIds: [...r.selected] },
                    fidelity: r.fidelity,
                },
                signal,
            );
            if (gen !== this.identity || !this.request) {
                this.release(plan);
                return;
            }
            const setProfile = r.routes.find((candidate) => candidate.outputKind === 'NEW_IMAGE_SET');
            if (!r.routePinnedByUser && !isDiskSetProfile(r.profile) && setProfile && hasDiskSpaceOverflow(plan)) {
                this.release(plan);
                const currentDelivery = this.request.delivery;
                const nextDelivery: WaveDiskDelivery =
                    currentDelivery.kind === 'download'
                        ? {
                              ...currentDelivery,
                              folderName:
                                  currentDelivery.folderName && currentDelivery.folderName !== 'TX16W Waves'
                                      ? currentDelivery.folderName
                                      : deriveFolderName(currentDelivery.filename),
                          }
                        : currentDelivery;
                this.request = {
                    ...this.request,
                    profile: setProfile,
                    delivery: nextDelivery,
                    autoSwitchedToSet: true,
                    plan: null,
                };
                const setPlan = await this.transport.prepareConversion(
                    {
                        profileId: setProfile.id,
                        source: r.source,
                        destination: buildDestination(setProfile, nextDelivery),
                        options: { documentId: r.source.documentId, waveIds: [...r.selected] },
                        fidelity: r.fidelity,
                    },
                    signal,
                );
                if (gen !== this.identity || !this.request) {
                    this.release(setPlan);
                    return;
                }
                this.request = { ...this.request, plan: setPlan, phase: 'ready' };
                return;
            }
            this.request = { ...this.request, plan, phase: 'ready' };
        } catch (reason) {
            if (gen === this.identity && this.request)
                this.request = { ...this.request, phase: 'idle', error: userFacingMessage(reason) };
        }
    }
    renameDownload(name: string) {
        const r = this.request;
        if (r?.delivery.kind !== 'download' || this.locked) return;
        this.request = {
            ...r,
            delivery: isDiskSetProfile(r.profile)
                ? { ...r.delivery, folderName: name }
                : { ...r.delivery, filename: name },
        };
    }
    async execute() {
        const r = this.request;
        if (!r?.plan || !(this.canCreate || r.phase === 'unconfirmed' || r.phase === 'save-again')) return;
        const diskSet = isDiskSetProfile(r.profile);
        const disks = extractPlannedDisks(r.plan);
        const gen = this.identity;
        this.request = {
            ...r,
            error: '',
            phase: 'executing',
            progressLabel: diskSet ? 'Creating disk set' : 'Creating disk image',
            progressPercent: null,
            completion: null,
        };
        try {
            let retained = r.retained;
            const warnings: string[] = [];
            let status = diskSet
                ? disks.length
                    ? `Created TX16W Wave disk set (${disks.length} ${disks.length === 1 ? 'disk' : 'disks'})`
                    : 'Created TX16W Wave disk set'
                : 'Created TX16W Wave disk';
            let destinationLabel =
                r.delivery.kind === 'server'
                    ? diskSet
                        ? (r.delivery.directory?.displayName ?? r.delivery.directory?.reference.relativePath ?? '')
                        : (r.delivery.file?.displayName ?? r.delivery.file?.reference.relativePath ?? '')
                    : (diskSet ? r.delivery.folderName : r.delivery.filename).trim();
            if (!retained) {
                const job =
                    r.phase === 'unconfirmed'
                        ? await this.transport.conversionExecution(r.plan.planId)
                        : await this.transport.executeConversion(r.plan, []);
                if (!job) {
                    this.request = {
                        ...r,
                        phase: 'ready',
                        progressLabel: '',
                        progressPercent: null,
                        error: diskSet
                            ? 'No execution was recorded. The reviewed disk set can be created again.'
                            : 'No execution was recorded. The reviewed disk image can be created again.',
                    };
                    return;
                }
                const result = await this.transport.waitForJob(job.jobId, (update) => {
                    if (gen === this.identity && this.request?.phase === 'executing' && update.progress) {
                        this.request = {
                            ...this.request,
                            progressLabel: update.progress.label || this.request.progressLabel,
                            progressPercent: jobProgressPercent(update.progress),
                        };
                    }
                });
                if (result.status !== 'completed') {
                    if (!['failed', 'cancelled'].includes(result.status))
                        throw new Error('Execution status is not confirmed.');
                    this.release(r.plan);
                    this.request = {
                        ...r,
                        phase: 'idle',
                        progressLabel: '',
                        progressPercent: null,
                        plan: null,
                        error: result.error ?? 'Conversion did not complete.',
                    };
                    return;
                }
                const delivered = result.result as ConversionResult | undefined;
                if (delivered?.planId !== r.plan.planId)
                    throw new Error('The execution did not confirm the reviewed plan.');
                if (r.delivery.kind === 'server') {
                    if (diskSet) {
                        const expected = r.delivery.directory?.reference;
                        if (
                            !expected ||
                            !('directory' in delivered) ||
                            delivered.directory?.rootId !== expected.rootId ||
                            delivered.directory.relativePath !== expected.relativePath
                        )
                            throw new Error('The execution did not confirm the reviewed output folder.');
                        if (delivered.warnings?.length) {
                            warnings.push(...delivered.warnings.map((warning) => warning.message));
                            status += '. ' + delivered.warnings.map((warning) => warning.message).join(' ');
                        }
                    } else {
                        const expected = r.delivery.file?.reference;
                        if (
                            !expected ||
                            !('file' in delivered) ||
                            delivered.file?.rootId !== expected.rootId ||
                            delivered.file.relativePath !== expected.relativePath
                        )
                            throw new Error('The execution did not confirm the reviewed output file.');
                        if (delivered.warnings?.length) {
                            warnings.push(...delivered.warnings.map((warning) => warning.message));
                            status += '. ' + delivered.warnings.map((warning) => warning.message).join(' ');
                        }
                    }
                } else {
                    retained = 'download' in delivered ? delivered.download : undefined;
                    if (!retained) throw new Error('The execution did not provide a Wave disk download.');
                    const target = r.plan.report?.destination;
                    if (diskSet) {
                        if (
                            !target ||
                            !('kind' in target) ||
                            target.kind !== 'NEW_IMAGE_SET' ||
                            retained.sizeBytes <= 0
                        )
                            throw new Error('The downloaded disk set does not match the reviewed plan.');
                    } else if (
                        !target ||
                        !('kind' in target) ||
                        target.kind !== 'NEW_IMAGE' ||
                        retained.sizeBytes !== target.sizeBytes
                    ) {
                        throw new Error('The downloaded image does not match the reviewed disk size.');
                    }
                }
            }
            let revealToken: string | null = null;
            if (r.delivery.kind === 'download' && retained) {
                const targetName = (diskSet ? r.delivery.folderName : r.delivery.filename).trim();
                if (gen === this.identity && this.request) {
                    this.request = {
                        ...this.request,
                        progressLabel: diskSet ? 'Saving disk set' : 'Saving disk image',
                        progressPercent: null,
                    };
                }
                try {
                    const outcome = await this.publish(retained, targetName, diskSet ? 'set' : 'image');
                    if (!outcome.saved) {
                        this.request = {
                            ...r,
                            retained,
                            phase: 'save-again',
                            progressLabel: '',
                            progressPercent: null,
                            error: diskSet
                                ? 'Disk set created. Choose where to save it.'
                                : 'Disk image created. Choose where to save it.',
                        };
                        return;
                    }
                    revealToken = outcome.revealToken ?? null;
                    if (outcome.destinationLabel) destinationLabel = outcome.destinationLabel;
                } catch (reason) {
                    this.request = {
                        ...r,
                        retained,
                        phase: 'save-again',
                        progressLabel: '',
                        progressPercent: null,
                        error: userFacingMessage(reason),
                    };
                    return;
                }
                await this.transport.deleteRetainedPackage(retained).catch(() => undefined);
            }
            this.release(r.plan);
            if (gen !== this.identity) {
                releaseExportRevealToken(revealToken);
                return;
            }
            this.request = {
                ...r,
                retained: undefined,
                plan: null,
                phase: 'completed',
                progressLabel: '',
                progressPercent: 100,
                error: '',
                completion: {
                    headline: diskSet ? 'Wave disk set created' : 'Wave disk image created',
                    detail: destinationLabel ? `${status} at ${destinationLabel}.` : `${status}.`,
                    rows: [
                        { label: 'Source', value: r.sourceName },
                        ...(destinationLabel ? [{ label: 'Destination', value: destinationLabel, mono: true }] : []),
                    ],
                    warnings,
                    revealToken,
                    revealKind: revealToken ? (diskSet ? 'directory' : 'file') : null,
                    revealError: '',
                },
            };
            this.setStatus(status);
        } catch (reason) {
            this.request = {
                ...r,
                phase: 'unconfirmed',
                progressLabel: '',
                progressPercent: null,
                error: userFacingMessage(reason),
            };
        }
    }
}
