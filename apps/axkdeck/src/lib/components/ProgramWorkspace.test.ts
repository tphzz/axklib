import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';

import { fireEvent, render, screen, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import { convertWithMossContextKey, type ConvertWithMossContext } from '../../features/convert-with-moss/state.svelte';

import type { SamplerObject, SystemProgramContexts } from '../transport';
import type { Program } from '../types';
import ProgramWorkspace from './ProgramWorkspace.svelte';
import { programFormatFixture } from '../../test/programFormatFixture';
import { sampleFormatFixture } from '../../test/sampleFormatFixture';
import ObjectSizeIdentity from './ObjectSizeIdentity.svelte';

const appStyles = readFileSync(resolve(process.cwd(), 'src/app.css'), 'utf8');

function program(programNumber: number, name: string): Program {
    const slot = String(programNumber).padStart(3, '0');
    const object: SamplerObject = {
        key: `program-${slot}`,
        objectType: 'PROG',
        name: slot,
        partitionIndex: 0,
        partitionName: 'Partition 0',
        volumeName: 'Volume',
        categoryName: 'PROG',
        objectEncoding: 'current',
        directoryEntryName: `PROG.${slot}`,
        sfsId: programNumber,
        storedSizeBytes: 128,
        sizeWithDependenciesBytes: null,
        sampleRate: 0,
        rootKey: 0,
        storedFrameCount: 0,
        waveStartFrame: 0,
        waveLengthFrames: 0,
        storageState: 'COMPLETE',
        sampleWidthBytes: 0,
    };
    return { id: object.key, objectId: object.key, slot, programNumber, name, object };
}

function programWithDependencies(programNumber: number, name: string, sizeWithDependenciesBytes: number): Program {
    const result = program(programNumber, name);
    return { ...result, object: { ...result.object, sizeWithDependenciesBytes } };
}

const system2 = {
    fileKind: 'SYSTEM2' as const,
    availability: 'AVAILABLE' as const,
    storageRevision: 0 as const,
    savedProgramMode: 'SINGLE' as const,
    basicReceive: { port: 'A' as const, channel: 1, display: 'A01' },
    omni: false,
    programChangeEnabled: true,
    parts: [
        {
            partNumber: 1,
            partLabel: 'A01',
            midi: { port: 'A' as const, channel: 1, display: 'A01' },
            programNumber: 3,
            master: true,
        },
        {
            partNumber: 2,
            partLabel: 'A02',
            midi: { port: 'A' as const, channel: 2, display: 'A02' },
            programNumber: 3,
            master: false,
        },
        {
            partNumber: 17,
            partLabel: 'B01',
            midi: { port: 'B' as const, channel: 1, display: 'B01' },
            programNumber: 9,
            master: false,
        },
    ],
};

const a3000 = {
    fileKind: 'SYSTEM' as const,
    availability: 'AVAILABLE' as const,
    storageRevision: 0 as const,
    basicReceive: { port: 'A' as const, channel: 16, display: '16' },
    omni: true,
    programChangeEnabled: false,
};

const contexts: SystemProgramContexts = {
    partitionIndex: 0,
    files: [a3000, system2],
    message: '',
};

const baseProps = {
    programs: [program(3, 'Bass')],
    contexts,
    contextsLoading: false,
    contextsError: '',
    presentation: 'multi' as const,
    selectedPartNumber: null,
    activeObjectId: '',
    query: '',
    onquerychange: vi.fn(),
    onpresentationchange: vi.fn(),
    onprogramselect: vi.fn(),
    onpartselect: vi.fn(),
};

describe('ProgramWorkspace', () => {
    it('keeps mixed Program, Sample and Bank badges independent through selection changes', async () => {
        const selected = program(3, 'Program');
        selected.object.programFormat = programFormatFixture();
        const view = render(ObjectSizeIdentity, { name: selected.name, object: selected.object });
        expect(view.getByText('a3k')).toBeTruthy();
        const sample = {
            ...selected.object,
            key: 'sample',
            objectType: 'SBNK',
            programFormat: null,
            sampleFormat: sampleFormatFixture().sampleFormat,
        };
        await view.rerender({ name: 'Sample', object: sample });
        expect(view.queryByText('a3k')).toBeNull();
        expect(view.getByText('a4k/a5k')).toBeTruthy();
        await view.rerender({
            name: 'Bank',
            object: {
                ...sample,
                key: 'bank',
                objectType: 'SBAC',
                sampleFormat: sampleFormatFixture('A3000_188').sampleFormat,
            },
        });
        expect(view.queryByText('a4k/a5k')).toBeNull();
        expect(view.getByText('a3k')).toBeTruthy();
        await view.rerender({ name: selected.name, object: selected.object });
        expect(view.getByText('a3k')).toBeTruthy();
    });

    it('does not offer a conversion command for unknown or structurally invalid Program storage', async () => {
        for (const format of [
            { ...programFormatFixture(), format: 'UNKNOWN' as const, structurallyValid: false },
            { ...programFormatFixture(), structurallyValid: false },
        ]) {
            const selected = program(3, 'Unknown');
            selected.object.programFormat = format;
            const convert = vi.fn();
            const view = render(ProgramWorkspace, {
                ...baseProps,
                programs: [selected],
                presentation: 'single',
                onconvertprogram: convert,
            });
            await fireEvent.keyDown(view.getByText('Unknown').closest('button')!, { key: 'F10', shiftKey: true });
            expect(view.queryByRole('menuitem', { name: /Convert/ })).toBeNull();
            expect(convert).not.toHaveBeenCalled();
            view.unmount();
        }
    });

    it('replaces known, unknown and current badges without borrowing the System format', async () => {
        const selected = program(3, 'Bass');
        selected.object.programFormat = programFormatFixture();
        const unknown = {
            ...selected,
            object: {
                ...selected.object,
                programFormat: {
                    ...programFormatFixture(),
                    format: 'UNKNOWN' as const,
                    structurallyValid: false,
                    headerRevision: 3,
                    logicalSize: null,
                    storedAssignmentCount: null,
                    assignmentCapacity: null,
                    parameterTailBytes: null,
                },
            },
        };
        const current = { ...selected, object: { ...selected.object, programFormat: programFormatFixture(true) } };
        for (const presentation of ['single', 'multi'] as const) {
            const view = render(ProgramWorkspace, { ...baseProps, programs: [selected], presentation });
            const count = presentation === 'single' ? 1 : 2;
            expect(view.getAllByText('a3k')).toHaveLength(count);
            await view.rerender({ ...baseProps, programs: [unknown], presentation });
            expect(view.queryByText('a3k')).toBeNull();
            expect(view.queryByText('a4k/a5k')).toBeNull();
            expect(view.getAllByText('?')).toHaveLength(count);
            await view.rerender({ ...baseProps, programs: [current], presentation });
            expect(view.queryByText('?')).toBeNull();
            expect(view.getAllByText('a4k/a5k')).toHaveLength(count);
            view.unmount();
        }
    });

    it('retains duplicate Single rows without arbitrarily resolving a Multi slot', async () => {
        const first = program(3, 'First');
        first.object.programFormat = programFormatFixture();
        const second = { ...program(3, 'Second'), id: 'duplicate', objectId: 'duplicate' };
        const onpartselect = vi.fn();
        const view = render(ProgramWorkspace, { ...baseProps, programs: [first], onpartselect });
        expect(view.getAllByText('a3k')).toHaveLength(2);
        await view.rerender({ ...baseProps, programs: [first, second], onpartselect });
        expect(view.queryByText('a3k')).toBeNull();
        const row = view.getByRole('button', { name: /Part A01.*Ambiguous Program slot/ });
        await fireEvent.click(row);
        expect(onpartselect).toHaveBeenCalledWith(system2.parts[0], null);
        await view.rerender({ ...baseProps, programs: [first, second], presentation: 'single' });
        expect(view.getByText('First')).toBeTruthy();
        expect(view.getByText('Second')).toBeTruthy();
        await view.rerender({ ...baseProps, programs: [first] });
        expect(view.getAllByText('a3k')).toHaveLength(2);
    });
    it('shows the Program format in Single and resolved Multi rows, with explicit conversion in Single', async () => {
        const selected = program(3, 'Bass');
        selected.object.programFormat = programFormatFixture();
        const convert = vi.fn();
        const view = render(ProgramWorkspace, {
            ...baseProps,
            programs: [selected],
            presentation: 'single',
            onconvertprogram: convert,
        });
        expect(view.getByText('a3k')).toBeTruthy();
        const row = view.getByText('Bass').closest('button')!;
        await fireEvent.keyDown(row, { key: 'F10', shiftKey: true });
        await fireEvent.click(view.getByRole('menuitem', { name: 'Convert to a4k/a5k program format...' }));
        expect(convert).toHaveBeenCalledWith(selected);
        await view.rerender({ ...baseProps, programs: [selected], presentation: 'multi' });
        expect(view.getAllByText('a3k')).toHaveLength(system2.parts.filter((part) => part.programNumber === 3).length);
    });
    it('keeps presentation controls compact and moves saved System File details into the title popover', async () => {
        const onpresentationchange = vi.fn();
        render(ProgramWorkspace, { props: { ...baseProps, presentation: 'single', onpresentationchange } });

        const single = screen.getByRole('button', { name: 'Single Program view' });
        const multi = screen.getByRole('button', { name: 'Multi Part view' });
        expect(single.getAttribute('aria-pressed')).toBe('true');
        expect(single.querySelector('[data-icon="program-single"]')).toBeTruthy();
        expect(multi.querySelector('[data-icon="program-multi"]')).toBeTruthy();
        expect(screen.queryByText(/SYSTEM2 · A4000\/A5000 · Basic Rch A01/)).toBeNull();

        const details = screen.getByRole('button', { name: 'Saved System File details' });
        expect(details.getAttribute('aria-expanded')).toBe('false');
        expect(details.closest('.collection-title')).toBeTruthy();
        await fireEvent.mouseEnter(details.closest('.program-system-info')!);
        const popover = screen.getByRole('dialog', { name: 'Saved System File details' });
        expect(details.getAttribute('aria-expanded')).toBe('true');
        expect(within(popover).getByText('SYSTEM')).toBeTruthy();
        expect(within(popover).getByText('SYSTEM2')).toBeTruthy();
        expect(within(popover).getByText('A4000/A5000')).toBeTruthy();
        expect(within(popover).getByText('A01')).toBeTruthy();
        expect(within(popover).getByText('Single')).toBeTruthy();
        await fireEvent.mouseLeave(details.closest('.program-system-info')!);
        expect(screen.queryByRole('dialog', { name: 'Saved System File details' })).toBeNull();
        await fireEvent.focus(details);
        expect(screen.getByRole('dialog', { name: 'Saved System File details' })).toBeTruthy();
        await fireEvent.blur(details);
        expect(screen.queryByRole('dialog', { name: 'Saved System File details' })).toBeNull();

        await fireEvent.click(multi);
        expect(onpresentationchange).toHaveBeenCalledWith('multi');
    });

    it('pins the System File popover on click and closes it with Escape or an outside click', async () => {
        render(ProgramWorkspace, { props: baseProps });

        const details = screen.getByRole('button', { name: 'Saved System File details' });
        await fireEvent.click(details);
        expect(screen.getByRole('dialog', { name: 'Saved System File details' })).toBeTruthy();
        await fireEvent.mouseLeave(details.closest('.program-system-info')!);
        expect(screen.getByRole('dialog', { name: 'Saved System File details' })).toBeTruthy();

        await fireEvent.keyDown(window, { key: 'Escape' });
        expect(screen.queryByRole('dialog', { name: 'Saved System File details' })).toBeNull();
        expect(document.activeElement).toBe(details);

        await fireEvent.click(details);
        await fireEvent.click(document.body);
        expect(screen.queryByRole('dialog', { name: 'Saved System File details' })).toBeNull();
    });

    it('renders compact Part, Program, and Role columns without duplicating the fixed MIDI address', async () => {
        const onpartselect = vi.fn();
        render(ProgramWorkspace, { props: { ...baseProps, onpartselect } });

        expect(screen.queryByText('Saved System File mode: Single')).toBeNull();
        expect(screen.queryByText(/Multi Part routing is authoritative/)).toBeNull();
        const table = screen.getByRole('region', { name: 'Multi Part assignments' });
        for (const heading of ['Part', 'Program', 'Role']) expect(within(table).getByText(heading)).toBeTruthy();
        expect(within(table).queryByText('MIDI')).toBeNull();
        const a01 = screen.getByRole('button', { name: 'Part A01, 003: Bass, Master' });
        expect(a01.textContent?.replace(/\s+/g, ' ').trim()).toBe('A01 003: Bass Master');
        expect(screen.getByRole('button', { name: 'Part B01, 009: Pgm 009' })).toBeTruthy();

        await fireEvent.click(screen.getByRole('button', { name: /Part B01/ }));
        expect(onpartselect).toHaveBeenCalledWith(system2.parts[2], null);
    });

    it('uses direct one-based SYSTEM2 Program numbers without shifting the selected Program', async () => {
        const assignedProgram = program(1, 'Strings1');
        const directPart = { ...system2.parts[0], programNumber: 1 };
        const directContexts: SystemProgramContexts = {
            ...contexts,
            files: [a3000, { ...system2, parts: [directPart] }],
        };
        const onpartselect = vi.fn();
        render(ProgramWorkspace, {
            props: { ...baseProps, programs: [assignedProgram], contexts: directContexts, onpartselect },
        });

        const a01 = screen.getByRole('button', { name: 'Part A01, 001: Strings1, Master' });
        await fireEvent.click(a01);

        expect(onpartselect).toHaveBeenCalledWith(directPart, assignedProgram);
    });

    it('uses the shared list cursor keys across the Multi Part table', async () => {
        const onpartselect = vi.fn();
        render(ProgramWorkspace, { props: { ...baseProps, onpartselect } });

        const a01 = screen.getByRole('button', { name: /Part A01/ });
        const list = a01.closest<HTMLElement>('[data-navigation-list]')!;
        Object.defineProperty(list, 'clientHeight', { configurable: true, value: 90 });
        Object.defineProperty(a01, 'offsetHeight', { configurable: true, value: 30 });
        a01.focus();

        await fireEvent.keyDown(a01, { key: 'ArrowDown' });
        expect(onpartselect).toHaveBeenLastCalledWith(system2.parts[1], program(3, 'Bass'));
        expect(document.activeElement).toBe(screen.getByRole('button', { name: /Part A02/ }));

        await fireEvent.keyDown(document.activeElement!, { key: 'End' });
        expect(onpartselect).toHaveBeenLastCalledWith(system2.parts[2], null);
        expect(document.activeElement).toBe(screen.getByRole('button', { name: /Part B01/ }));

        await fireEvent.keyDown(document.activeElement!, { key: 'Home' });
        expect(onpartselect).toHaveBeenLastCalledWith(system2.parts[0], program(3, 'Bass'));
        expect(document.activeElement).toBe(a01);

        await fireEvent.keyDown(a01, { key: 'PageDown' });
        expect(onpartselect).toHaveBeenLastCalledWith(system2.parts[2], null);
        expect(document.activeElement).toBe(screen.getByRole('button', { name: /Part B01/ }));
    });

    it('navigates only the Multi Parts retained by search', async () => {
        const onpartselect = vi.fn();
        render(ProgramWorkspace, { props: { ...baseProps, query: '01', onpartselect } });

        expect(screen.queryByRole('button', { name: /Part A02/ })).toBeNull();
        const a01 = screen.getByRole('button', { name: /Part A01/ });
        a01.focus();
        await fireEvent.keyDown(a01, { key: 'ArrowDown' });

        expect(onpartselect).toHaveBeenLastCalledWith(system2.parts[2], null);
        expect(document.activeElement).toBe(screen.getByRole('button', { name: /Part B01/ }));
    });

    it('matches the established Program list typography and density', () => {
        const rowRule = appStyles.match(/\.program-multi-table > button\s*\{[^}]+\}/)?.[0];
        const programRule = appStyles.match(/\.program-multi-program\s*\{[^}]+\}/)?.[0];
        const metadataRule = appStyles.match(
            /\.program-multi-part,\s*\.program-multi-program-slot,\s*\.program-multi-role\s*\{[^}]+\}/,
        )?.[0];
        const programNameRule = appStyles.match(/\.program-multi-program strong\s*\{[^}]+\}/)?.[0];

        expect(rowRule).toContain('min-height: var(--density-row)');
        expect(rowRule).toContain('padding: 2px 7px');
        expect(programRule).toContain('grid-template-columns: max-content minmax(0, 1fr)');
        expect(programRule).toContain('column-gap: 5px');
        expect(programNameRule).toContain('font-size: 10px');
        expect(metadataRule).toContain('font-size: 8.5px');
    });

    it('renders the active Single Program list with the shared compact two-line identity', () => {
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                programs: [programWithDependencies(1, 'REZO LD', 44 * 1024)],
                presentation: 'single',
            },
        });

        const row = screen.getByRole('button', { name: /001.*REZO LD/ });
        expect(row.querySelector('.collection-row-slot')?.textContent).toBe('001');
        expect(row.querySelector('.collection-row-identity strong')?.textContent).toBe('REZO LD');
        expect(row.querySelector('.collection-row-identity small')?.textContent).toBe('128 B · 44 KiB incl. deps.');
        expect(row.children).toHaveLength(2);
        expect(row.closest('.compact-collection-list')).not.toBeNull();
    });

    it('tracks the clicked part independently when two parts use the same Program', () => {
        render(ProgramWorkspace, { props: { ...baseProps, selectedPartNumber: 2 } });

        expect(screen.getByRole('button', { name: /Part A01/ }).getAttribute('aria-pressed')).toBe('false');
        expect(screen.getByRole('button', { name: /Part A02/ }).getAttribute('aria-pressed')).toBe('true');
    });

    it('keeps a valid SYSTEM2 usable and exposes an invalid SYSTEM only in the popover', async () => {
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                contexts: {
                    partitionIndex: 0,
                    files: [{ fileKind: 'SYSTEM', availability: 'INVALID', message: 'SYSTEM is malformed.' }, system2],
                    message: '',
                },
            },
        });
        expect(screen.getAllByRole('button', { name: /003: Bass/ })).toHaveLength(2);
        expect(screen.queryByText('SYSTEM is malformed.')).toBeNull();
        await fireEvent.click(screen.getByRole('button', { name: 'Saved System File details' }));
        expect(screen.getByText('SYSTEM is malformed.')).toBeTruthy();
    });

    it('explains that an A3000 SYSTEM context cannot provide Multi assignments', () => {
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                contexts: {
                    partitionIndex: 0,
                    files: [
                        a3000,
                        {
                            fileKind: 'SYSTEM2',
                            availability: 'NOT_PRESENT',
                            message: 'No saved SYSTEM2 file exists for partition 0.',
                        },
                    ],
                    message: '',
                },
            },
        });
        expect(
            screen.getByText(
                'A3000 SYSTEM stores receive settings, but it does not contain Program Mode or Multi Part assignments.',
            ),
        ).toBeTruthy();
    });

    it('reports an invalid SYSTEM2 instead of treating the A3000 context as a Multi source', () => {
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                contexts: {
                    partitionIndex: 0,
                    files: [a3000, { fileKind: 'SYSTEM2', availability: 'INVALID', message: 'SYSTEM2 is malformed.' }],
                    message: '',
                },
            },
        });
        expect(screen.getByText('SYSTEM2 is malformed.')).toBeTruthy();
        expect(screen.queryByText(/A3000 SYSTEM stores receive settings/)).toBeNull();
    });

    it('shows the collection-level unsupported-media explanation when no contexts exist', () => {
        const message = 'System File decoding is not supported for this media format.';
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                contexts: { partitionIndex: 0, files: [], message },
            },
        });
        expect(screen.getByText(message)).toBeTruthy();
    });

    it('orders cleanup before generation in Single view and hides both in Multi view', async () => {
        const cleanup = vi.fn();
        const generate = vi.fn();
        const rendered = render(ProgramWorkspace, {
            props: {
                ...baseProps,
                presentation: 'single',
                programAssignmentCleanupAvailable: true,
                onprogramassignmentcleanup: cleanup,
                programGenerationAvailable: true,
                onprogramgeneration: generate,
            },
        });
        const actions = screen
            .getAllByRole('button')
            .filter((button) =>
                ['Clean unresolved Program assignments', 'Generate Programs'].includes(
                    button.getAttribute('aria-label') ?? '',
                ),
            );
        expect(actions.map((button) => button.getAttribute('aria-label'))).toEqual([
            'Clean unresolved Program assignments',
            'Generate Programs',
        ]);
        expect(actions[0]?.textContent).not.toContain('Clean unresolved Program assignments');
        expect(actions[1]?.textContent).not.toContain('Generate Programs');
        await fireEvent.click(actions[0]!);
        await fireEvent.click(actions[1]!);
        expect(cleanup).toHaveBeenCalledOnce();
        expect(generate).toHaveBeenCalledOnce();

        await rendered.rerender({
            ...baseProps,
            presentation: 'multi',
            programAssignmentCleanupAvailable: true,
            programGenerationAvailable: true,
        });
        expect(screen.queryByRole('button', { name: 'Clean unresolved Program assignments' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'Generate Programs' })).toBeNull();
    });

    it('invokes ConvertWithMoss export from a Program context menu before closing', async () => {
        const sfz = { id: 'sfz', label: 'SFZ (.sfz)', group: 'Software & Open' };
        const startObjectExport = vi.fn();
        const cwmContext: ConvertWithMossContext = {
            state: {
                importGroups: [],
                exportGroups: [{ group: 'Software & Open', formats: [sfz] }],
            } as unknown as ConvertWithMossContext['state'],
            isDesktop: true,
            transport: {} as ConvertWithMossContext['transport'],
            startImport: vi.fn(),
            startTreeExport: vi.fn(),
            startObjectExport,
        };
        const selected = program(3, 'Bass');
        render(ProgramWorkspace, {
            props: {
                ...baseProps,
                programs: [selected],
                presentation: 'single',
                packageExportAvailable: true,
            },
            context: new Map([[convertWithMossContextKey, cwmContext]]),
        });

        const row = screen.getByText('Bass').closest('button')!;
        await fireEvent.contextMenu(row);
        await fireEvent.mouseEnter(screen.getByRole('menuitem', { name: 'Export' }));
        await fireEvent.mouseEnter(await screen.findByRole('menuitem', { name: 'Export via ConvertWithMoss' }));
        await fireEvent.mouseEnter(await screen.findByRole('menuitem', { name: 'Software & Open' }));
        await fireEvent.click(await screen.findByRole('menuitem', { name: /SFZ/ }));

        expect(startObjectExport).toHaveBeenCalledExactlyOnceWith(sfz, [
            expect.objectContaining({ objectId: selected.objectId, name: 'Bass' }),
        ]);
        expect(screen.queryByRole('menu')).toBeNull();
    });

    it('renders Play/Stop buttons on Single Program rows and Multi Part rows', async () => {
        const onplayprogram = vi.fn();
        const onstop = vi.fn();
        const playable = program(3, 'Bass');
        const unplayable = program(4, 'Silent');

        const view = render(ProgramWorkspace, {
            props: {
                ...baseProps,
                programs: [playable, unplayable],
                presentation: 'single',
                auditionableProgramIds: new Set([playable.objectId]),
                playingProgramId: '',
                onplayprogram,
                onstop,
            },
        });

        const playBtn = screen.getByRole('button', { name: 'Play Bass' }) as HTMLButtonElement;
        expect(playBtn.disabled).toBe(false);
        const disabledBtn = screen.getByRole('button', { name: 'Silent cannot be auditioned' }) as HTMLButtonElement;
        expect(disabledBtn.disabled).toBe(true);

        await fireEvent.click(playBtn);
        expect(onplayprogram).toHaveBeenCalledWith(playable);

        await view.rerender({
            ...baseProps,
            programs: [playable, unplayable],
            presentation: 'single',
            auditionableProgramIds: new Set([playable.objectId]),
            playingProgramId: playable.objectId,
            onplayprogram,
            onstop,
        });
        await fireEvent.click(screen.getByRole('button', { name: 'Stop Bass' }));
        expect(onstop).toHaveBeenCalledOnce();

        await view.rerender({
            ...baseProps,
            programs: [playable],
            contexts,
            presentation: 'multi',
            auditionableProgramIds: new Set([playable.objectId]),
            playingProgramId: '',
            onplayprogram,
            onstop,
        });
        const multiPlayButtons = screen.getAllByRole('button', { name: 'Play Bass' });
        expect(multiPlayButtons.length).toBeGreaterThanOrEqual(1);
        await fireEvent.click(multiPlayButtons[0]!);
        expect(onplayprogram).toHaveBeenCalledTimes(2);
    });
});
