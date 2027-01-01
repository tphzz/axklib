/// <reference types="node" />

import { readdirSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { parse } from 'svelte/compiler';
import { describe, expect, it } from 'vitest';

interface Declaration {
    property: string;
    value: string;
    states: string;
}

function declarations(node: unknown, states = ''): Declaration[] {
    if (!node || typeof node !== 'object') return [];
    const value = node as Record<string, unknown>;
    if (value.type === 'Rule') states = JSON.stringify(value.prelude);
    if (value.type === 'Declaration') return [{ property: String(value.property), value: String(value.value), states }];
    return Object.values(value).flatMap((child) =>
        Array.isArray(child) ? child.flatMap((node) => declarations(node, states)) : declarations(child, states),
    );
}

const sources = readdirSync(resolve('src'), { recursive: true })
    .map(String)
    .filter((path) => /\.(svelte|css)$/.test(path))
    .map((path) => {
        const source = readFileSync(resolve('src', path), 'utf8');
        const ast = parse(path.endsWith('.css') ? `<style>${source}</style>` : source, { modern: true });
        return { path, source, ast, declarations: declarations(ast.css) };
    });
const definitions = new Map(
    sources.flatMap((source) => source.declarations.map((entry) => [entry.property, entry.value])),
);
const app = sources.find((source) => source.path === 'app.css')!.source;

describe('design system contract', () => {
    it('routes all view tabs through TabStrip instead of bespoke tab markup and CSS', () => {
        function tabRoles(node: unknown): number {
            if (!node || typeof node !== 'object') return 0;
            const entry = node as Record<string, unknown>;
            if (entry.type === 'Attribute' && entry.name === 'role')
                return /"(?:data|value)":"(?:tab|tablist)"/.test(JSON.stringify(entry.value)) ? 1 : 0;
            return Object.values(entry).reduce<number>(
                (count, child) =>
                    count +
                    (Array.isArray(child) ? child.reduce((sum, value) => sum + tabRoles(value), 0) : tabRoles(child)),
                0,
            );
        }
        const bespoke = sources
            .filter(({ path }) => !path.startsWith('test/') && path !== 'lib/components/TabStrip.svelte')
            .filter(
                ({ source, ast, declarations }) =>
                    tabRoles(ast) > 0 ||
                    /EditorTabs\.svelte/.test(source) ||
                    declarations.some(({ states }) => /workspace-tabs|editor-tabs|tab-strip/.test(states)),
            )
            .map(({ path }) => path);
        expect(bespoke).toEqual([]);
        for (const path of [
            'StartupShell.svelte',
            'features/devices/a-series/Presentation.svelte',
            'features/devices/tx16w/Presentation.svelte',
            'features/devices/a-series/sample/SampleNavigation.svelte',
            'features/devices/a-series/sample/SampleEditor.svelte',
            'features/devices/a-series/program/ProgramEditor.svelte',
            'features/object-editor/DeviceEditorHost.svelte',
            'features/object-editor/ParameterGroups.svelte',
            'features/dialogs/SourceTabs.svelte',
            'lib/components/ObjectEditor.svelte',
            'lib/components/SettingsDialog.svelte',
        ])
            expect(sources.find((source) => source.path === path)?.source, path).toContain('<TabStrip');
    });

    it('shares the Content tab toolbar boundary without duplicating tab navigation', () => {
        const bar = sources.find(({ path }) => path === 'lib/components/TabBar.svelte');
        expect(bar).toBeDefined();
        expect(bar?.declarations).toContainEqual(
            expect.objectContaining({ property: 'box-shadow', value: 'inset 0 -1px var(--color-border)' }),
        );
        expect(sources.some(({ path }) => path.endsWith('/EditorHeader.svelte'))).toBe(false);
        for (const path of ['features/dialogs/SourceTabs.svelte', 'lib/components/SettingsDialog.svelte']) {
            expect(sources.find((entry) => entry.path === path)?.source, path).toContain('<TabBar context="dialog">');
        }
        for (const path of [
            'features/devices/a-series/sample/SampleEditor.svelte',
            'features/devices/a-series/program/ProgramEditor.svelte',
            'features/object-editor/DeviceEditorHost.svelte',
            'lib/components/ObjectEditor.svelte',
        ]) {
            const source = sources.find((entry) => entry.path === path)?.source;
            expect(source, path).toContain('<TabBar>');
            expect(source, path).not.toContain('EditorHeader');
        }
    });

    it('resolves semantic color and typography names without obsolete aliases', () => {
        const unresolved = sources.flatMap(({ path, declarations }) =>
            declarations.flatMap(({ value }) =>
                [...value.matchAll(/var\((--[\w-]+)/g)]
                    .map((match) => match[1]!)
                    .filter((name) => /^(--color-|--text-|--danger$|--font-size-value$)/.test(name))
                    .filter((name) => !definitions.has(name))
                    .map((name) => `${path}: ${name}`),
            ),
        );
        expect(unresolved).toEqual([]);
        for (const { path, source } of sources) {
            expect(source, path).not.toMatch(/var\(--color-warning\s*,/);
            expect(source, path).not.toMatch(
                /--(?:text-muted|text-secondary|danger|color-bg-panel|color-surface|color-danger-text|color-border-strong|color-border-subtle|font-size-value)\b/,
            );
        }
    });

    it('defines approved contrast and interaction roles once', () => {
        expect(definitions.get('--color-warning')).toBe('#dfbd7b');
        expect(definitions.get('--color-action-text')).toBe('#0b0d0f');
        expect(definitions.get('--color-text-inverse')).toBe('#ffffff');
        expect(definitions.get('--color-danger-surface')).toBe('rgb(151 48 48 / 72%)');
        expect(definitions.get('--color-danger-surface-hover')).toBe('rgb(177 57 57 / 82%)');
        expect(definitions.get('--color-danger-border')).toBe('rgb(222 91 91 / 70%)');
        expect(definitions.get('--color-control-border')).toBe('#3d4448');
        expect(definitions.get('--state-hover-surface')).toBe('var(--color-panel-raised)');
        expect(definitions.get('--state-selected-surface')).toBe('var(--color-selection)');
        expect(definitions.get('--state-active-border')).toBe('rgb(104 151 187 / 68%)');
        expect(definitions.get('--state-focus')).toBe('var(--color-accent)');
        expect(app).toMatch(
            /\.primary-button\s*\{[^}]*color:\s*var\(--color-text-inverse\)[^}]*background:\s*var\(--action-primary-background\)/s,
        );
    });

    it('separates shared command paints from decorative and blue action roles', () => {
        for (const name of [
            '--color-primary-start',
            '--color-primary-end',
            '--color-primary-hover-start',
            '--color-primary-hover-end',
            '--color-primary-border',
            '--color-secondary',
            '--color-secondary-hover',
        ]) {
            const owners = sources.flatMap(({ path, declarations }) =>
                declarations.filter(({ property }) => property === name).map(() => path),
            );
            expect(owners, name).toEqual(['app.css']);
        }
        expect(definitions.get('--action-primary-background')).toBe(
            'linear-gradient(135deg, var(--color-primary-start), var(--color-primary-end))',
        );
        expect(definitions.get('--action-primary-hover-background')).toMatch(
            /^linear-gradient\(\s*135deg,\s*var\(--color-primary-hover-start\),\s*var\(--color-primary-hover-end\)\s*\)$/,
        );
        expect(app).toMatch(
            /\.secondary-button\s*\{[^}]*color:\s*var\(--color-text\)[^}]*background:\s*var\(--color-secondary\)/s,
        );
        expect(app).toMatch(
            /\.secondary-button:hover:not\(:disabled\):not\(\[aria-disabled='true'\]\)\s*\{[^}]*background:\s*var\(--color-secondary-hover\)/s,
        );
        expect(app).toMatch(
            /\.primary-button:hover:not\(:disabled\):not\(\[aria-disabled='true'\]\)\s*\{\s*background:\s*var\(--action-primary-hover-background\);\s*\}/s,
        );
        const localCommandPaints = sources.flatMap(({ path, declarations }) =>
            path === 'app.css' || path.startsWith('test/')
                ? []
                : declarations
                      .filter(
                          ({ property, states }) =>
                              /primary-button|secondary-button/.test(states) &&
                              /^(color|background(?:-color|-image)?|border-color|filter)$/.test(property),
                      )
                      .map(({ property }) => `${path}: ${property}`),
        );
        expect(localCommandPaints).toEqual([]);
        const workspace = sources.find(({ path }) => path.endsWith('/WorkspaceShell.svelte'))!;
        expect(workspace.source).toContain('--workspace-mode-background: rgb(204 120 50 / 24%)');
        expect(workspace.source).toContain('--workspace-mode-text: #f5d8b8');
        expect(workspace.source).toContain('--workspace-mode-background: rgb(88 189 180 / 20%)');
        expect(workspace.source).toContain('--workspace-mode-text: #ccf0ec');
        expect(app).not.toMatch(/\.(?:brand-mark|play-button)\s*\{/);
    });

    it('routes existing focus and active boundary consumers through the state aliases', () => {
        const bypasses = sources.flatMap(({ path, declarations }) =>
            declarations
                .filter(
                    ({ property, value, states }) =>
                        /^(border|outline|box-shadow)/.test(property) &&
                        value.includes('var(--color-accent)') &&
                        [
                            '"name":"focus"',
                            '"name":"focus-visible"',
                            '"name":"focus-within"',
                            '"name":"active"',
                            '"name":"selected"',
                            '"name":"aria-selected"',
                            '"name":"aria-pressed"',
                        ].some((state) => states.includes(state)),
                )
                .map(({ property }) => `${path}: ${property}`),
        );
        expect(bypasses).toEqual([]);
    });

    it('keeps brand and startup tracking at zero without enlarging text', () => {
        expect(app).toMatch(
            /\.brand strong,\s*\.startup-brand strong\s*\{[^}]*font-size:\s*14px[^}]*letter-spacing:\s*0\s*;/s,
        );
        const startup = sources.find((source) => source.path === 'StartupShell.svelte')!.source;
        expect(startup).toMatch(/\.startup-library p\s*\{[^}]*font-size:\s*9px[^}]*letter-spacing:\s*0\s*;/s);
    });

    it('shares compact Autoplay marks and removes independently styled switch copies', () => {
        for (const path of [
            'lib/components/AuditionBar.svelte',
            'features/devices/a-series/sample/SampleTransport.svelte',
            'features/devices/a-series/program/ProgramEditor.svelte',
        ]) {
            expect(sources.find((source) => source.path === path)!.source, path).toContain('class="compact-checkbox"');
        }
        expect(app.includes('.audition-autoplay input')).toBe(false);
        expect(
            sources.find((source) => source.path === 'features/diagnostics/logs.css')!.source.includes('.log-switch >'),
        ).toBe(false);
        expect(
            sources
                .find((source) => source.path === 'features/object-editor/editor.css')!
                .source.includes('.editor-switch'),
        ).toBe(false);
    });
});
