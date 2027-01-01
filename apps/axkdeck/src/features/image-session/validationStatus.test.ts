import { describe, expect, it } from 'vitest';

import { allocationBlockerKey, validationStatus } from './validationStatus';

describe('validationStatus', () => {
    it.each([
        [{ valid: true, infoCount: 0, warningCount: 0, errorCount: 0 }, 'Ready'],
        [{ valid: true, infoCount: 0, warningCount: 1, errorCount: 0 }, '1 validation warning'],
        [{ valid: true, infoCount: 0, warningCount: 3, errorCount: 0 }, '3 validation warnings'],
        [{ valid: false, infoCount: 0, warningCount: 0, errorCount: 1 }, '1 validation error'],
        [{ valid: false, infoCount: 0, warningCount: 0, errorCount: 2 }, '2 validation errors'],
        [{ valid: false, infoCount: 0, warningCount: 4, errorCount: 2 }, '2 validation errors · 4 warnings'],
    ])('formats %o as %s', (summary, expected) => {
        expect(validationStatus(summary)).toBe(expected);
    });
});

describe('allocationBlockerKey', () => {
    it('flags SFS out-of-range partition and container metadata diagnostics as automatic write blockers', () => {
        const key = allocationBlockerKey(
            [
                {
                    code: 'SFS_PARTITION_OUT_OF_RANGE',
                    severity: 'ERROR',
                    message: 'partition 1 extends beyond the input image',
                    objectId: null,
                    samplerPath: 'partition 1',
                },
                {
                    code: 'SFS_CONTAINER_METADATA_INVALID',
                    severity: 'ERROR',
                    message: 'SFS superblock declares 8388608 sectors, exceeding available media',
                    objectId: null,
                    samplerPath: '',
                },
            ],
            7,
            2,
        );
        expect(key).toBe('7:2:SFS_CONTAINER_METADATA_INVALID,SFS_PARTITION_OUT_OF_RANGE');
    });
});
