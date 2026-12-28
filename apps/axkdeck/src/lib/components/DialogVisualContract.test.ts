/// <reference types="node" />

import { readdirSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';

function source(path: string): string {
    return readFileSync(resolve(process.cwd(), path), 'utf8');
}

const appStyles = source('src/app.css');
const checkboxDialogs = [
    'src/lib/components/MidiImportDialog.svelte',
    'src/lib/components/ObjectDeletionDialog.svelte',
    'src/lib/components/PackageBatchItemsTable.svelte',
    'src/lib/components/ProgramGenerationDialog.svelte',
    'src/lib/components/WaveDataCleanupDialog.svelte',
    'src/lib/components/WorkspaceManager.svelte',
];
const segmentedControls = [
    'src/lib/components/AssignSampleBankDialog.svelte',
    'src/lib/components/SampleBankCapacityCard.svelte',
    'src/lib/components/SfsPartitionControls.svelte',
    'src/lib/components/ImportDestinationChooser.svelte',
    'src/lib/components/PackageBatchDestinationChooser.svelte',
    'src/lib/components/SettingsDialog.svelte',
    'src/lib/components/SfzExportDialog.svelte',
    'src/lib/components/ConvertWithMossImportSourceDialog.svelte',
    'src/lib/components/ConvertWithMossStagedHeader.svelte',
    'src/lib/components/ExternalToolsSettingsTab.svelte',
];
const componentDirectory = resolve(process.cwd(), 'src/lib/components');
const dialogComponents = readdirSync(componentDirectory)
    .filter((name) => name.endsWith('.svelte'))
    .map((name) => `src/lib/components/${name}`)
    .filter((path) => source(path).includes('role="dialog"'));
const autocompleteComponents = readdirSync(componentDirectory)
    .filter((name) => name.endsWith('.svelte'))
    .map((name) => `src/lib/components/${name}`)
    .filter((path) => source(path).includes('dialog-autocomplete-list'));

describe('dialog visual contract', () => {
    it('uses shared modal background handling in every modal, including feature dialogs', () => {
        const components = readdirSync(resolve(process.cwd(), 'src'), { recursive: true })
            .map(String)
            .filter((path) => path.endsWith('.svelte'))
            .map((path) => `src/${path}`);
        const modals = components.flatMap((path) =>
            [...source(path).matchAll(/<[^>]+aria-modal="true"[^>]*>/gs)].map(([tag]) => ({ path, tag })),
        );
        expect(modals.length).toBeGreaterThan(30);
        for (const { path, tag } of modals) expect(tag, path).toContain('use:modal');
    });

    it('defines one compact typography scale for dialog content', () => {
        expect(appStyles).toMatch(/--dialog-title-font-size:\s*13px/);
        expect(appStyles).toMatch(/--dialog-body-font-size:\s*11px/);
        expect(appStyles).toMatch(/--dialog-section-font-size:\s*11px/);
        expect(appStyles).toMatch(/--dialog-table-header-font-size:\s*10px/);
        expect(appStyles).toMatch(/--dialog-metadata-font-size:\s*10px/);
        expect(appStyles).toMatch(/\.dialog-shell\s*\{[^}]*font-size:\s*var\(--dialog-body-font-size\)/s);

        const start = appStyles.indexOf('.dialog-shell {');
        const end = appStyles.indexOf('.storage-picker-location {');
        expect(start).toBeGreaterThanOrEqual(0);
        expect(end).toBeGreaterThan(start);
        const sharedDialogStyles = appStyles.slice(start, end);
        expect(sharedDialogStyles).not.toMatch(/font-size:\s*\d+px/);
        for (const path of [
            ...dialogComponents,
            'src/lib/components/SampleBankCapacityCard.svelte',
            'src/lib/components/ServerSettingsTab.svelte',
            'src/lib/components/ExternalToolsSettingsTab.svelte',
            'src/lib/components/ConvertWithMossStagedHeader.svelte',
            'src/lib/components/PackageBatchFilterBar.svelte',
        ]) {
            expect(source(path), path).not.toMatch(/font-size:\s*\d+px/);
        }
    });

    it('uses the shared checkbox geometry in every dialog with checkbox selection', () => {
        expect(appStyles).toMatch(/\.dialog-checkbox\s*\{[^}]*width:\s*14px[^}]*height:\s*14px/s);
        expect(appStyles).toMatch(/\.dialog-checkbox::before\s*\{[^}]*width:\s*4px[^}]*height:\s*7px/s);
        expect(appStyles).not.toContain('.deletion-checkbox');
        for (const path of checkboxDialogs) {
            const component = source(path);
            expect(component, path).toContain('class="dialog-checkbox"');
            expect(component, path).not.toContain('class="deletion-checkbox"');
        }
    });

    it('uses the shared compact segmented-control treatment', () => {
        expect(appStyles).toMatch(
            /\.dialog-segmented-control\s*>\s*button\s*\{[^}]*min-height:\s*27px[^}]*font-size:\s*var\(--dialog-table-header-font-size\)/s,
        );
        expect(appStyles).toMatch(
            /\.dialog-segmented-control\s*>\s*button:focus-visible\s*\{[^}]*outline-offset:\s*-2px/s,
        );
        for (const path of segmentedControls) {
            expect(source(path), path).toContain('dialog-segmented-control');
        }
    });

    it('uses one shared trailing clear control in every custom autocomplete', () => {
        expect(autocompleteComponents.length).toBeGreaterThan(0);
        expect(appStyles).toMatch(/\.dialog-autocomplete-control\s*\{[^}]*position:\s*relative[^}]*min-width:\s*0/s);
        expect(appStyles).toMatch(
            /\.dialog-autocomplete-control\s*>\s*\.dialog-field-control\s*\{[^}]*width:\s*100%[^}]*padding-right:\s*30px/s,
        );
        expect(appStyles).toMatch(
            /\.dialog-autocomplete-clear\s*\{[^}]*position:\s*absolute[^}]*width:\s*25px[^}]*height:\s*24px/s,
        );
        expect(appStyles).toMatch(/\.dialog-autocomplete-clear:focus-visible\s*\{[^}]*outline:/s);

        for (const path of autocompleteComponents) {
            const component = source(path);
            expect(component, path).toContain('dialog-autocomplete-control');
            expect(component, path).toContain('dialog-autocomplete-clear');
        }
    });

    it('keeps dense dialog table headings and metadata on the compact scale', () => {
        const programs = source('src/lib/components/ProgramGenerationDialog.svelte');
        const conversion = source('src/lib/components/ConversionReport.svelte');
        const companions = source('src/lib/components/CompanionDiskDialog.svelte');

        expect(programs).toMatch(
            /\.program-generation-header\s*\{[^}]*font-size:\s*var\(--dialog-table-header-font-size\)/s,
        );
        expect(conversion).toMatch(/\.object-columns\s*\{[^}]*font-size:\s*var\(--dialog-label-font-size\)/s);
        expect(conversion).toMatch(/\.object-row\s*\{[^}]*font-size:\s*var\(--dialog-body-font-size\)/s);
        expect(companions).toMatch(
            /\.companion-disk-content h3\s*\{[^}]*font-size:\s*var\(--dialog-section-font-size\)/s,
        );
    });
});
