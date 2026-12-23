import { describe, expect, it } from 'vitest';
import type { DeviceCandidate } from '../../lib/httpDevices';
import {
    classifyDeviceCandidate,
    formatDeviceCapacity,
    formatHostVolume,
    partitionDeviceCandidates,
} from './devicePresentation';

function makeCandidate(overrides: Partial<DeviceCandidate> = {}): DeviceCandidate {
    return {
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
        ...overrides,
    };
}

describe('devicePresentation', () => {
    it('formats human-readable capacities across MiB, GB, and TB ranges', () => {
        expect(formatDeviceCapacity(512)).toBe('512 B');
        expect(formatDeviceCapacity(256_901_120)).toBe('245 MiB');
        expect(formatDeviceCapacity(32_000_000_000)).toBe('32 GB');
        expect(formatDeviceCapacity(128_320_801_792)).toBe('128.3 GB');
        expect(formatDeviceCapacity(2_000_400_000_000)).toBe('2.00 TB');
    });

    it('keeps unmounted raw/SFS removable cards visible with rich disambiguation metadata', () => {
        const classified = classifyDeviceCandidate(makeCandidate(), 'open');
        expect(classified.hiddenByDefault).toBe(false);
        expect(classified.triggerLabel).toBe('Generic MassStorageClass · 245 MiB · \\\\.\\PhysicalDrive9');
        expect(classified.secondaryLine).toContain('\\\\.\\PhysicalDrive9');
        expect(classified.secondaryLine).toContain('VID:PID 05e3:0748');
        expect(classified.secondaryLine).toContain('USB Storage');
        expect(classified.badges.map((b) => b.text)).toContain('Unmounted');
        expect(classified.cautionBanner).toBe('');
    });

    it('hides mounted exFAT thumb drives and non-removable 2 TB SSDs by default in open mode', () => {
        const thumb = makeCandidate({
            id: 'thumb',
            model: 'Samsung Flash Drive FIT',
            sizeBytes: 128_320_801_792,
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
        });
        const ssd = makeCandidate({
            id: 'ssd',
            model: 'Samsung SSD 970 EVO 2TB',
            sizeBytes: 2_000_400_000_000,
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
        });

        const thumbInfo = classifyDeviceCandidate(thumb, 'open');
        expect(thumbInfo.hiddenByDefault).toBe(true);
        expect(thumbInfo.badges.map((b) => b.text)).toEqual(['Mounted', 'exFAT', '> 8 GiB']);
        expect(thumbInfo.cautionBanner).toContain('/media/usb/USB_BACKUP ("USB_BACKUP")');

        const ssdInfo = classifyDeviceCandidate(ssd, 'open');
        expect(ssdInfo.hiddenByDefault).toBe(true);
        expect(ssdInfo.badges.map((b) => b.text)).toEqual(['Mounted', 'NTFS', '> 8 GiB']);

        const partitioned = partitionDeviceCandidates([makeCandidate(), thumb, ssd], 'open', false, '');
        expect(partitioned.visible.map((v) => v.candidate.id)).toEqual(['cf-1']);
        expect(partitioned.hiddenCount).toBe(2);
        expect(partitioned.hiddenSummary).toBe('2 mounted or OS-formatted USB drives hidden');

        const revealed = partitionDeviceCandidates([makeCandidate(), thumb, ssd], 'open', true, '');
        expect(revealed.visible).toHaveLength(3);
        expect(revealed.hiddenSummary).toBe('Showing 2 mounted or OS-formatted USB drives');

        const selectedWhileUnchecked = partitionDeviceCandidates([makeCandidate(), thumb, ssd], 'open', false, 'thumb');
        expect(selectedWhileUnchecked.visible.map((v) => v.candidate.id)).toEqual(['cf-1', 'thumb']);
        expect(selectedWhileUnchecked.hiddenSummary).toBe('1 mounted or OS-formatted USB drive hidden');
    });

    it('keeps unmounted removable FAT32/exFAT cards visible in create mode while hiding NTFS and mounted drives', () => {
        const unmountedExfatCard = makeCandidate({
            id: 'new-sd',
            model: 'SDXC Card',
            sizeBytes: 32_000_000_000,
            removable: true,
            hostVolumes: [
                { device: '/dev/sdb1', mountPoint: '', filesystem: 'exFAT', label: 'NEW_SD', mounted: false },
            ],
        });
        const unmountedNtfs = makeCandidate({
            id: 'ntfs-disk',
            model: 'Backup Drive',
            sizeBytes: 500_000_000_000,
            removable: true,
            hostVolumes: [{ device: '/dev/sdc1', mountPoint: '', filesystem: 'NTFS', label: 'BACKUP', mounted: false }],
        });
        expect(classifyDeviceCandidate(unmountedExfatCard, 'open').hiddenByDefault).toBe(true);
        expect(classifyDeviceCandidate(unmountedExfatCard, 'create').hiddenByDefault).toBe(false);
        expect(classifyDeviceCandidate(unmountedExfatCard, 'create').badges.map((b) => b.text)).toEqual([
            'exFAT',
            '> 8 GiB',
        ]);
        expect(classifyDeviceCandidate(unmountedNtfs, 'create').hiddenByDefault).toBe(true);
    });

    it('does not hide unmounted or mounted FAT12/FAT16 sampler media in open mode while hiding mounted FAT16 in create mode', () => {
        const fat16 = makeCandidate({
            id: 'zip',
            model: 'Iomega ZIP 100',
            sizeBytes: 100_663_296,
            removable: true,
            hostVolumes: [{ device: '/dev/sdd1', mountPoint: '', filesystem: 'FAT16', label: 'A4000', mounted: false }],
        });
        expect(classifyDeviceCandidate(fat16, 'open').hiddenByDefault).toBe(false);
        expect(formatHostVolume(fat16.hostVolumes[0]!)).toBe('/dev/sdd1 ("A4000") · FAT16 · Unmounted');

        const mountedFat16 = makeCandidate({
            id: 'zip-mounted',
            model: 'Iomega ZIP 100',
            sizeBytes: 100_663_296,
            removable: true,
            hostVolumes: [
                { device: '/dev/sdd1', mountPoint: '/media/A4000', filesystem: 'FAT16', label: 'A4000', mounted: true },
            ],
        });
        const openView = classifyDeviceCandidate(mountedFat16, 'open');
        expect(openView.hiddenByDefault).toBe(false);
        expect(openView.badges[0]).toEqual({ text: 'Mounted', tone: 'warning' });
        expect(openView.cautionBanner).toContain('read-only browsing works while mounted');

        const createView = classifyDeviceCandidate(mountedFat16, 'create');
        expect(createView.hiddenByDefault).toBe(true);
        expect(createView.badges[0]).toEqual({ text: 'Mounted', tone: 'danger' });
    });
});
