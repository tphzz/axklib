import { describe, expect, it, vi } from 'vitest';
import { waveDiskRoutes, WaveDiskWorkflow } from './waveDiskWorkflow.svelte';

vi.mock('../../lib/nativeExportReveal', () => ({
    revealLocalExport: vi.fn().mockResolvedValue(undefined),
    releaseLocalExportReveal: vi.fn().mockResolvedValue(undefined),
}));

import { releaseLocalExportReveal, revealLocalExport } from '../../lib/nativeExportReveal';
import {
    waveSource,
    waveProfile,
    waveSetProfile,
    waveRows,
    waveDownload,
    waveSetDownload,
    waveFixturePlan,
    waveFixtureTransport,
    type WaveFixtureOptions,
} from '../../test/waveDiskFixture';
import type { ConversionInput, ConversionPlan } from '../../lib/conversions';
import { serverDirectoryLocation, serverFileLocation } from '../../lib/storageLocations';

function setup(options?: WaveFixtureOptions) {
    const api = waveFixtureTransport(options);
    const profiles = options?.profiles ?? [waveProfile, waveSetProfile];
    const publish = vi.fn().mockResolvedValue({ saved: true, revealToken: 'reveal-wave' }),
        status = vi.fn();
    const workflow = new WaveDiskWorkflow(api, publish, status);
    const open = (ids: string[] = []) => workflow.open(waveSource, 'Keys.hds', waveProfile.sourceFormat, profiles, ids);
    const ready = async () => {
        await open(['wave-2', 'wave-1']);
        workflow.change({ delivery: { kind: 'download', filename: 'Studio.img' } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
    };
    return { api, publish, status, workflow, open, ready };
}
describe('Wave disk conversion', () => {
    it('discovers both single-disk and disk-set routes by capabilities and ignores unsupported panels', () => {
        expect(
            waveDiskRoutes(
                [
                    waveSetProfile,
                    waveProfile,
                    {
                        ...waveProfile,
                        id: 'unknown',
                        route: { ...waveProfile.route!, editorCapabilities: ['unavailable'] },
                    },
                ],
                waveProfile.sourceFormat,
            ).map((r) => r.profile.id),
        ).toEqual([waveProfile.id, waveSetProfile.id]);
    });
    it('inspects every page against the same source revision and disambiguates equal names by occurrence', async () => {
        const { api, workflow, open } = setup();
        const inspect = vi.spyOn(api, 'inspectConversion');
        const page = {
            sourceFormat: waveProfile.sourceFormat,
            documentId: waveSource.documentId,
            profileIds: [waveProfile.id, waveSetProfile.id],
            total: 2,
        };
        inspect
            .mockResolvedValueOnce({ ...page, offset: 0, items: [waveRows[0]] })
            .mockResolvedValueOnce({ ...page, offset: 1, items: [{ ...waveRows[0], id: 'same-name' }] });
        await open(['same-name', 'removed', 'wave-0']);
        expect(inspect.mock.calls).toMatchObject([
            [{ source: waveSource, offset: 0, objectType: 'SMPL' }, expect.any(AbortSignal)],
            [{ source: waveSource, offset: 1, objectType: 'SMPL' }, expect.any(AbortSignal)],
        ]);
        expect(workflow.request?.selected).toEqual(['same-name', 'wave-0']);
        expect(workflow.request?.rows).toHaveLength(2);
    });
    it('cannot prepare without an applicable inspection result', async () => {
        const { api, workflow, open } = setup();
        vi.spyOn(api, 'inspectConversion').mockResolvedValue({ ...(await api.inspectConversion()), profileIds: [] });
        const prepare = vi.spyOn(api, 'prepareConversion');
        await open(['wave-1']);
        expect(workflow.request?.error).toMatch(/No compatible/);
        expect(prepare).not.toHaveBeenCalled();
    });
    it('does not choose an arbitrary equal-priority profile when inspection permits both', async () => {
        const { api, workflow } = setup();
        const second = { ...waveProfile, id: 'alternative' };
        vi.spyOn(api, 'inspectConversion').mockResolvedValue({
            ...(await api.inspectConversion()),
            profileIds: [second.id, waveProfile.id],
        });
        await workflow.open(waveSource, 'Keys.hds', waveProfile.sourceFormat, [second, waveProfile], ['wave-0']);
        expect(workflow.request?.profile).toBeUndefined();
        expect(workflow.request?.error).toMatch(/same priority/);
        expect(workflow.canCreate).toBe(false);
    });
    it('restricts a volume by its occurrence IDs, not by its display name', async () => {
        const { api, workflow } = setup();
        const objects = [
            { ...waveRows[0], id: 'first' },
            { ...waveRows[0], id: 'second' },
        ];
        vi.spyOn(api, 'inspectConversion').mockResolvedValue({
            ...(await api.inspectConversion()),
            total: 2,
            items: objects,
        });
        await workflow.open(
            waveSource,
            'Keys.hds',
            waveProfile.sourceFormat,
            [waveProfile, waveSetProfile],
            ['first', 'second'],
            {
                kind: 'volume',
                label: 'Partition 2 / Studio',
                locations: async () => new Map([['second', 'P2 / Studio / Bass']]),
            },
        );
        expect(workflow.request).toMatchObject({
            selected: ['second'],
            sourceName: 'Keys.hds · Partition 2 / Studio',
            rows: [{ id: 'second', location: 'P2 / Studio / Bass' }],
            scopeKind: 'volume',
        });
    });
    it('prepares immediate review before a server file is chosen but keeps Create disabled until bound', async () => {
        const { workflow, open } = setup();
        await open(['wave-0']);
        expect(workflow.request?.phase).toBe('ready');
        expect(workflow.request?.plan?.report?.actionCount).toBe(1);
        expect(workflow.canCreate).toBe(false);
        const file = serverFileLocation({ rootId: 'out', relativePath: 'Studio.img' });
        workflow.change({ delivery: { kind: 'server', file } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
    });
    it('automatically switches to Wave disk set on storage overflow and respects an explicit single-disk pin', async () => {
        const { api, workflow, open } = setup({ clustersPerWave: 400 });
        const release = vi.spyOn(api, 'releaseConversion');
        await open(['wave-0', 'wave-1']);
        expect(workflow.request?.profile?.id).toBe(waveSetProfile.id);
        expect(workflow.request?.autoSwitchedToSet).toBe(true);
        expect(workflow.request?.routePinnedByUser).toBe(false);
        expect(workflow.request?.plan?.report?.executable).toBe(true);
        expect(release).toHaveBeenCalledWith('wave-plan');
        expect(workflow.canCreate).toBe(false);

        const dir = serverDirectoryLocation({ rootId: 'out', relativePath: 'TX16W' });
        workflow.change({ delivery: { kind: 'server', directory: dir } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));

        workflow.selectProfile(waveProfile.id);
        await vi.waitFor(() => expect(workflow.request?.phase).toBe('ready'));
        expect(workflow.request?.profile?.id).toBe(waveProfile.id);
        expect(workflow.request?.routePinnedByUser).toBe(true);
        expect(workflow.request?.autoSwitchedToSet).toBe(false);
        expect(workflow.request?.plan?.report?.executable).toBe(false);
        expect(workflow.canCreate).toBe(false);
    });
    it('unchecks blocked waves including per-wave disk-space blockers and re-prepares cleanly', async () => {
        const { workflow, open } = setup({
            clustersById: { 'wave-0': 400, 'wave-2': 400 },
            blockedIds: ['wave-1'],
        });
        await open(['wave-0', 'wave-1', 'wave-2']);
        expect(workflow.request?.profile?.id).toBe(waveSetProfile.id);
        expect(workflow.request?.plan?.report?.executable).toBe(false);
        workflow.uncheckBlocked();
        await vi.waitFor(() => expect(workflow.request?.plan?.report?.executable).toBe(true));
        expect(workflow.request?.selected).toEqual(['wave-0', 'wave-2']);
    });
    it('sends ordered public IDs and the checked path; switching delivery releases the old plan', async () => {
        const { api, workflow, open } = setup();
        const prepare = vi.spyOn(api, 'prepareConversion'),
            release = vi.spyOn(api, 'releaseConversion');
        await open(['wave-2', 'wave-1']);
        const file = serverFileLocation({ rootId: 'out', relativePath: 'Studio.img' });
        workflow.change({ delivery: { kind: 'server', file } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
        expect(prepare).toHaveBeenCalledWith(
            expect.objectContaining({
                source: waveSource,
                destination: { kind: 'NEW_IMAGE', file: file.reference },
                options: { documentId: 'a-series', waveIds: ['wave-2', 'wave-1'] },
            }),
            expect.any(AbortSignal),
        );
        workflow.change({ delivery: { kind: 'download', filename: 'Studio.img' }, fidelity: 'STRICT' });
        await vi.waitFor(() => expect(workflow.request?.phase).toBe('ready'));
        expect(release).toHaveBeenCalledWith('wave-plan');
        expect(workflow.canCreate).toBe(false);
    });
    it('discards a superseded plan, including one returned after Cancel', async () => {
        const { api, workflow, open } = setup();
        let complete: ((p: ConversionPlan) => void) | undefined, input: ConversionInput | undefined;
        vi.spyOn(api, 'prepareConversion').mockImplementation(async (p) => {
            input = p;
            return new Promise((resolve) => (complete = resolve));
        });
        const release = vi.spyOn(api, 'releaseConversion');
        void open(['wave-0']);
        await vi.waitFor(() => expect(complete).toBeDefined());
        workflow.close();
        complete!(waveFixturePlan(input!));
        await vi.waitFor(() => expect(release).toHaveBeenCalledWith('wave-plan'));
        expect(workflow.request).toBeNull();
    });
    it('preserves the accepted plan across a lost reply and saves the created download only once', async () => {
        const { api, workflow, ready, publish } = setup();
        const run = vi.spyOn(api, 'executeConversion').mockRejectedValueOnce(new Error('response lost'));
        const recover = vi.spyOn(api, 'conversionExecution'),
            release = vi.spyOn(api, 'deleteRetainedPackage');
        await ready();
        await workflow.execute();
        expect(workflow.request?.phase).toBe('unconfirmed');
        publish.mockResolvedValueOnce({ saved: false });
        await workflow.execute();
        expect(workflow.request?.phase).toBe('save-again');
        expect(release).not.toHaveBeenCalled();
        await workflow.execute();
        expect(run).toHaveBeenCalledTimes(1);
        expect(recover).toHaveBeenCalledTimes(1);
        expect(publish).toHaveBeenLastCalledWith(waveDownload, 'Studio.img', 'image');
        expect(release).toHaveBeenCalledWith(waveDownload);
        expect(workflow.request?.phase).toBe('completed');
        expect(workflow.request?.completion?.revealToken).toBe('reveal-wave');
        expect(workflow.request?.completion?.revealKind).toBe('file');
        workflow.close();
        expect(workflow.request).toBeNull();
    });
    it.each([false, true])(
        'completes a server-file publication exactly once (durability warning: %s)',
        async (warn) => {
            const { api, workflow, open, publish, status } = setup();
            const file = { rootId: 'root', relativePath: 'Studio.img' };
            vi.spyOn(api, 'waitForJob').mockResolvedValue({
                jobId: 1,
                status: 'completed',
                kind: 'conversion',
                result: {
                    planId: 'wave-plan',
                    file,
                    ...(warn
                        ? {
                              warnings: [
                                  {
                                      code: 'publication_durability_unconfirmed',
                                      message: 'Could not confirm storage durability.',
                                      context: {},
                                  },
                              ],
                          }
                        : {}),
                },
            });
            await open(['wave-0']);
            workflow.change({ delivery: { kind: 'server', file: serverFileLocation(file) } });
            await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
            await workflow.execute();
            expect(publish).not.toHaveBeenCalled();
            expect(status).toHaveBeenCalledWith(
                warn ? 'Created TX16W Wave disk. Could not confirm storage durability.' : 'Created TX16W Wave disk',
            );
            expect(workflow.request?.phase).toBe('completed');
            expect(workflow.request?.completion?.warnings).toEqual(
                warn ? ['Could not confirm storage durability.'] : [],
            );
            workflow.close();
            expect(workflow.request).toBeNull();
        },
    );
    it('completes a Wave disk set server-folder and download publication cleanly', async () => {
        const { workflow, open, publish, status } = setup({ clustersPerWave: 400 });
        const directory = { rootId: 'root', relativePath: 'TX16W-Set' };
        await open(['wave-0', 'wave-1']);
        workflow.change({ delivery: { kind: 'server', directory: serverDirectoryLocation(directory) } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
        await workflow.execute();
        expect(publish).not.toHaveBeenCalled();
        expect(status).toHaveBeenCalledWith('Created TX16W Wave disk set (2 disks)');
        expect(workflow.request?.phase).toBe('completed');
        workflow.close();
        expect(workflow.request).toBeNull();

        await open(['wave-0', 'wave-1']);
        workflow.change({ delivery: { kind: 'download', folderName: '  My Floppies  ' } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
        await workflow.execute();
        expect(publish).toHaveBeenCalledWith(waveSetDownload, 'My Floppies', 'set');
        expect(workflow.request?.phase).toBe('completed');
        expect(workflow.request?.completion?.revealKind).toBe('directory');
        workflow.close();
        expect(workflow.request).toBeNull();
    });
    it('preserves concurrent renameDownload edits across two-step auto-switch preparation', async () => {
        const { api, workflow, open } = setup({ clustersPerWave: 400 });
        let finishStep1: ((plan: ConversionPlan) => void) | undefined;
        let step1Input: ConversionInput | undefined;
        let call = 0;
        vi.spyOn(api, 'prepareConversion').mockImplementation(async (input) => {
            call += 1;
            if (call === 2) {
                step1Input = input;
                return new Promise((resolve) => {
                    finishStep1 = resolve;
                });
            }
            return waveFixturePlan(input, { clustersPerWave: 400 });
        });
        await open(['wave-0']);
        workflow.change({ selected: ['wave-0', 'wave-1'], delivery: { kind: 'download', filename: 'Waves.img' } });
        await vi.waitFor(() => expect(finishStep1).toBeDefined());
        workflow.renameDownload('CustomBank.img');
        finishStep1!(waveFixturePlan(step1Input!, { clustersPerWave: 400 }));
        await vi.waitFor(() => expect(workflow.request?.phase).toBe('ready'));
        expect(workflow.request?.profile?.id).toBe(waveSetProfile.id);
        expect(workflow.request?.delivery).toEqual({
            kind: 'download',
            filename: 'CustomBank.img',
            folderName: 'CustomBank',
        });
    });
    it('releases both plans when closed while step 2 of auto-switch is in flight', async () => {
        const { api, workflow, open } = setup({ clustersPerWave: 400 });
        let finishStep2: ((plan: ConversionPlan) => void) | undefined;
        let step2Input: ConversionInput | undefined;
        let call = 0;
        vi.spyOn(api, 'prepareConversion').mockImplementation(async (input) => {
            call += 1;
            if (call === 2) {
                step2Input = input;
                return new Promise((resolve) => {
                    finishStep2 = resolve;
                });
            }
            return waveFixturePlan(input, { clustersPerWave: 400 });
        });
        const release = vi.spyOn(api, 'releaseConversion');
        void open(['wave-0', 'wave-1']);
        await vi.waitFor(() => expect(finishStep2).toBeDefined());
        expect(release).toHaveBeenCalledWith('wave-plan');
        workflow.close();
        finishStep2!(waveFixturePlan(step2Input!, { clustersPerWave: 400 }));
        await vi.waitFor(() => expect(release).toHaveBeenCalledWith('wave-set-plan'));
        expect(workflow.request).toBeNull();
    });
    it('recovers a lost Wave disk set execution reply and saves the retained TAR once', async () => {
        const { api, workflow, open, publish } = setup({ clustersPerWave: 400 });
        const run = vi.spyOn(api, 'executeConversion').mockRejectedValueOnce(new Error('response lost'));
        const recover = vi.spyOn(api, 'conversionExecution');
        const release = vi.spyOn(api, 'deleteRetainedPackage');
        await open(['wave-0', 'wave-1']);
        workflow.change({ delivery: { kind: 'download', folderName: 'Studio Set' } });
        await vi.waitFor(() => expect(workflow.canCreate).toBe(true));
        await workflow.execute();
        expect(workflow.request?.phase).toBe('unconfirmed');
        publish.mockResolvedValueOnce({ saved: false });
        await workflow.execute();
        expect(workflow.request?.phase).toBe('save-again');
        expect(release).not.toHaveBeenCalled();
        await workflow.execute();
        expect(run).toHaveBeenCalledTimes(1);
        expect(recover).toHaveBeenCalledTimes(1);
        expect(publish).toHaveBeenLastCalledWith(waveSetDownload, 'Studio Set', 'set');
        expect(release).toHaveBeenCalledWith(waveSetDownload);
        expect(workflow.request?.phase).toBe('completed');
        workflow.close();
        expect(workflow.request).toBeNull();
    });
    it('rejects download submission when the retained plan belongs to a different profile or server binding', async () => {
        const { api, workflow, open } = setup();
        await open(['wave-0']);
        vi.spyOn(api, 'prepareConversion').mockResolvedValueOnce({
            ...waveFixturePlan(
                {
                    profileId: waveSetProfile.id,
                    source: waveSource,
                    destination: {
                        kind: 'NEW_IMAGE_SET',
                        directory: { rootId: 'exports', relativePath: 'bound' },
                    },
                    options: { documentId: 'a-series', waveIds: ['wave-0'] },
                    fidelity: 'BEST',
                },
                {},
            ),
        });
        workflow.change({ delivery: { kind: 'download', filename: 'Studio.img' } });
        await vi.waitFor(() => expect(workflow.request?.phase).toBe('ready'));
        expect(workflow.canCreate).toBe(false);
    });
    it('invalidates in-flight execution and releases late reveal tokens when disposed during executing', async () => {
        vi.mocked(revealLocalExport).mockResolvedValue(undefined);
        vi.mocked(releaseLocalExportReveal).mockResolvedValue(undefined);
        const { workflow, ready, publish, status } = setup();
        let finishPublish!: (value: { saved: boolean; revealToken?: string }) => void;
        publish.mockImplementationOnce(
            () =>
                new Promise((resolve) => {
                    finishPublish = resolve;
                }),
        );
        await ready();
        const pending = workflow.execute();
        await vi.waitFor(() => expect(publish).toHaveBeenCalledOnce());
        expect(workflow.request?.phase).toBe('executing');
        workflow.dispose();
        expect(workflow.request).toBeNull();
        finishPublish({ saved: true, revealToken: 'reveal-wave-late' });
        await pending;
        expect(releaseLocalExportReveal).toHaveBeenCalledWith('reveal-wave-late');
        expect(workflow.request).toBeNull();
        expect(status).not.toHaveBeenCalledWith('Created TX16W Wave disk');
    });
});
