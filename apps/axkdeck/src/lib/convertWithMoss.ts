import type { components } from './generated/axklibApiV1';
import type { JobState } from './transport';

export type ConvertWithMossMode = components['schemas']['ConvertWithMossMode'];
export type ConvertWithMossStatus = components['schemas']['ConvertWithMossStatus'];
export type ConvertWithMossDetectionSource = components['schemas']['ConvertWithMossDetectionSource'];
export type ConvertWithMossSampleOutput = components['schemas']['ConvertWithMossSampleOutput'];
export type ConvertWithMossFormatDescriptor = components['schemas']['ConvertWithMossFormatDescriptor'];
export type ConvertWithMossSettings = components['schemas']['ConvertWithMossSettings'];
export type ConvertWithMossSettingsUpdateRequest = components['schemas']['ConvertWithMossSettingsUpdateRequest'];
export type ConvertWithMossImportSource = components['schemas']['ConvertWithMossImportSource'];
export type ConvertWithMossImportRequest = components['schemas']['ConvertWithMossImportRequest'];
export type ConvertWithMossImportResult = components['schemas']['ConvertWithMossImportResult'];
export type StagedConvertWithMossObjectCounts = components['schemas']['StagedConvertWithMossObjectCounts'];
export type StagedConvertWithMossItem = components['schemas']['StagedConvertWithMossItem'];
export type ImageSessionConvertWithMossExportRoot = components['schemas']['ImageSessionConvertWithMossExportRoot'];
export type ConvertWithMossExportDestination = components['schemas']['ConvertWithMossExportDestination'];
export type ConvertWithMossExportRequest = components['schemas']['ConvertWithMossExportRequest'];
export type ConvertWithMossExportResult = components['schemas']['ConvertWithMossExportResult'];

export interface ConvertWithMossFormatGroup {
    readonly group: string;
    readonly formats: readonly ConvertWithMossFormatDescriptor[];
}

export interface ConvertWithMossTransport {
    convertWithMossSettings(): Promise<ConvertWithMossSettings>;
    updateConvertWithMossSettings(input: ConvertWithMossSettingsUpdateRequest): Promise<ConvertWithMossSettings>;
    refreshConvertWithMossSettings(): Promise<ConvertWithMossSettings>;
    startConvertWithMossImport(request: ConvertWithMossImportRequest): Promise<JobState>;
    releaseConvertWithMossStagedImport(stagedImportId: string): Promise<void>;
    startImageConvertWithMossExport(
        sessionId: number,
        destinationFormat: string,
        roots: ImageSessionConvertWithMossExportRoot[],
        destination: ConvertWithMossExportDestination,
    ): Promise<JobState>;
    adoptServerJob(serverJobId: string, operationId: string): JobState;
}

/**
 * Groups dynamically discovered ConvertWithMoss CLI formats by vendor/category.
 * Never drops or filters unknown IDs: unrecognized future CLI tokens always appear under "Other".
 */
export function groupConvertWithMossFormats(
    formats: readonly ConvertWithMossFormatDescriptor[],
): ConvertWithMossFormatGroup[] {
    const byGroup = new Map<string, ConvertWithMossFormatDescriptor[]>();
    for (const format of formats) {
        const groupName = format.group.trim() || 'Other';
        let list = byGroup.get(groupName);
        if (!list) {
            list = [];
            byGroup.set(groupName, list);
        }
        list.push(format);
    }
    const groups = Array.from(byGroup.entries()).map(([group, items]) => ({
        group,
        formats: items.toSorted((left, right) => {
            const labelCmp = left.label.localeCompare(right.label, undefined, { sensitivity: 'base' });
            return labelCmp !== 0 ? labelCmp : left.id.localeCompare(right.id);
        }),
    }));
    return groups.toSorted((left, right) => {
        if (left.group === 'Other' && right.group !== 'Other') return 1;
        if (right.group === 'Other' && left.group !== 'Other') return -1;
        return left.group.localeCompare(right.group, undefined, { sensitivity: 'base' });
    });
}

export const convertWithMossWebsiteUrl = 'https://www.mossgrabers.de/Software/ConvertWithMoss/ConvertWithMoss.html';

export const convertWithMossModeOptions: readonly { mode: ConvertWithMossMode; label: string }[] = [
    { mode: 'AUTO', label: 'Auto-detect' },
    { mode: 'CUSTOM', label: 'Custom path' },
    { mode: 'DISABLED', label: 'Disabled' },
];

export type ConvertWithMossBadgeTone = 'success' | 'warning' | 'danger' | 'muted';

export function describeConvertWithMossStatusBadge(
    settings: ConvertWithMossSettings | null,
    loading: boolean,
    refreshing: boolean,
): { label: string; tone: ConvertWithMossBadgeTone } {
    if (loading && !settings) return { label: 'Loading…', tone: 'muted' };
    if (refreshing) return { label: 'Detecting…', tone: 'muted' };
    if (!settings) return { label: 'Unavailable', tone: 'muted' };
    switch (settings.status) {
        case 'AVAILABLE':
            return {
                label: settings.version ? `Ready · v${settings.version}` : 'Ready',
                tone: 'success',
            };
        case 'DISABLED':
            return { label: 'Disabled', tone: 'muted' };
        case 'UNSUPPORTED_VERSION':
            return {
                label: settings.version ? `v${settings.version} unsupported` : 'Unsupported version',
                tone: 'warning',
            };
        case 'ERROR':
            return { label: 'Error', tone: 'danger' };
        default:
            return { label: 'Not found', tone: 'warning' };
    }
}

export function describeConvertWithMossCapabilities(
    settings: ConvertWithMossSettings | null,
    editable: boolean,
): string {
    if (!settings) return 'Querying ConvertWithMoss availability from axklib-server…';
    if (settings.status === 'AVAILABLE') {
        const importCount = settings.importSourceFormats.length;
        const exportCount = settings.exportDestinationFormats.length;
        const importNoun = importCount === 1 ? 'format' : 'formats';
        const exportNoun = exportCount === 1 ? 'format' : 'formats';
        const scope =
            settings.supportsImport && settings.supportsExport
                ? 'A-Series read & write supported'
                : settings.supportsImport
                  ? 'A-Series import supported'
                  : 'A-Series export supported';
        const hostNote = editable ? scope : 'Hosted by remote axklib-server';
        return `${importCount} import ${importNoun} · ${exportCount} export ${exportNoun} · ${hostNote}`;
    }
    if (settings.status === 'ERROR') {
        return editable
            ? 'Install ConvertWithMoss 22.2.0+ or select a custom executable path.'
            : 'ConvertWithMoss is currently unavailable on the remote server.';
    }
    if (
        editable &&
        !settings.cliOverrideActive &&
        (settings.status === 'UNSUPPORTED_VERSION' || (settings.status === 'UNAVAILABLE' && settings.mode === 'CUSTOM'))
    ) {
        return 'Install ConvertWithMoss 22.2.0+ or select a custom executable path.';
    }
    return settings.statusMessage || 'Install ConvertWithMoss 22.2.0+ or select a custom executable path.';
}

export function buildLocalConvertWithMossSettingsCommit(input: {
    mode: ConvertWithMossMode;
    revision: number;
    executablePath: string;
    executableCandidateId: string | null;
    stagingDirectory: string;
    stagingCandidateId: string | null;
}) {
    const trimmedExec = input.executablePath.trim();
    const trimmedStaging = input.stagingDirectory.trim();
    return {
        mode: input.mode,
        revision: input.revision,
        executableCandidateId: input.mode === 'CUSTOM' ? input.executableCandidateId : null,
        executablePath: input.mode === 'CUSTOM' && !input.executableCandidateId ? trimmedExec || null : null,
        clearExecutable: input.mode !== 'CUSTOM',
        stagingCandidateId: input.stagingCandidateId,
        stagingDirectory: !input.stagingCandidateId ? trimmedStaging || null : null,
        clearStaging: !input.stagingCandidateId && trimmedStaging.length === 0,
    };
}

export function buildConvertWithMossSettingsUpdateRequest(input: {
    mode: ConvertWithMossMode;
    revision: number;
    executablePath: string;
    stagingDirectory: string;
}): ConvertWithMossSettingsUpdateRequest {
    const trimmedExec = input.executablePath.trim();
    const trimmedStaging = input.stagingDirectory.trim();
    return {
        mode: input.mode,
        revision: input.revision,
        executablePath: input.mode === 'CUSTOM' ? trimmedExec || null : null,
        stagingDirectory: trimmedStaging || null,
    };
}

export function shouldCloseConvertWithMossSettingsOnSave(settings: ConvertWithMossSettings): boolean {
    if (settings.configurationIssue) return false;
    if (settings.status === 'AVAILABLE' || settings.status === 'DISABLED') return true;
    return settings.cliOverrideActive && settings.status !== 'ERROR';
}

export function describeConvertWithMossFooterStatus(state: {
    submitError: string;
    loadError: string;
    loading: boolean;
    refreshing: boolean;
    busy: boolean;
    settings: ConvertWithMossSettings | null;
    editable: boolean;
    modeEditable: boolean;
    stagingEditable: boolean;
    dirty: boolean;
    savedRetention?: boolean;
}): string {
    if (state.submitError) return state.submitError;
    if (state.loadError) return state.loadError;
    if (state.loading && !state.settings) return 'Loading ConvertWithMoss status…';
    if (state.refreshing) return 'Detecting ConvertWithMoss…';
    if (state.busy) return 'Saving settings…';
    if (!state.settings) return '';
    if (!state.editable) return 'Read-only on remote server';
    if (!state.modeEditable && !state.stagingEditable) return 'Locked by server CLI flags';
    if (state.dirty) return 'Unsaved changes';
    if (state.savedRetention) {
        switch (state.settings.status) {
            case 'ERROR':
                return 'Saved — verification failed';
            case 'UNSUPPORTED_VERSION':
                return 'Saved — unsupported version';
            case 'UNAVAILABLE':
                return 'Saved — ConvertWithMoss not found';
            default:
                return 'Saved on server';
        }
    }
    return 'Saved on server';
}

export function describeConvertWithMossLockNotice(
    settings: ConvertWithMossSettings | null,
    editable: boolean,
): string | null {
    if (!settings) return null;
    if (!editable) {
        return 'Configured on the remote server host. Executable and staging paths are read-only from remote clients.';
    }
    if (settings.cliOverrideActive && settings.stagingOverriddenByCli) {
        return 'Executable and staging folder are locked by axklib-server command-line flags.';
    }
    if (settings.cliOverrideActive) {
        return 'ConvertWithMoss executable mode is locked by an axklib-server command-line flag.';
    }
    if (settings.stagingOverriddenByCli) {
        return 'Staging folder is locked by an axklib-server command-line flag.';
    }
    return null;
}

export function describeConvertWithMossErrorNotice(
    settings: ConvertWithMossSettings | null,
    submitError: string,
    loadError: string,
): string {
    return (
        submitError ||
        loadError ||
        settings?.configurationIssue ||
        (settings?.status === 'ERROR' ? settings.statusMessage || 'ConvertWithMoss verification failed.' : '')
    );
}

export function describeConvertWithMossWarningNotice(
    settings: ConvertWithMossSettings | null,
    editable: boolean,
    hasError: boolean,
): string | null {
    if (!settings || !editable || settings.cliOverrideActive || hasError) return null;
    if (settings.status === 'UNSUPPORTED_VERSION') {
        return (
            settings.statusMessage ||
            'Installed ConvertWithMoss version is older than 22.2.0. Upgrade or select a newer executable.'
        );
    }
    if (settings.status === 'UNAVAILABLE') {
        if (settings.mode === 'CUSTOM') {
            return (
                settings.statusMessage || 'Configured ConvertWithMoss executable was not found or is not executable.'
            );
        }
        return 'ConvertWithMoss was not found automatically. Browse to ConvertWithMossCLI.exe (Windows), ConvertWithMoss.app (macOS), or the Linux CLI binary.';
    }
    return null;
}

export function describeConvertWithMossPathFields(
    settings: ConvertWithMossSettings | null,
    mode: ConvertWithMossMode,
    editable: boolean,
): { executableLabel: string; resolvedExecutableDisplay: string; stagingPlaceholder: string } {
    if (!editable) {
        return {
            executableLabel: 'Server executable (read-only)',
            resolvedExecutableDisplay: 'Managed on remote server host',
            stagingPlaceholder: 'Managed on remote server host',
        };
    }
    return {
        executableLabel: mode === 'DISABLED' ? 'Executable (disabled)' : 'Resolved executable (auto-detected)',
        resolvedExecutableDisplay:
            settings?.resolvedExecutablePath ?? (mode === 'DISABLED' ? 'Disabled' : 'Not detected'),
        stagingPlaceholder: settings?.effectiveStagingDirectory
            ? `Default (${settings.effectiveStagingDirectory})`
            : 'Default (<state>/convertwithmoss-staging)',
    };
}

const windowsReservedBasenamePattern = /^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)/i;

export function deriveConvertWithMossLibraryName(displayName: string, isDirectory: boolean): string {
    let base = displayName.trim();
    if (!base) return '';
    // Strip multi-file selection suffixes such as " (+2 more)" or " (3 files)".
    base = base
        .replace(/\s+\(\+\d+\s+more\)$/i, '')
        .replace(/\s+\(\d+\s+files\)$/i, '')
        .trim();
    // Strip trailing separators before taking the final path component.
    base = base.replace(/[/\\]+$/, '');
    const slash = Math.max(base.lastIndexOf('/'), base.lastIndexOf('\\'));
    if (slash >= 0) base = base.slice(slash + 1);
    if (!isDirectory) {
        const dot = base.lastIndexOf('.');
        if (dot > 0) base = base.slice(0, dot);
    }
    base = base
        .replace(/[<>:"/\\|?*\u0000-\u001f\u007f]/g, '_')
        .replace(/\s+/g, ' ')
        .replace(/^[-.\s]+/, '')
        .replace(/[.\s]+$/, '');
    if (!base || base === '.' || base === '..') return '';
    if (windowsReservedBasenamePattern.test(base)) base = `_${base}`;
    return base.slice(0, 64).replace(/[.\s]+$/, '');
}

export function isConvertWithMossImportReady(settings: ConvertWithMossSettings | null): boolean {
    return Boolean(
        settings &&
        settings.status === 'AVAILABLE' &&
        settings.supportsImport &&
        settings.importSourceFormats.length > 0,
    );
}

export function isConvertWithMossExportReady(settings: ConvertWithMossSettings | null): boolean {
    return Boolean(
        settings &&
        settings.status === 'AVAILABLE' &&
        settings.supportsExport &&
        settings.exportDestinationFormats.length > 0,
    );
}
