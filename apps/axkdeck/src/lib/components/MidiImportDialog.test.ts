import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it, vi } from 'vitest';

import type { ClientUploadSource } from '../clientUploadSource';
import { clientUploadLocation, serverFileLocation } from '../storageLocations';
import type { ImageTransport, MidiInspection } from '../transport';
import MidiImportDialog from './MidiImportDialog.svelte';
import { ImportCompletion } from '../../features/import/importCompletion.svelte';
import { JobController } from '../../features/jobs/actions';

function inspection(overrides: Partial<MidiInspection> = {}): MidiInspection {
    return {
        format: 0,
        trackCount: 1,
        ticksPerQuarterNote: 96,
        endTick: 192,
        eventCount: 4,
        channelEventCount: 3,
        metaEventCount: 1,
        systemExclusiveEventCount: 0,
        systemExclusiveDataBytes: 0,
        controllers: [],
        systemExclusiveManufacturerIds: [],
        systemExclusivePreservationSupported: false,
        ...overrides,
    };
}

function transport(midiInspection = inspection()): ImageTransport {
    return {
        uploadClientFile: vi.fn(async (file: ClientUploadSource, kind, onProgress) => {
            onProgress?.(file.size, file.size);
            return clientUploadLocation({ uploadId: 'midi-upload' }, kind, file.name);
        }),
        releaseClientUpload: vi.fn().mockResolvedValue(undefined),
        inspectMidi: vi.fn().mockResolvedValue(midiInspection),
    } as unknown as ImageTransport;
}

function destinationProps() {
    return {
        completion: new ImportCompletion(transport(), new JobController(transport())),
        target: { kind: 'EXISTING_VOLUME' as const, partitionIndex: 1, volumeName: 'Songs' },
        destinationMode: 'existing' as const,
        destinationPartitionIndex: 1,
        destinationVolumeName: 'Songs',
        partitionOptions: [
            { partitionIndex: 0, name: 'PARTITION 1' },
            { partitionIndex: 1, name: 'PARTITION 2' },
        ],
        volumeOptions: [{ partitionIndex: 1, name: 'PARTITION 2', volumeName: 'Songs', label: 'PARTITION 2 / Songs' }],
        destinationBusy: false,
        ondestinationmode: vi.fn(),
        ondestinationvolume: vi.fn(),
        ondestinationpartition: vi.fn(),
        ondestinationname: vi.fn(),
    };
}

describe('MidiImportDialog', () => {
    it('retains completion warnings with Done and never offers another import', async () => {
        const imageTransport = transport();
        imageTransport.waitForJob = vi.fn().mockResolvedValue({
            jobId: 1,
            status: 'completed',
            result: { kind: 'ALTERATION', warnings: [{ message: 'New validation warning' }], operations: [] },
        });
        const completion = new ImportCompletion(imageTransport, new JobController(imageTransport));
        await completion.run(async () => ({ jobId: 1, kind: 'alter', status: 'queued' }), vi.fn());
        const oncancel = vi.fn();
        const oncommit = vi.fn();
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [],
                ...destinationProps(),
                completion,
                existingSequenceNames: [],
                oncommit,
                oncancel,
            },
        });
        expect(screen.getByRole('region', { name: 'Import warnings' }).textContent).toContain('New validation warning');
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        expect(oncancel).not.toHaveBeenCalled();
        await fireEvent.click(screen.getByRole('button', { name: 'Done' }));
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(oncommit).not.toHaveBeenCalled();
    });
    it('keeps a committed import open and only refreshes when Refresh is clicked', async () => {
        const imageTransport = transport();
        imageTransport.waitForJob = vi.fn().mockResolvedValue({ jobId: 1, status: 'completed' });
        const completion = new ImportCompletion(imageTransport, new JobController(imageTransport));
        let finishRefresh!: () => void;
        const refresh = vi
            .fn()
            .mockRejectedValueOnce(new Error('Offline'))
            .mockImplementation(
                () =>
                    new Promise<void>((resolve) => {
                        finishRefresh = resolve;
                    }),
            );
        const start = vi.fn().mockResolvedValue({ jobId: 1, status: 'queued' });
        await completion.run(start, refresh);
        const oncancel = vi.fn();
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [serverFileLocation({ rootId: 'workspace', relativePath: 'song.mid' })],
                ...destinationProps(),
                completion,
                existingSequenceNames: [],
                oncommit: vi.fn(),
                oncancel,
            },
        });
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        expect((screen.getAllByRole('button', { name: 'Close' })[1] as HTMLButtonElement).disabled).toBe(false);
        expect(oncancel).not.toHaveBeenCalled();
        const style = document.createElement('style');
        style.textContent =
            readFileSync(resolve(process.cwd(), 'src/app.css'), 'utf8').match(
                /\.dialog-footer \.secondary-button,\s*\.dialog-footer \.primary-button,\s*\.dialog-footer \.danger-button\s*\{[^}]+\}/,
            )?.[0] ?? '';
        document.head.append(style);
        const footerButtons = screen
            .getByRole('button', { name: 'Refresh' })
            .closest('footer')!
            .querySelectorAll('button');
        expect(Array.from(footerButtons).map((button) => button.textContent?.trim())).toEqual(['Close', 'Refresh']);
        for (const button of footerButtons) {
            expect(getComputedStyle(button).height).toBe('30px');
            expect(getComputedStyle(button).marginTop).toBe('0px');
            expect(getComputedStyle(button).marginBottom).toBe('0px');
        }
        style.remove();
        await fireEvent.click(screen.getByRole('button', { name: 'Refresh' }));
        await waitFor(() => expect(completion.phase).toBe('refreshing'));
        expect((screen.getByRole('button', { name: 'Refresh' }) as HTMLButtonElement).disabled).toBe(true);
        expect(screen.queryByRole('button', { name: 'Import' })).toBeNull();
        finishRefresh();
        const doneButton = await screen.findByRole('button', { name: 'Done' });
        await waitFor(() => expect(document.activeElement).toBe(doneButton));
        expect(oncancel).not.toHaveBeenCalled();
        await fireEvent.click(doneButton);
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
        expect(start).toHaveBeenCalledTimes(1);
        expect(refresh).toHaveBeenCalledTimes(2);
    });

    it('blocks dismissal and editing while an acknowledged import needs status recovery', async () => {
        const imageTransport = transport();
        imageTransport.waitForJob = vi.fn().mockRejectedValue(new Error('Offline'));
        const completion = new ImportCompletion(imageTransport, new JobController(imageTransport));
        await completion.run(async () => ({ jobId: 1, kind: 'alter', status: 'queued' }), vi.fn());
        const oncancel = vi.fn();
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [serverFileLocation({ rootId: 'workspace', relativePath: 'song.mid' })],
                ...destinationProps(),
                completion,
                existingSequenceNames: [],
                oncommit: vi.fn(),
                oncancel,
            },
        });
        expect((screen.getByRole('button', { name: 'Cancel' }) as HTMLButtonElement).disabled).toBe(true);
        expect((screen.getByRole('combobox', { name: 'Destination volume' }) as HTMLInputElement).disabled).toBe(true);
        expect(screen.getByRole('button', { name: 'Check status' })).toBeTruthy();
        await fireEvent.keyDown(screen.getByRole('dialog'), { key: 'Escape' });
        expect(oncancel).not.toHaveBeenCalled();
    });

    it('uses a separate bounded row region for a long review list', async () => {
        const { container } = render(MidiImportDialog, {
            props: {
                transport: transport(),
                files: Array.from({ length: 30 }, (_, index) =>
                    serverFileLocation({ rootId: 'workspace', relativePath: `song${index}.mid` }),
                ),
                ...destinationProps(),
                existingSequenceNames: [],
                oncommit: vi.fn(),
                oncancel: vi.fn(),
            },
        });
        await waitFor(() => expect(screen.getAllByRole('textbox')).toHaveLength(30));
        const rows = container.querySelector('.midi-import-rows');
        expect(rows?.getAttribute('role')).toBe('rowgroup');
        expect(rows?.querySelectorAll('.midi-import-row')).toHaveLength(30);
        expect(rows?.contains(container.querySelector('.midi-import-head'))).toBe(false);
        expect(rows?.contains(container.querySelector('.dialog-footer'))).toBe(false);
    });

    it('offers the shared workspace and local source choices before staging files', async () => {
        const onchooseworkspace = vi.fn();
        const onchooselocal = vi.fn();
        render(MidiImportDialog, {
            props: {
                transport: transport(),
                files: [],
                ...destinationProps(),
                existingSequenceNames: [],
                onchooseworkspace,
                onchooselocal,
                oncommit: vi.fn(),
                oncancel: vi.fn(),
            },
        });

        expect(screen.getByRole('heading', { name: 'Choose MIDI files' })).toBeTruthy();
        await fireEvent.click(screen.getByRole('button', { name: /Storage location/ }));
        await fireEvent.click(screen.getByRole('button', { name: /This computer/ }));
        expect(onchooseworkspace).toHaveBeenCalledOnce();
        expect(onchooselocal).toHaveBeenCalledOnce();
    });

    it('uses collision-free Sequence names and imports workspace files directly', async () => {
        const imageTransport = transport();
        const oncommit = vi.fn().mockResolvedValue(true);
        const workspaceFile = serverFileLocation(
            { rootId: 'workspace', relativePath: 'midi/Demo Song.mid' },
            'Yamaha/midi/Demo Song.mid',
        );
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [workspaceFile],
                ...destinationProps(),
                existingSequenceNames: ['Demo Song'],
                oncommit,
                oncancel: vi.fn(),
            },
        });

        expect(await screen.findByDisplayValue('Demo Song 2')).toBeTruthy();
        const importButton = screen.getByRole('button', { name: 'Import' });
        await waitFor(() => expect((importButton as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(importButton);
        await waitFor(() =>
            expect(oncommit).toHaveBeenCalledWith([{ source: workspaceFile, sequenceName: 'Demo Song 2' }], 'exclude'),
        );
        expect(imageTransport.uploadClientFile).not.toHaveBeenCalled();
    });

    it('uploads local MIDI, shows progress bar, focuses Done after async release, and dismisses on Escape', async () => {
        let finishCommit!: (ok: boolean) => void;
        let finishRelease!: () => void;
        const commitDone = new Promise<boolean>((resolve) => {
            finishCommit = resolve;
        });
        const releaseDone = new Promise<void>((resolve) => {
            finishRelease = resolve;
        });
        const imageTransport = transport();
        imageTransport.releaseClientUpload = vi.fn(() => releaseDone);
        const completion = new ImportCompletion(
            { waitForJob: vi.fn() },
            new JobController({ waitForJob: vi.fn(), cancelJob: vi.fn() }),
        );
        const oncommit = vi.fn(() => {
            completion.phase = 'importing';
            completion.progressLabel = 'Writing sequence';
            completion.progressPercent = 50;
            completion.message = 'Writing sequence';
            return commitDone;
        });
        const oncancel = vi.fn();
        const file = new File([new Uint8Array(32)], 'Pattern.mid', { type: 'audio/midi' });
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [file],
                ...destinationProps(),
                completion,
                existingSequenceNames: [],
                oncommit,
                oncancel,
            },
        });

        expect(await screen.findByDisplayValue('Pattern')).toBeTruthy();
        expect(imageTransport.uploadClientFile).toHaveBeenCalledWith(
            expect.objectContaining({ name: 'Pattern.mid' }),
            'MIDI',
            expect.any(Function),
            expect.any(AbortSignal),
        );
        const importButton = screen.getByRole('button', { name: 'Import' });
        await waitFor(() => expect((importButton as HTMLButtonElement).disabled).toBe(false));
        await fireEvent.click(importButton);
        await waitFor(() => expect((screen.getByRole('progressbar') as HTMLProgressElement).value).toBe(50));
        expect(screen.getAllByRole('status')).toHaveLength(1);

        completion.phase = 'completed';
        completion.summary = {
            headline: 'MIDI imported',
            detail: 'Imported 1 sequence into Songs.',
            rows: [{ label: 'Destination', value: 'Songs', mono: true }],
            warnings: [],
        };
        completion.message = 'Import complete';
        finishCommit(true);

        await waitFor(() =>
            expect(imageTransport.releaseClientUpload).toHaveBeenCalledWith(
                expect.objectContaining({ reference: { uploadId: 'midi-upload' } }),
            ),
        );
        const doneButton = screen.getByRole('button', { name: 'Done' }) as HTMLButtonElement;
        expect(doneButton.disabled).toBe(true);
        finishRelease();
        await waitFor(() => expect(doneButton.disabled).toBe(false));
        await waitFor(() => expect(document.activeElement).toBe(doneButton));
        expect(oncancel).not.toHaveBeenCalled();

        await fireEvent.keyDown(screen.getByRole('dialog', { name: 'Import MIDI' }), { key: 'Escape' });
        await waitFor(() => expect(oncancel).toHaveBeenCalledOnce());
    });

    it('keeps inclusion unavailable when a SysEx event is outside the admitted preservation profile', async () => {
        const imageTransport = transport(
            inspection({
                systemExclusiveEventCount: 2,
                systemExclusiveDataBytes: 48,
                systemExclusiveManufacturerIds: ['43'],
            }),
        );
        const oncommit = vi.fn().mockResolvedValue(true);
        const workspaceFile = serverFileLocation(
            { rootId: 'workspace', relativePath: 'midi/System.mid' },
            'Yamaha/midi/System.mid',
        );
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [workspaceFile],
                ...destinationProps(),
                existingSequenceNames: [],
                oncommit,
                oncancel: vi.fn(),
            },
        });

        const include = await screen.findByRole('checkbox', { name: 'Include SysEx events' });
        expect((include as HTMLInputElement).checked).toBe(false);
        expect(await screen.findByText(/2 SysEx events will be excluded/i)).toBeTruthy();
        expect((include as HTMLInputElement).disabled).toBe(true);
        await fireEvent.click(screen.getByRole('button', { name: 'Import' }));
        await waitFor(() => expect(oncommit).toHaveBeenCalledWith(expect.any(Array), 'exclude'));
    });

    it('passes preserve only after the server admits SysEx preservation and the user enables it', async () => {
        const imageTransport = transport(
            inspection({
                systemExclusiveEventCount: 1,
                systemExclusiveDataBytes: 12,
                systemExclusivePreservationSupported: true,
            }),
        );
        const oncommit = vi.fn().mockResolvedValue(true);
        const workspaceFile = serverFileLocation(
            { rootId: 'workspace', relativePath: 'midi/System.mid' },
            'Yamaha/midi/System.mid',
        );
        render(MidiImportDialog, {
            props: {
                transport: imageTransport,
                files: [workspaceFile],
                ...destinationProps(),
                existingSequenceNames: [],
                oncommit,
                oncancel: vi.fn(),
            },
        });

        const include = await screen.findByRole('checkbox', { name: 'Include SysEx events' });
        await waitFor(() => expect((include as HTMLInputElement).disabled).toBe(false));
        await fireEvent.click(include);
        await fireEvent.click(screen.getByRole('button', { name: 'Import' }));
        await waitFor(() => expect(oncommit).toHaveBeenCalledWith(expect.any(Array), 'preserve'));
    });

    it('uses the shared destination chooser without resetting edited Sequence names', async () => {
        const workspaceFile = serverFileLocation(
            { rootId: 'workspace', relativePath: 'midi/Pattern.mid' },
            'Yamaha/midi/Pattern.mid',
        );
        const props = destinationProps();
        render(MidiImportDialog, {
            props: {
                transport: transport(),
                files: [workspaceFile],
                ...props,
                existingSequenceNames: [],
                oncommit: vi.fn(),
                oncancel: vi.fn(),
            },
        });

        expect((screen.getByRole('combobox', { name: 'Destination volume' }) as HTMLInputElement).value).toBe('Songs');
        const sequenceName = await screen.findByDisplayValue('Pattern');
        await fireEvent.input(sequenceName, { target: { value: 'Edited' } });
        await fireEvent.click(screen.getByRole('button', { name: 'New' }));

        expect(props.ondestinationmode).toHaveBeenCalledWith('create');
        expect(screen.getByDisplayValue('Edited')).toBeTruthy();
    });

    it('keeps the destination autocomplete outside the scrolling MIDI content', async () => {
        const workspaceFile = serverFileLocation(
            { rootId: 'workspace', relativePath: 'midi/Pattern.mid' },
            'Yamaha/midi/Pattern.mid',
        );
        const { container } = render(MidiImportDialog, {
            props: {
                transport: transport(),
                files: [workspaceFile],
                ...destinationProps(),
                existingSequenceNames: [],
                oncommit: vi.fn(),
                oncancel: vi.fn(),
            },
        });

        const destination = container.querySelector('.import-destination');
        const scrollingContent = container.querySelector('.midi-import-body');
        const dialog = container.querySelector('.midi-import-dialog');
        expect(destination).toBeTruthy();
        expect(scrollingContent).toBeTruthy();
        expect(scrollingContent?.contains(destination)).toBe(false);
        expect(dialog?.classList.contains('dialog-popovers-visible')).toBe(true);

        const combobox = screen.getByRole('combobox', { name: 'Destination volume' });
        await fireEvent.focus(combobox);
        expect(screen.queryByRole('listbox', { name: 'Volumes' })).toBeNull();
        await fireEvent.click(combobox);
        expect(screen.getByRole('listbox', { name: 'Volumes' })).toBeTruthy();
    });
});
