import { describe, expect, it } from 'vitest';

import {
    groupConvertWithMossFormats,
    isConvertWithMossExportReady,
    isConvertWithMossImportReady,
    shouldCloseConvertWithMossSettingsOnSave,
    type ConvertWithMossSettings,
} from './convertWithMoss';

function makeSettings(overrides: Partial<ConvertWithMossSettings> = {}): ConvertWithMossSettings {
    return {
        mode: 'AUTO',
        detectionSource: 'AUTO',
        status: 'AVAILABLE',
        statusMessage: '',
        configurationEditable: true,
        cliOverrideActive: false,
        stagingOverriddenByCli: false,
        configuredExecutablePath: null,
        resolvedExecutablePath: '/opt/convertwithmoss/bin/ConvertWithMossCLI',
        configuredStagingDirectory: null,
        effectiveStagingDirectory: '/tmp/cwm-staging',
        version: '22.2.0',
        supportsImport: true,
        supportsExport: true,
        importSourceFormats: [{ id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' }],
        exportDestinationFormats: [{ id: 'sfz', label: 'SFZ', group: 'Open Standards' }],
        configurationIssue: null,
        revision: 1,
        ...overrides,
    };
}

describe('convertWithMoss helpers', () => {
    it('groups formats alphabetically with Other pinned last and routes unknown groups cleanly', () => {
        const grouped = groupConvertWithMossFormats([
            { id: 'future-x', label: 'Future X', group: 'Other' },
            { id: 'sfz', label: 'SFZ', group: 'Open Standards' },
            { id: 'sf2', label: 'SoundFont 2', group: 'Open Standards' },
            { id: 'mpc', label: 'Akai MPC Keygroups', group: 'Akai' },
            { id: 'blank-group', label: 'Blank Group Format', group: '   ' },
            { id: 'mpc-1000', label: 'Akai MPC 1000', group: 'Akai' },
        ]);

        expect(grouped.map((g) => g.group)).toEqual(['Akai', 'Open Standards', 'Other']);
        expect(grouped[0]!.formats.map((f) => f.id)).toEqual(['mpc-1000', 'mpc']);
        expect(grouped[1]!.formats.map((f) => f.id)).toEqual(['sfz', 'sf2']);
        expect(grouped[2]!.formats.map((f) => f.id)).toEqual(['blank-group', 'future-x']);
    });

    it('reports import and export readiness accurately across statuses and capabilities', () => {
        expect(isConvertWithMossImportReady(null)).toBe(false);
        expect(isConvertWithMossExportReady(null)).toBe(false);

        expect(isConvertWithMossImportReady(makeSettings())).toBe(true);
        expect(isConvertWithMossExportReady(makeSettings())).toBe(true);

        expect(isConvertWithMossImportReady(makeSettings({ status: 'UNAVAILABLE' }))).toBe(false);
        expect(isConvertWithMossExportReady(makeSettings({ status: 'DISABLED' }))).toBe(false);
        expect(isConvertWithMossImportReady(makeSettings({ status: 'UNSUPPORTED_VERSION' }))).toBe(false);
        expect(isConvertWithMossImportReady(makeSettings({ supportsImport: false }))).toBe(false);
        expect(isConvertWithMossExportReady(makeSettings({ supportsExport: false }))).toBe(false);
        expect(isConvertWithMossImportReady(makeSettings({ importSourceFormats: [] }))).toBe(false);
        expect(isConvertWithMossExportReady(makeSettings({ exportDestinationFormats: [] }))).toBe(false);
    });

    it('closes settings on save only when status is ready, disabled, or non-error CLI-locked', () => {
        expect(shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'AVAILABLE' }))).toBe(true);
        expect(shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'DISABLED' }))).toBe(true);
        expect(
            shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'UNAVAILABLE', cliOverrideActive: true })),
        ).toBe(true);
        expect(
            shouldCloseConvertWithMossSettingsOnSave(
                makeSettings({ status: 'UNSUPPORTED_VERSION', cliOverrideActive: true }),
            ),
        ).toBe(true);
        expect(
            shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'ERROR', cliOverrideActive: true })),
        ).toBe(false);
        expect(shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'UNAVAILABLE' }))).toBe(false);
        expect(shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'UNSUPPORTED_VERSION' }))).toBe(false);
        expect(shouldCloseConvertWithMossSettingsOnSave(makeSettings({ status: 'ERROR' }))).toBe(false);
        expect(
            shouldCloseConvertWithMossSettingsOnSave(
                makeSettings({ status: 'AVAILABLE', configurationIssue: 'Config file corrupted' }),
            ),
        ).toBe(false);
    });
});
