import { describe, expect, it } from 'vitest';
import { playbackRowVisible } from './auditionVisibility';

describe('playbackRowVisible', () => {
    it('accepts either the Sample Bank row or its current Sample row during sequence playback', () => {
        const context = {
            view: 'sample-banks' as const,
            playingSampleBankId: 'bank-1',
            playingObjectId: 'sample-1',
            visibleSampleBankIds: ['bank-1'],
            visibleSampleIds: [],
            visibleWaveDataIds: [],
        };
        expect(playbackRowVisible(context)).toBe(true);
        expect(
            playbackRowVisible({
                ...context,
                visibleSampleBankIds: [],
                visibleSampleIds: ['sample-1'],
            }),
        ).toBe(true);
    });

    it('rejects playback after its only row is filtered out', () => {
        expect(
            playbackRowVisible({
                view: 'samples',
                playingSampleBankId: '',
                playingObjectId: 'sample-1',
                visibleSampleBankIds: [],
                visibleSampleIds: [],
                visibleWaveDataIds: [],
            }),
        ).toBe(false);
    });

    it('accepts active Program or Sample Select rows in the programs view and rejects sequences view', () => {
        expect(
            playbackRowVisible({
                view: 'programs',
                playingProgramId: 'prog-1',
                playingSampleBankId: '',
                playingObjectId: 'sample-1',
                visibleProgramIds: ['prog-1'],
                visibleSampleBankIds: [],
                visibleSampleIds: [],
                visibleWaveDataIds: [],
            }),
        ).toBe(true);
        expect(
            playbackRowVisible({
                view: 'programs',
                playingProgramId: '',
                playingSampleBankId: 'bank-1',
                playingObjectId: 'sample-1',
                visibleProgramIds: [],
                visibleSampleBankIds: ['bank-1'],
                visibleSampleIds: [],
                visibleWaveDataIds: [],
            }),
        ).toBe(true);
        expect(
            playbackRowVisible({
                view: 'sequences',
                playingProgramId: '',
                playingSampleBankId: '',
                playingObjectId: 'wave-1',
                visibleProgramIds: [],
                visibleSampleBankIds: [],
                visibleSampleIds: [],
                visibleWaveDataIds: ['wave-1'],
            }),
        ).toBe(false);
    });
});
