/// <reference types="node" />

import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';

import { describe, expect, it } from 'vitest';

const appStyles = readFileSync(resolve(process.cwd(), 'src/app.css'), 'utf8');

function rule(selector: string): string {
    const escaped = selector.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    return appStyles.match(new RegExp(`(?:^|})\\s*(${escaped}\\s*\\{[^}]+\\})`))?.[1] ?? '';
}

function section(start: string, end: string): string {
    return appStyles.slice(appStyles.indexOf(start), appStyles.indexOf(end, appStyles.indexOf(start) + start.length));
}

describe('WorkspaceShell layout contract', () => {
    it('places contributed panes explicitly instead of relying on grid auto-placement', () => {
        const shell = readFileSync(resolve(process.cwd(), 'src/features/workspace/WorkspaceShell.svelte'), 'utf8');
        expect(shell).toMatch(/\.workspace-center\s*\{\s*grid-row: 2;\s*grid-column: 2;/);
        expect(shell).toMatch(/\.sidebar-closed \.workspace-center\s*\{\s*grid-column: 1;/);
        expect(shell).toMatch(/\.workspace-inspector\s*\{\s*grid-row: 2;\s*grid-column: -2;/);
        expect(shell).toMatch(/\.global-controls\s*\{\s*grid-column: 3;/);
        expect(shell).toMatch(/\.workspace-mode-switch\s*\{\s*grid-column: 4;/);
    });
    it('uses one responsive library track for the navigator and workspace tabs', () => {
        const shellRule = rule('.app-shell');
        const headerRule = rule('.app-header');
        const brandRule = rule('.brand');
        const mediumLayout = section('@media (max-width: 1100px)', '@media (max-width: 850px)');
        const compactLayout = section('@media (max-width: 850px)', '@media (prefers-reduced-motion: reduce)');
        const collapsedLabels = section('@media (max-width: 1200px)', '@media (max-width: 720px)');

        expect(shellRule).toContain('--library-column-width: 248px');
        expect(shellRule).toContain('grid-template-columns: var(--library-column-width) minmax(520px, 1fr) 268px');
        expect(headerRule).toContain('grid-template-columns: var(--library-column-width) minmax(0, 1fr) auto auto');
        expect(brandRule).toContain('height: 100%');
        expect(brandRule).toContain('border: 0');
        expect(brandRule).toContain('background: transparent');
        expect(brandRule).not.toMatch(/(?:^|\n)\s*width:/);
        expect(mediumLayout).toContain('--library-column-width: 220px');
        expect(compactLayout).toContain('--library-column-width: 205px');
        expect(collapsedLabels).not.toMatch(/\.brand\s*\{[^}]*(?:^|\n)\s*width:/);
    });

    it('uses one compact section contract throughout the object inspector', () => {
        const headingRule = rule('.panel-heading');
        const headingStackRule = rule('.panel-heading > div');
        const eyebrowRule = rule('.eyebrow');
        const panelTitleRule = rule('.panel-heading h2');
        const inspectorTitleRule = rule('.inspector-title');
        const inspectorTypeRule = rule('.inspector-title span');
        const inspectorNameRule = rule('.inspector-title h3');
        const sectionRule = rule('.inspector-section');
        const sectionHeadingRule = rule('.inspector-section > h4');
        const contentRule = rule('.inspector-content');
        const metadataRowRule = rule('.metadata-list div');
        const metadataLabelRule = rule('.metadata-list dt');
        const metadataValueRule = rule('.metadata-list dd');
        const metadataDividerRule = rule('.metadata-list div:not(:last-child)');
        const relationshipGroupRule = rule('.inspector-relationship-group h5');
        const laterRelationshipGroupRule = rule('.inspector-relationship-group + .inspector-relationship-group');
        const relationshipRowRule = rule('.inspector-relationship-group li');
        const relationshipDividerRule = rule('.inspector-relationship-group li:not(:last-child)');

        expect(appStyles).toContain('--density-metadata-row: 18px');
        expect(appStyles).not.toContain('--inspector-row-divider');
        expect(headingRule).toContain('padding: 0 9px');
        expect(headingStackRule).toContain('display: grid');
        expect(headingStackRule).toContain('gap: 2px');
        expect(eyebrowRule).toContain('line-height: 9px');
        expect(panelTitleRule).toContain('line-height: 14px');
        expect(inspectorTitleRule).toContain('display: grid');
        expect(inspectorTitleRule).toContain('gap: 2px');
        expect(inspectorTitleRule).toContain('margin: 0');
        expect(inspectorTypeRule).toContain('font-size: 10px');
        expect(inspectorTypeRule).toContain('line-height: 12px');
        expect(inspectorNameRule).toContain('line-height: 16px');
        expect(sectionRule).toContain('margin-top: 10px');
        expect(sectionRule).not.toContain('border');
        expect(sectionRule).not.toContain('padding');
        expect(sectionHeadingRule).toContain('font-size: 11px');
        expect(sectionHeadingRule).toContain('line-height: 14px');
        expect(sectionHeadingRule).toContain('margin: 0');
        expect(contentRule).toContain(
            'padding: var(--density-panel-padding) calc(var(--density-panel-padding) + var(--overlay-scrollbar-clearance)) var(--density-panel-padding) 9px',
        );
        expect(metadataRowRule).not.toContain('border-bottom');
        expect(metadataLabelRule).toContain('font-size: 10px');
        expect(metadataValueRule).toContain('font-size: 10px');
        expect(metadataDividerRule).toBe('');
        expect(appStyles).not.toMatch(/\.inspector-relationships\s*\{/);
        expect(relationshipGroupRule).toContain('margin: 0 0 4px');
        expect(relationshipGroupRule).toContain('font-size: 9px');
        expect(laterRelationshipGroupRule).toContain('margin-top: 8px');
        expect(relationshipRowRule).not.toContain('border-bottom');
        expect(relationshipDividerRule).toBe('');
    });
});
