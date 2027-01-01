import type { ClientUploadSource } from '../../lib/clientUploadSource';
import type { CompanionSourceResolution } from '../../lib/conversions';
import { AxklibApiError } from '../../lib/httpErrors';
import {
    inputLocationKey,
    serverDirectoryLocation,
    serverFileLocation,
    type ClientUploadLocation,
    type DirectoryLocation,
    type FileLocation,
} from '../../lib/storageLocations';
import type { ImageTransport } from '../../lib/transport';
import { userFacingMessage } from '../../lib/userFacingMessage';
import type { FloppyMember, FloppyRequest, FloppySource } from './floppyWorkflow.svelte';

export interface FloppyCompanionSearch {
    state: 'idle' | 'searching' | 'complete' | 'missing' | 'ambiguous' | 'manual' | 'error';
    message: string;
    error: string;
    requirements: CompanionSourceResolution['requirements'];
}

export const idleFloppyCompanionSearch = (): FloppyCompanionSearch => ({
    state: 'idle',
    message: '',
    error: '',
    requirements: [],
});

class ClientSourceIdentity {}
const clientSourceIdentities = new WeakMap<object, object>();

export function floppySourceKey(source: FloppySource): string | object {
    if ('kind' in source) return inputLocationKey(source);
    const key = source.identity ?? source;
    if (typeof key === 'string') return key;
    let identity = clientSourceIdentities.get(key);
    if (!identity) {
        identity = new ClientSourceIdentity();
        clientSourceIdentities.set(key, identity);
    }
    return identity;
}

type UploadedCandidate = { source: ClientUploadSource; upload: ClientUploadLocation };

export class FloppyCompanionDiscovery {
    private readonly exclusions = new Map<string | object, FileLocation | DirectoryLocation | null>();
    private readonly cleanupDebt = new Set<ClientUploadLocation>();

    constructor(
        private readonly transport: ImageTransport,
        private readonly createMember: (source: FloppySource, origin: 'SELECTED' | 'AUTO_ADDED') => FloppyMember,
        private readonly reportError: (message: string) => void,
    ) {}

    reset(): void {
        this.exclusions.clear();
    }

    exclude(member: FloppyMember): void {
        const location =
            member.input?.kind === 'server-file' || member.input?.kind === 'server-directory' ? member.input : null;
        this.exclusions.set(member.sourceIdentity, location);
    }

    include(source: FloppySource): void {
        this.exclusions.delete(floppySourceKey(source));
    }

    async releaseDebt(): Promise<void> {
        let failure: unknown;
        for (const upload of this.cleanupDebt) {
            try {
                await this.transport.releaseClientUpload(upload);
                this.cleanupDebt.delete(upload);
            } catch (error) {
                if (error instanceof AxklibApiError && error.status === 404) this.cleanupDebt.delete(upload);
                else failure = error;
            }
        }
        if (failure) throw failure;
    }

    async resolve(request: FloppyRequest, signal: AbortSignal): Promise<{ adoptedCount: number }> {
        if (!request.members.length) return { adoptedCount: 0 };
        request.status = 'discovering';
        const search = request.discovery;
        search.state = 'searching';
        search.message = 'Looking for companion disks...';
        search.error = '';
        const temporary: UploadedCandidate[] = [];
        const adopted = new Set<ClientUploadLocation>();
        let adoptedCount = 0;

        try {
            await this.releaseDebt();
            signal.throwIfAborted();
            const sources = request.members.map((member) => member.input!);
            const isDirectorySet = sources[0]!.kind === 'server-directory';
            const exclusions = [...this.exclusions.values()].filter(
                (source): source is FileLocation | DirectoryLocation =>
                    source !== null &&
                    (isDirectorySet ? source.kind === 'server-directory' : source.kind === 'server-file'),
            );
            const first = request.members[0]!.source;
            const selectedLocal = request.members
                .map(({ source }) => source)
                .filter((source): source is ClientUploadSource => !('kind' in source) && !!source.nearbySources);
            const native =
                !('kind' in first) &&
                selectedLocal.length === sources.length &&
                this.transport.connectionMode === 'local'
                    ? first.nearbySources?.bind(first)
                    : undefined;

            let result = await this.transport.resolveCompanionSources(
                {
                    formatId: 'yamaha.a-series',
                    sources,
                    exclusions,
                    searchNearby: sources[0]!.kind === 'server-file' || sources[0]!.kind === 'server-directory',
                },
                signal,
            );
            signal.throwIfAborted();

            if (result.requirements.length && native) {
                const { sources: nearby, ambiguous } = await native(
                    selectedLocal,
                    [...this.exclusions.keys()].filter((key): key is string => typeof key === 'string'),
                    signal,
                );
                signal.throwIfAborted();
                if (nearby.length + selectedLocal.length > 32) throw new Error('Companion set exceeds 32 disks');
                let bytes = 0;
                const seen = new Set(request.members.map((member) => member.sourceIdentity));
                for (const source of nearby) {
                    const key = floppySourceKey(source);
                    if (seen.has(key) || this.exclusions.has(key)) continue;
                    seen.add(key);
                    if (!Number.isSafeInteger(source.size) || source.size < 0 || source.size > 4 * 1024 * 1024)
                        throw new Error('Companion source exceeds 4 MiB');
                    bytes += source.size;
                    if (bytes > 64 * 1024 * 1024) throw new Error('Companion discovery exceeds 64 MiB');
                    signal.throwIfAborted();
                    const upload = await this.transport.uploadClientFile(source, 'DISK_IMAGE', () => undefined, signal);
                    temporary.push({ source, upload });
                    signal.throwIfAborted();
                }
                if (temporary.length) {
                    result = await this.transport.resolveCompanionSources(
                        {
                            formatId: 'yamaha.a-series',
                            sources,
                            candidates: temporary.map((candidate) => candidate.upload),
                            exclusions,
                            searchNearby: false,
                        },
                        signal,
                    );
                }
                signal.throwIfAborted();
                for (const requirement of result.requirements) {
                    if (requirement.state === 'MISSING' && ambiguous.includes(requirement.name))
                        requirement.state = 'AMBIGUOUS';
                }
            }

            const members = result.members.map((item) => {
                const location =
                    item.source.kind === 'FILE'
                        ? serverFileLocation(item.source.file, item.name)
                        : item.source.kind === 'DIRECTORY'
                          ? serverDirectoryLocation(item.source.directory, item.name)
                          : null;
                const key = location
                    ? inputLocationKey(location)
                    : JSON.stringify(['upload', item.source.kind === 'UPLOAD' ? item.source.upload.uploadId : '']);
                const existing = request.members.find(
                    (member) => member.input && inputLocationKey(member.input) === key,
                );
                if (existing) return existing;
                adoptedCount += 1;
                if (location) return this.createMember(location, 'AUTO_ADDED');
                const candidate = temporary.find((entry) => inputLocationKey(entry.upload) === key);
                if (!candidate) throw new Error('Companion resolution returned an unknown upload');
                adopted.add(candidate.upload);
                const created = this.createMember(candidate.source, 'AUTO_ADDED');
                created.upload = candidate.upload;
                created.input = candidate.upload;
                return created;
            });

            for (const old of request.members) {
                if (!members.some((member) => member.id === old.id) && old.upload) {
                    await this.transport.releaseClientUpload(old.upload);
                    old.upload = null;
                    old.input = null;
                    signal.throwIfAborted();
                }
            }
            request.members = members;
            search.requirements = result.requirements;
            const manual = sources[0]!.kind === 'client-upload' && !native;
            search.state = !result.requirements.length
                ? 'complete'
                : manual
                  ? 'manual'
                  : result.requirements.some((item) => item.state === 'AMBIGUOUS')
                    ? 'ambiguous'
                    : 'missing';
            const requiredNames = result.requirements.map((item) => item.name).filter(Boolean);
            const ambiguousNames = result.requirements
                .filter((item) => item.state === 'AMBIGUOUS')
                .map((item) => item.name)
                .filter(Boolean);
            const requiredList = requiredNames.join(', ');
            const ambiguousList = ambiguousNames.join(', ');
            search.message =
                search.state === 'complete'
                    ? ''
                    : search.state === 'manual'
                      ? requiredList
                          ? `Add ${requiredList} to complete this set. Uploaded files have no server folder.`
                          : 'Add all disks in this set. Uploaded files have no server folder.'
                      : search.state === 'ambiguous'
                        ? ambiguousList
                            ? `Multiple matching disks found for ${ambiguousList}. Add disks to choose a companion.`
                            : 'Multiple matching disks found. Add disks to choose a companion.'
                        : requiredList
                          ? `Missing companion (${requiredList}). Add the required disk to continue.`
                          : 'Missing companion disks. Add the required disk to continue.';
            return { adoptedCount };
        } catch (error) {
            if (signal.aborted) throw error;
            search.state = 'error';
            search.error = userFacingMessage(error);
            search.message = 'Companion search incomplete. Retry or add disks explicitly.';
            return { adoptedCount: 0 };
        } finally {
            for (const candidate of temporary) {
                if (
                    adopted.has(candidate.upload) &&
                    request.members.some(
                        (member) =>
                            member.upload && inputLocationKey(member.upload) === inputLocationKey(candidate.upload),
                    )
                )
                    continue;
                this.cleanupDebt.add(candidate.upload);
            }
            try {
                await this.releaseDebt();
            } catch (error) {
                const message = userFacingMessage(error);
                search.state = 'error';
                search.error = message;
                search.message = 'Companion cleanup incomplete. Retry or close to try cleanup again.';
                this.reportError(message);
            }
        }
    }
}
