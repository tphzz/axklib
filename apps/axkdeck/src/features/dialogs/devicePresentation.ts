import type { DeviceCandidate, DeviceHostVolume } from '../../lib/httpDevices';

export const MAXIMUM_SFS_BYTES = 8 * 1024 * 1024 * 1024;

export type DevicePickerMode = 'open' | 'create';

export interface DeviceBadge {
    text: string;
    tone: 'danger' | 'warning' | 'neutral';
}

export interface ClassifiedDeviceCandidate {
    candidate: DeviceCandidate;
    primaryTitle: string;
    capacityText: string;
    triggerLabel: string;
    secondaryLine: string;
    secondaryParts: string[];
    badges: DeviceBadge[];
    hiddenByDefault: boolean;
    hiddenReason: string;
    mountSummary: string;
    cautionBanner: string;
}

const OS_SYSTEM_FILESYSTEMS = new Set([
    'ntfs',
    'ntfs3',
    'ext2',
    'ext3',
    'ext4',
    'ext-family',
    'btrfs',
    'xfs',
    'apfs',
    'hfs',
    'hfs+',
    'hfsplus',
    'refs',
    'zfs',
    'bitlocker',
    'luks',
    'crypto_luks',
    'swap',
    'udf',
    'f2fs',
    'jfs',
    'reiserfs',
    'fuseblk',
]);

const OS_REMOVABLE_NON_SAMPLER_FILESYSTEMS = new Set(['exfat', 'fat32']);

function trimDecimalZeros(value: string): string {
    return value.replace(/\.0+$/, '').replace(/(\.\d*[1-9])0+$/, '$1');
}

export function formatDeviceCapacity(bytes: number): string {
    if (!Number.isFinite(bytes) || bytes <= 0) return '0 B';
    if (bytes < 1024) return `${Math.round(bytes)} B`;
    if (bytes < 1024 * 1024) return `${trimDecimalZeros((bytes / 1024).toFixed(1))} KiB`;
    if (bytes < 1024 * 1024 * 1024) {
        const mib = bytes / (1024 * 1024);
        const rounded =
            Math.abs(mib - Math.round(mib)) < 0.05 ? Math.round(mib).toString() : trimDecimalZeros(mib.toFixed(1));
        return `${rounded} MiB`;
    }
    if (bytes < 1_000_000_000_000) {
        const gb = bytes / 1e9;
        return `${trimDecimalZeros(gb.toFixed(gb >= 100 ? 1 : 2))} GB`;
    }
    return `${(bytes / 1e12).toFixed(2)} TB`;
}

export function formatHostVolume(volume: DeviceHostVolume): string {
    const location = volume.mountPoint || volume.device || '';
    const labeled = volume.label
        ? location
            ? `${location} ("${volume.label}")`
            : `"${volume.label}"`
        : location || 'OS volume';
    const parts = [labeled];
    if (volume.filesystem) parts.push(volume.filesystem);
    parts.push(volume.mounted ? 'Mounted' : 'Unmounted');
    return parts.join(' · ');
}

export function formatVidPid(identity: DeviceCandidate['identity']): string {
    if (!identity.usbVendorId && !identity.usbProductId) return '';
    return `${identity.usbVendorId || '?'}:${identity.usbProductId || '?'}`;
}

const SAMPLER_COMPATIBLE_FAT_FILESYSTEMS = new Set(['fat12', 'fat16', 'vfat', 'msdos', 'fat']);

function isSamplerCompatibleFat(fs: string): boolean {
    const key = fs.trim().toLowerCase();
    return Boolean(key) && SAMPLER_COMPATIBLE_FAT_FILESYSTEMS.has(key);
}

function isNonSamplerFilesystem(fs: string, mode: DevicePickerMode): boolean {
    const key = fs.trim().toLowerCase();
    if (!key) return false;
    if (OS_SYSTEM_FILESYSTEMS.has(key)) return true;
    return mode === 'open' && OS_REMOVABLE_NON_SAMPLER_FILESYSTEMS.has(key);
}

function isAnyNonSamplerFilesystem(fs: string): boolean {
    const key = fs.trim().toLowerCase();
    return Boolean(key) && (OS_SYSTEM_FILESYSTEMS.has(key) || OS_REMOVABLE_NON_SAMPLER_FILESYSTEMS.has(key));
}

function conciseVolumeSummary(volumes: readonly DeviceHostVolume[]): string {
    if (!volumes.length) return '';
    const first = volumes[0]!;
    const head = first.mountPoint
        ? first.label
            ? `${first.mountPoint} ("${first.label}")`
            : first.mountPoint
        : first.filesystem || first.label || first.device;
    const withFs = first.mountPoint && first.filesystem ? `${head} · ${first.filesystem}` : head;
    return volumes.length > 1 ? `${withFs} (+${volumes.length - 1} more)` : withFs;
}

export function classifyDeviceCandidate(
    candidate: DeviceCandidate,
    mode: DevicePickerMode = 'open',
): ClassifiedDeviceCandidate {
    const volumes = candidate.hostVolumes ?? [];
    const mountedVolumes = volumes.filter((volume) => volume.mounted);
    const hasMounted = mountedVolumes.length > 0;
    const detectedFs = [
        ...new Set(volumes.map((volume) => volume.filesystem.trim()).filter((value) => value.length > 0)),
    ];
    const blockingFs = detectedFs.filter((fs) => isNonSamplerFilesystem(fs, mode));
    const advisoryNonSamplerFs = detectedFs.filter((fs) => isAnyNonSamplerFilesystem(fs));
    const oversized = candidate.sizeBytes > MAXIMUM_SFS_BYTES;
    const nonRemovableLarge = !candidate.removable && oversized;
    const mountedSamplerFat =
        hasMounted &&
        blockingFs.length === 0 &&
        !nonRemovableLarge &&
        mountedVolumes.every((volume) => isSamplerCompatibleFat(volume.filesystem));

    // Mounted FAT12/FAT16 removable sampler media stays visible in Open mode (it can be
    // browsed read-only while mounted), while Create mode keeps all mounted media hidden.
    const hiddenByDefault =
        (hasMounted && !(mode === 'open' && mountedSamplerFat)) || blockingFs.length > 0 || nonRemovableLarge;
    let hiddenReason = '';
    if (hasMounted && !(mode === 'open' && mountedSamplerFat)) hiddenReason = 'Mounted in operating system';
    else if (blockingFs.length > 0) hiddenReason = `OS filesystem (${blockingFs.join(', ')})`;
    else if (nonRemovableLarge) hiddenReason = 'Non-removable drive over 8 GiB';

    const badges: DeviceBadge[] = [];
    if (hasMounted) badges.push({ text: 'Mounted', tone: mode === 'open' && mountedSamplerFat ? 'warning' : 'danger' });
    if (advisoryNonSamplerFs.length > 0) {
        badges.push({ text: advisoryNonSamplerFs[0]!, tone: 'warning' });
    } else if (detectedFs.length > 0) {
        badges.push({ text: detectedFs[0]!, tone: 'neutral' });
    }
    if (oversized && badges.length < 3) {
        badges.push({ text: '> 8 GiB', tone: 'warning' });
    }
    if (!hasMounted && detectedFs.length === 0 && badges.length < 3) {
        badges.push({ text: 'Unmounted', tone: 'neutral' });
    }

    const primaryTitle = candidate.model.trim() || candidate.identity.usbProduct.trim() || 'USB storage device';
    const capacityText = formatDeviceCapacity(candidate.sizeBytes);
    const mountSummary = conciseVolumeSummary(mountedVolumes.length ? mountedVolumes : volumes);

    const triggerParts = [primaryTitle, capacityText];
    if (candidate.identity.devicePath) triggerParts.push(candidate.identity.devicePath);
    if (hasMounted && mountedVolumes[0]?.mountPoint) {
        const mountTag = mountedVolumes[0].filesystem
            ? `${mountedVolumes[0].mountPoint} ${mountedVolumes[0].filesystem}`
            : mountedVolumes[0].mountPoint;
        triggerParts.push(mountTag);
    } else if (advisoryNonSamplerFs.length > 0) {
        triggerParts.push(advisoryNonSamplerFs[0]!);
    }

    const secondaryParts: string[] = [];
    if (mountSummary) secondaryParts.push(mountSummary);
    if (candidate.identity.devicePath) secondaryParts.push(candidate.identity.devicePath);
    const vidPid = formatVidPid(candidate.identity);
    if (vidPid) secondaryParts.push(`VID:PID ${vidPid}`);
    const reader = candidate.identity.usbProduct.trim() || candidate.identity.usbManufacturer.trim();
    if (reader && reader.toLowerCase() !== primaryTitle.toLowerCase()) secondaryParts.push(reader);

    let cautionBanner = '';
    if (mode === 'open' && mountedSamplerFat) {
        const detail = mountSummary || 'OS mount';
        cautionBanner = `Mounted by the operating system (${detail}) — read-only browsing works while mounted; unmount or eject it in the OS before opening for Read & write on macOS/Linux.`;
    } else if (mode === 'open' && hiddenByDefault) {
        const detail = mountSummary || hiddenReason;
        cautionBanner = hasMounted
            ? `This drive is currently mounted by the operating system (${detail}). Yamaha A-series SFS disks are not mounted as OS drives — verify this is the intended device before opening.`
            : blockingFs.length > 0
              ? `This drive reports a non-sampler operating-system filesystem (${detail}) and is unlikely to contain a Yamaha sampler disk.`
              : `This ${capacityText} non-removable USB drive exceeds the 8 GiB Yamaha SFS limit — verify it contains a Yamaha SFS prefix or SCSI2SD layout before opening.`;
    }

    return {
        candidate,
        primaryTitle,
        capacityText,
        triggerLabel: triggerParts.join(' · '),
        secondaryLine: secondaryParts.join(' · '),
        secondaryParts,
        badges,
        hiddenByDefault,
        hiddenReason,
        mountSummary,
        cautionBanner,
    };
}

export function partitionDeviceCandidates(
    candidates: readonly DeviceCandidate[],
    mode: DevicePickerMode,
    showAll: boolean,
    selectedId: string,
): {
    all: ClassifiedDeviceCandidate[];
    visible: ClassifiedDeviceCandidate[];
    hiddenCount: number;
    hiddenSummary: string;
} {
    const all = candidates.map((candidate) => classifyDeviceCandidate(candidate, mode));
    const hiddenCount = all.filter((entry) => entry.hiddenByDefault).length;
    const visible = showAll ? all : all.filter((entry) => !entry.hiddenByDefault || entry.candidate.id === selectedId);
    const actuallyHidden = showAll
        ? 0
        : all.filter((entry) => entry.hiddenByDefault && entry.candidate.id !== selectedId).length;
    const noun = (count: number) => (count === 1 ? 'drive' : 'drives');
    const hiddenSummary =
        hiddenCount === 0
            ? ''
            : actuallyHidden > 0
              ? `${actuallyHidden} mounted or OS-formatted USB ${noun(actuallyHidden)} hidden`
              : `Showing ${hiddenCount} mounted or OS-formatted USB ${noun(hiddenCount)}`;
    return { all, visible, hiddenCount, hiddenSummary };
}
