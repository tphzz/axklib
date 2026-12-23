/// <reference types="node" />

import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';

import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';

import type { SampleFormatMetadata } from '../objectEditing';
import AssignSampleBankDialog from './AssignSampleBankDialog.svelte';

const appStyles = readFileSync(resolve(process.cwd(), 'src/app.css'), 'utf8');
const dialogSource = readFileSync(resolve(process.cwd(), 'src/lib/components/AssignSampleBankDialog.svelte'), 'utf8');

const nativeFormat: SampleFormatMetadata = {
    format: 'A3000_188',
    structurallyValid: true,
    headerRevision: 2,
    parameterBytes: 188,
    olderBodyBytes: 300,
    laterBodyBytes: 0,
    extensionDiffersFromPrefixDefaults: null,
    requiresA5000: false,
    parameterIssues: [],
    diagnostics: [],
};

const options = [
    {
        objectId: 'bank-2',
        name: 'Bank 2',
        memberCount: 12,
        selectedMemberCount: 1,
        movedSampleCount: 2,
        reassignedSampleCount: 1,
        finalMemberCount: 14,
        sampleFormat: nativeFormat,
    },
    {
        objectId: 'bank-10',
        name: 'Bank 10',
        memberCount: 127,
        selectedMemberCount: 0,
        movedSampleCount: 3,
        reassignedSampleCount: 0,
        finalMemberCount: 130,
    },
    {
        objectId: 'bank-current',
        name: 'Current Bank',
        memberCount: 3,
        selectedMemberCount: 3,
        movedSampleCount: 0,
        reassignedSampleCount: 0,
        finalMemberCount: 3,
    },
];

async function chooseExisting(): Promise<void> {
    await fireEvent.click(screen.getByRole('button', { name: 'Existing' }));
}

describe('AssignSampleBankDialog', () => {
    it.each([
        { initialSampleFormat: 'A3000_188' as const, label: 'a3k' },
        { initialSampleFormat: 'A4000_A5000_224' as const, label: 'a4k/a5k' },
    ])('submits the initial $label format with A3k first', async ({ initialSampleFormat, label }) => {
        const onsubmit = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 1,
                assignedSampleCount: 0,
                initialSampleFormat,
                options: [],
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit,
            },
        });

        const choices = screen
            .getAllByRole('button')
            .filter((button) => /^(a3k|a4k\/a5k)$/.test(button.textContent?.trim() ?? ''));
        expect(choices.map((choice) => choice.textContent?.trim())).toEqual(['a3k', 'a4k/a5k']);
        expect(screen.getByRole('button', { name: label }).getAttribute('aria-pressed')).toBe('true');
        expect(screen.getByRole('button', { name: label }).closest('.dialog-segmented-control')).not.toBeNull();
        await fireEvent.input(screen.getByRole('textbox', { name: 'Sample Bank name' }), {
            target: { value: 'New Bank' },
        });
        await fireEvent.click(screen.getByRole('button', { name: 'Assign to Sample Bank' }));

        expect(onsubmit).toHaveBeenCalledWith({ mode: 'new', name: 'New Bank', sampleFormat: initialSampleFormat });
    });

    it('retains a format override across target mode changes and leaves an existing bank unchanged', async () => {
        const onsubmit = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit,
            },
        });

        await fireEvent.input(screen.getByRole('textbox', { name: 'Sample Bank name' }), {
            target: { value: 'New Bank' },
        });
        await fireEvent.click(screen.getByRole('button', { name: 'a4k/a5k' }));
        await chooseExisting();
        expect(screen.queryByRole('button', { name: 'a3k' })).toBeNull();
        expect(screen.queryByRole('button', { name: 'a4k/a5k' })).toBeNull();
        await fireEvent.input(screen.getByRole('combobox', { name: 'Sample Bank' }), {
            target: { value: 'Bank 2' },
        });
        await fireEvent.click(screen.getByRole('option', { name: /Bank 2.*12 members/ }));
        expect(screen.getByLabelText(/a3k: stored 188-byte parameter block/)).toBeTruthy();
        expect(screen.queryByRole('button', { name: /convert/i })).toBeNull();
        await fireEvent.click(screen.getByRole('button', { name: 'Assign to Sample Bank' }));
        expect(onsubmit).toHaveBeenLastCalledWith({ mode: 'existing', bankObjectId: 'bank-2' });

        await fireEvent.click(screen.getByRole('button', { name: 'New' }));
        expect(screen.getByRole('button', { name: 'a4k/a5k' }).getAttribute('aria-pressed')).toBe('true');
        await fireEvent.click(screen.getByRole('button', { name: 'Assign to Sample Bank' }));
        expect(onsubmit).toHaveBeenLastCalledWith({ mode: 'new', name: 'New Bank', sampleFormat: 'A4000_A5000_224' });
    });

    it.each([
        { busy: true, blockers: [] },
        { busy: false, blockers: [{ sampleName: 'Direct Sample', programName: '001: Lead' }] },
    ])('disables both format choices while the operation is unavailable ($busy, $blockers)', ({ busy, blockers }) => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 1,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers,
                busy,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        expect((screen.getByRole('button', { name: 'a3k' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('button', { name: 'a4k/a5k' }) as HTMLButtonElement).disabled).toBe(true);
    });

    it('defaults to New, preserves both drafts across mode changes, and submits a tagged target', async () => {
        const onsubmit = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 2,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit,
            },
        });

        const mode = screen.getByRole('group', { name: 'Sample Bank target' });
        expect(mode.classList).toContain('dialog-segmented-control');
        expect(screen.getByRole('button', { name: 'New' }).getAttribute('aria-pressed')).toBe('true');
        const name = screen.getByRole('textbox', { name: 'Sample Bank name' }) as HTMLInputElement;
        await waitFor(() => expect(document.activeElement).toBe(name));
        expect(screen.getByRole('status').textContent).toContain('2 selected Samples will move');

        await fireEvent.input(name, { target: { value: 'Bank 2' } });
        expect(screen.getByRole('status').textContent).toBe('Sample Bank already exists: Bank 2');
        await fireEvent.input(name, { target: { value: 'Layered' } });

        await chooseExisting();
        const existing = screen.getByRole('combobox', { name: 'Sample Bank' });
        expect(existing.getAttribute('aria-expanded')).toBe('false');
        await fireEvent.input(existing, { target: { value: 'Bank 2' } });
        await fireEvent.click(screen.getByRole('option', { name: /Bank 2.*12 members/ }));

        await fireEvent.click(screen.getByRole('button', { name: 'New' }));
        expect((screen.getByRole('textbox', { name: 'Sample Bank name' }) as HTMLInputElement).value).toBe('Layered');
        await fireEvent.click(screen.getByRole('button', { name: 'Assign to Sample Bank' }));
        expect(onsubmit).toHaveBeenCalledWith({ mode: 'new', name: 'Layered', sampleFormat: 'A3000_188' });
    });

    it('disables Existing when the volume has no Sample Banks', () => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 1,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options: [],
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        expect((screen.getByRole('button', { name: 'Existing' }) as HTMLButtonElement).disabled).toBe(true);
        expect(screen.getByRole('button', { name: 'New' }).getAttribute('aria-pressed')).toBe('true');
    });

    it('searches existing banks, explains the move, and submits the exact bank', async () => {
        const onsubmit = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit,
            },
        });

        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' });
        const status = screen.getByRole('status');
        await waitFor(() => expect(document.activeElement).toBe(input));
        expect(input.classList).toContain('dialog-field-control');
        expect(input.getAttribute('aria-expanded')).toBe('false');
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();
        expect(status.textContent).toBe('No Sample Bank selected');

        await fireEvent.click(input);
        expect(input.getAttribute('aria-expanded')).toBe('true');
        expect(screen.getByRole('dialog', { name: 'Assign to Sample Bank' }).classList).toContain(
            'dialog-popovers-visible',
        );

        const listbox = screen.getByRole('listbox', { name: 'Sample Banks' });
        const unfilteredOption = screen.getByRole('option', { name: /Bank 2.*12 members/ });
        expect(listbox.classList).toContain('dialog-autocomplete-list');
        expect(unfilteredOption.classList).toContain('dialog-autocomplete-option');

        const optionRule = appStyles.match(/\.dialog-autocomplete-option\s*\{[^}]+\}/)?.[0];
        const popupRule = dialogSource.match(/\.sample-bank-options\s*\{[^}]+\}/)?.[0];
        const localOptionRule = dialogSource.match(
            /\.sample-bank-options\s+:global\(\.dialog-autocomplete-option\)\s*\{[^}]+\}/,
        )?.[0];
        if (!optionRule || !popupRule || !localOptionRule) throw new Error('Autocomplete visual rules are missing');
        expect(popupRule).toContain('position: absolute');
        expect(localOptionRule).not.toMatch(/min-height|padding-top|padding-bottom/);

        const style = document.createElement('style');
        style.textContent = optionRule.replaceAll('var(--dialog-control-font-size)', '11px');
        document.head.append(style);

        const optionStyle = getComputedStyle(unfilteredOption);
        expect(optionStyle.minHeight).toBe('28px');
        expect(optionStyle.paddingTop).toBe('0px');
        expect(optionStyle.paddingBottom).toBe('0px');
        expect(optionStyle.fontSize).toBe('11px');
        style.remove();

        await fireEvent.input(input, { target: { value: 'bank 2' } });
        const option = screen.getByRole('option', { name: /Bank 2.*12 members/ });
        expect(option.classList).toContain('dialog-autocomplete-option');
        await fireEvent.click(option);
        expect(input.getAttribute('aria-expanded')).toBe('false');
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();

        expect(screen.getByRole('status')).toBe(status);
        expect(status.textContent).toBe('1 already here · 1 moved from another bank · 1 linked · 14 of 127 members');
        const warningSegment = Array.from(status.querySelectorAll('span')).find(
            (segment) => segment.textContent?.trim() === '· 1 moved from another bank',
        );
        expect(warningSegment?.classList).toContain('dialog-warning');

        const statusRule = dialogSource.match(/\.assignment-status\s*\{[^}]+\}/)?.[0];
        if (!statusRule) throw new Error('Assignment status visual rule is missing');
        expect(statusRule).toContain('height: 16px');
        expect(statusRule).toContain('overflow: hidden');
        expect(statusRule).toContain('text-overflow: ellipsis');
        expect(statusRule).toContain('white-space: nowrap');

        await fireEvent.click(input);
        await fireEvent.pointerDown(screen.getByRole('button', { name: 'Cancel' }));
        expect((input as HTMLInputElement).value).toBe('Bank 2');
        expect(input.getAttribute('aria-expanded')).toBe('false');
        expect(status.textContent).toContain('14 of 127 members');

        await fireEvent.click(screen.getByRole('button', { name: 'Assign to Sample Bank' }));
        expect(onsubmit).toHaveBeenCalledWith({ mode: 'existing', bankObjectId: 'bank-2' });
    });

    it('does not open on focus and supports explicit keyboard opening and dismissal', async () => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 1,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' });
        await waitFor(() => expect(document.activeElement).toBe(input));
        await fireEvent.blur(input);
        await fireEvent.focus(input);
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();

        await fireEvent.keyDown(input, { key: 'ArrowDown' });
        expect(screen.getByRole('listbox', { name: 'Sample Banks' })).toBeTruthy();
        expect(input.getAttribute('aria-activedescendant')).toBe('sample-bank-option-bank-2');

        await fireEvent.keyDown(input, { key: 'Escape' });
        expect(input.getAttribute('aria-expanded')).toBe('false');
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();
    });

    it('clears the query and selected bank in one click, then reopens all options', async () => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' }) as HTMLInputElement;
        const status = screen.getByRole('status');
        expect(screen.queryByRole('button', { name: 'Clear Sample Bank' })).toBeNull();

        await fireEvent.input(input, { target: { value: 'Bank 2' } });
        const clear = screen.getByRole('button', { name: 'Clear Sample Bank' });
        expect(clear.classList).toContain('dialog-autocomplete-clear');
        await fireEvent.click(screen.getByRole('option', { name: /Bank 2.*12 members/ }));
        expect(screen.getByRole('status')).toBe(status);
        expect(status.textContent).toContain('14 of 127 members');
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            false,
        );

        await fireEvent.click(clear);

        expect(input.value).toBe('');
        expect(screen.queryByRole('button', { name: 'Clear Sample Bank' })).toBeNull();
        expect(screen.getByRole('status')).toBe(status);
        expect(status.textContent).toBe('No Sample Bank selected');
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            true,
        );
        await waitFor(() => expect(document.activeElement).toBe(input));
        expect(input.getAttribute('aria-expanded')).toBe('true');
        const listbox = screen.getByRole('listbox', { name: 'Sample Banks' });
        expect(within(listbox).getAllByRole('option')).toHaveLength(3);

        await fireEvent.pointerDown(within(listbox).getAllByRole('option')[0]);
        expect(screen.getByRole('listbox', { name: 'Sample Banks' })).toBeTruthy();

        await fireEvent.pointerDown(screen.getByRole('button', { name: 'Cancel' }));
        expect(input.value).toBe('');
        expect(input.getAttribute('aria-expanded')).toBe('false');
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();
    });

    it('summarizes a target that already contains every selected Sample without resizing', async () => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' });
        const status = screen.getByRole('status');
        await fireEvent.input(input, { target: { value: 'Current Bank' } });
        await fireEvent.click(screen.getByRole('option', { name: /Current Bank.*3 members/ }));

        expect(screen.getByRole('status')).toBe(status);
        expect(status.textContent).toBe('No changes · 3 of 127 members');
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            true,
        );
    });

    it('disables over-capacity targets', async () => {
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' });
        await fireEvent.input(input, { target: { value: 'Bank 10' } });
        expect(
            (screen.getByRole('option', { name: /Bank 10.*127 members/ }) as HTMLElement).getAttribute('aria-disabled'),
        ).toBe('true');
    });

    it('disables Sample Bank selection when direct Program assignments block the operation', async () => {
        const onsubmit = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'Samples',
                sampleCount: 3,
                assignedSampleCount: 0,
                initialSampleFormat: 'A3000_188',
                options,
                blockers: [{ sampleName: 'Direct Sample', programName: '001: Lead' }],
                busy: false,
                error: '',
                oncancel: vi.fn(),
                onsubmit,
            },
        });

        expect((screen.getByRole('textbox', { name: 'Sample Bank name' }) as HTMLInputElement).disabled).toBe(true);
        expect(screen.getByRole('status').textContent).toBe('Sample Bank creation unavailable');
        await chooseExisting();
        const input = screen.getByRole('combobox', { name: 'Sample Bank' }) as HTMLInputElement;
        expect(input.disabled).toBe(true);
        await fireEvent.click(input);
        expect(screen.queryByRole('listbox', { name: 'Sample Banks' })).toBeNull();
        expect(screen.getByRole('status').textContent).toBe('Sample Bank selection unavailable');
        expect(screen.getByText('Direct Sample is assigned directly to Program 001: Lead.')).toBeTruthy();
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            true,
        );
        expect(onsubmit).not.toHaveBeenCalled();
    });

    it('shows quiet inline capacity summary without duplicate generation toggles when fitting, and reveals target switcher on demand or refusal', async () => {
        const oninspectcapacity = vi.fn();
        const fitsAdmission = {
            target: 'A4000_A5000' as const,
            allowed: true,
            reports: [
                {
                    partitionIndex: 0,
                    volumeDirectoryId: 2,
                    volumeName: 'test',
                    baseline: 'FRESH_POWER_ON_WIPE_VOLUME_LOAD' as const,
                    objectCounts: [{ type: 'SBNK' as const, count: 6 }],
                    profiles: [
                        {
                            target: 'A4000_A5000' as const,
                            status: 'FITS' as const,
                            parameterByteLimit: 786432,
                            sharedObjectSlotLimit: 2048,
                            baselineBytes: 111280,
                            baselineSlots: 130,
                            minimumResidentBytes: 114688,
                            minimumResidentSlots: 149,
                            residentBytes: 114688,
                            peakBytes: 114688,
                            peakSlots: 149,
                            reasons: [],
                        },
                    ],
                },
            ],
        };
        const { rerender } = render(AssignSampleBankDialog, {
            props: {
                volumeName: 'test',
                sampleCount: 6,
                assignedSampleCount: 0,
                initialSampleFormat: 'A4000_A5000_224',
                options,
                blockers: [],
                busy: false,
                error: '',
                capacityAvailable: true,
                capacityTarget: 'A4000_A5000',
                capacityStatus: 'ready',
                capacityAdmission: fitsAdmission,
                capacityError: '',
                oninspectcapacity,
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        // Only ONE a3k/a4k/a5k segmented control exists when fitting (Sample Bank format only).
        expect(screen.queryByRole('group', { name: 'Sampler load target' })).toBeNull();
        expect(screen.getByText(/test: Fits · 112 KiB peak \/ 768 KiB · 149 \/ 2048 shared slots/)).toBeTruthy();

        await fireEvent.input(screen.getByRole('textbox', { name: 'Sample Bank name' }), { target: { value: 'foo' } });
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            false,
        );

        // Clicking Change target reveals the inline target switcher.
        await fireEvent.click(screen.getByRole('button', { name: 'Change target' }));
        const targetGroup = screen.getByRole('group', { name: 'Sampler load target' });
        await fireEvent.click(within(targetGroup).getByRole('button', { name: 'a3k' }));
        expect(oninspectcapacity).toHaveBeenLastCalledWith({ mode: 'new', sampleFormat: 'A4000_A5000_224' }, 'A3000');

        // Refusal disables submit and displays alert reason.
        await rerender({
            volumeName: 'test',
            sampleCount: 6,
            assignedSampleCount: 0,
            initialSampleFormat: 'A4000_A5000_224',
            options,
            blockers: [],
            busy: false,
            error: '',
            capacityAvailable: true,
            capacityTarget: 'A3000',
            capacityStatus: 'ready',
            capacityAdmission: {
                target: 'A3000',
                allowed: false,
                reports: [
                    {
                        ...fitsAdmission.reports[0]!,
                        profiles: [
                            {
                                ...fitsAdmission.reports[0]!.profiles[0]!,
                                target: 'A3000',
                                status: 'DOES_NOT_FIT',
                                parameterByteLimit: 524288,
                                sharedObjectSlotLimit: 1024,
                                reasons: [{ code: 'LOAD_ALLOCATION_FAILED', message: 'Parameter memory exceeded.' }],
                            },
                        ],
                    },
                ],
            },
            capacityError: '',
            oninspectcapacity,
            oncancel: vi.fn(),
            onsubmit: vi.fn(),
        });
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            true,
        );
        expect(screen.getByRole('alert').textContent).toContain('Parameter memory exceeded.');
    });

    it('shows inline Retry and blocks submit when capacity inspection fails', async () => {
        const oninspectcapacity = vi.fn();
        render(AssignSampleBankDialog, {
            props: {
                volumeName: 'test',
                sampleCount: 2,
                assignedSampleCount: 0,
                initialSampleFormat: 'A4000_A5000_224',
                options,
                blockers: [],
                busy: false,
                error: '',
                capacityAvailable: true,
                capacityTarget: 'A4000_A5000',
                capacityStatus: 'error',
                capacityAdmission: null,
                capacityError: 'Server disconnected',
                oninspectcapacity,
                oncancel: vi.fn(),
                onsubmit: vi.fn(),
            },
        });

        await fireEvent.input(screen.getByRole('textbox', { name: 'Sample Bank name' }), { target: { value: 'foo' } });
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            true,
        );
        expect(screen.getByRole('alert').textContent).toContain('Server disconnected');
        await fireEvent.click(screen.getByRole('button', { name: 'Retry' }));
        expect(oninspectcapacity).toHaveBeenLastCalledWith(
            { mode: 'new', sampleFormat: 'A4000_A5000_224' },
            'A4000_A5000',
            { force: true },
        );
    });

    it('blocks submission for idle, checking, target-mismatched, and stale-key admissions without showing stale Fits', async () => {
        const fitsA4k = { target: 'A4000_A5000' as const, allowed: true, reports: [] };
        const baseProps = {
            volumeName: 'test',
            sampleCount: 2,
            assignedSampleCount: 0,
            initialSampleFormat: 'A4000_A5000_224' as const,
            options,
            blockers: [],
            busy: false,
            error: '',
            capacityAvailable: true,
            capacityTarget: 'A4000_A5000' as const,
            capacityStatus: 'idle' as const,
            capacityAdmission: null,
            capacityError: '',
            capacityKey: '',
            oninspectcapacity: vi.fn(),
            oncancel: vi.fn(),
            onsubmit: vi.fn(),
        };
        const { rerender } = render(AssignSampleBankDialog, { props: baseProps });
        await fireEvent.input(screen.getByRole('textbox', { name: 'Sample Bank name' }), { target: { value: 'foo' } });
        const submit = () => screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement;

        // Idle (unchecked) blocks submission.
        expect(submit().disabled).toBe(true);

        // Matching key + target enables submission.
        await rerender({
            ...baseProps,
            capacityStatus: 'ready',
            capacityAdmission: fitsA4k,
            capacityKey: 'new:A4000_A5000_224:A4000_A5000',
        });
        expect(submit().disabled).toBe(false);

        // Stale capacityKey (e.g. from another format) hides Fits and disables submission.
        await rerender({
            ...baseProps,
            capacityStatus: 'ready',
            capacityAdmission: fitsA4k,
            capacityKey: 'new:A3000_188:A4000_A5000',
        });
        expect(submit().disabled).toBe(true);
        expect(screen.queryByText(/Fits/)).toBeNull();
        expect(screen.getByText(/Checking a4k\/a5k load capacity/)).toBeTruthy();

        // Target mismatch disables submission.
        await rerender({
            ...baseProps,
            capacityTarget: 'A3000',
            capacityStatus: 'ready',
            capacityAdmission: fitsA4k,
            capacityKey: 'new:A4000_A5000_224:A3000',
        });
        expect(submit().disabled).toBe(true);
    });

    it('keeps Retry reachable after Change target, latches switcher during refusal re-check, and preserves keyboard focus', async () => {
        const oninspectcapacity = vi.fn();
        const baseProps = {
            volumeName: 'test',
            sampleCount: 2,
            assignedSampleCount: 0,
            initialSampleFormat: 'A4000_A5000_224' as const,
            options,
            blockers: [],
            busy: false,
            error: '',
            capacityAvailable: true,
            capacityTarget: 'A3000' as const,
            capacityStatus: 'ready' as const,
            capacityAdmission: { target: 'A3000' as const, allowed: false, reports: [] },
            capacityError: '',
            capacityKey: 'new:A4000_A5000_224:A3000',
            oninspectcapacity,
            oncancel: vi.fn(),
            onsubmit: vi.fn(),
        };
        const { rerender } = render(AssignSampleBankDialog, { props: baseProps });

        // Auto-revealed switcher stays mounted while re-checking after clicking alternate target.
        const targetGroup = screen.getByRole('group', { name: 'Sampler load target' });
        await fireEvent.click(within(targetGroup).getByRole('button', { name: 'a4k/a5k' }));
        await rerender({
            ...baseProps,
            capacityTarget: 'A4000_A5000',
            capacityStatus: 'checking',
            capacityAdmission: null,
            capacityKey: 'new:A4000_A5000_224:A4000_A5000',
        });
        expect(screen.getByRole('group', { name: 'Sampler load target' })).toBeTruthy();

        // If target switch fails with an error, Retry is still rendered alongside the switcher.
        await rerender({
            ...baseProps,
            capacityTarget: 'A4000_A5000',
            capacityStatus: 'error',
            capacityAdmission: null,
            capacityError: 'Connection dropped',
            capacityKey: 'new:A4000_A5000_224:A4000_A5000',
        });
        expect(screen.getByRole('group', { name: 'Sampler load target' })).toBeTruthy();
        const retry = screen.getByRole('button', { name: 'Retry' });
        await fireEvent.click(retry);
        expect(oninspectcapacity).toHaveBeenLastCalledWith(
            { mode: 'new', sampleFormat: 'A4000_A5000_224' },
            'A4000_A5000',
            { force: true },
        );

        // After settling, focus is never dropped to document.body.
        (document.activeElement as HTMLElement | null)?.blur?.();
        await rerender({
            ...baseProps,
            capacityTarget: 'A4000_A5000',
            capacityStatus: 'ready',
            capacityAdmission: { target: 'A4000_A5000', allowed: true, reports: [] },
            capacityKey: 'new:A4000_A5000_224:A4000_A5000',
        });
        await Promise.resolve();
        expect(document.activeElement).toBe(
            within(screen.getByRole('group', { name: 'Sampler load target' })).getByRole('button', { name: 'a4k/a5k' }),
        );
    });

    it('transfers keyboard focus into target switcher when clicking Change target and handles Existing capacity transitions', async () => {
        const oninspectcapacity = vi.fn();
        const baseProps = {
            volumeName: 'test',
            sampleCount: 2,
            assignedSampleCount: 0,
            initialSampleFormat: 'A4000_A5000_224' as const,
            options,
            blockers: [],
            busy: false,
            error: '',
            capacityAvailable: true,
            capacityTarget: 'A4000_A5000' as const,
            capacityStatus: 'ready' as const,
            capacityAdmission: { target: 'A4000_A5000' as const, allowed: true, reports: [] },
            capacityError: '',
            capacityKey: 'new:A4000_A5000_224:A4000_A5000',
            oninspectcapacity,
            oncancel: vi.fn(),
            onsubmit: vi.fn(),
        };
        const { rerender } = render(AssignSampleBankDialog, { props: baseProps });

        await fireEvent.click(screen.getByRole('button', { name: 'Change target' }));
        await Promise.resolve();
        expect(document.activeElement).toBe(
            within(screen.getByRole('group', { name: 'Sampler load target' })).getByRole('button', { name: 'a4k/a5k' }),
        );

        // Switch to Existing mode: prompts to select a bank before checking capacity.
        await fireEvent.click(screen.getByRole('button', { name: 'Existing' }));
        expect(screen.getByText('Select a Sample Bank to check a4k/a5k load capacity.')).toBeTruthy();

        const combobox = screen.getByRole('combobox', { name: 'Sample Bank' });
        await fireEvent.click(combobox);
        await fireEvent.click(screen.getByRole('option', { name: /Bank 2/ }));
        expect(oninspectcapacity).toHaveBeenLastCalledWith({ mode: 'existing', bankObjectId: 'bank-2' });

        await rerender({
            ...baseProps,
            capacityKey: 'existing:bank-2:A4000_A5000',
        });
        expect((screen.getByRole('button', { name: 'Assign to Sample Bank' }) as HTMLButtonElement).disabled).toBe(
            false,
        );
    });
});
