import { describe, expect, it, vi } from 'vitest';
import type { AuditionBundleDescriptor, ImageTransport } from '../transport';
import { AuditionAssetStore } from './auditionAssetStore';

type Identity = { imageId: string; documentId: string; revision: number };
const initialIdentity: Identity = { imageId: 'image-1', documentId: 'document-1', revision: 1 };
function bundle(identity: Identity, auditionId = 'asset-1'): AuditionBundleDescriptor {
    return {
        ...identity,
        auditionId,
        contentSizeBytes: 52,
        clips: [
            {
                objectId: 'wave-1',
                direction: 'FORWARD',
                looping: false,
                warnings: [],
                lanes: [
                    {
                        role: 'MONO',
                        sourceObjectId: 'wave-1',
                        sampleRate: 4,
                        sampleWidthBytes: 2,
                        frameCount: 4,
                        contentOffsetBytes: 0,
                        wavSizeBytes: 52,
                        loopStartFrame: 0,
                        loopLengthFrames: 0,
                    },
                ],
            },
        ],
    };
}
function decoded(value = 1): AudioBuffer {
    const data = new Float32Array(4).fill(value);
    return { length: 4, sampleRate: 4, numberOfChannels: 1, getChannelData: () => data } as unknown as AudioBuffer;
}
function deferred<T>() {
    let resolve!: (value: T) => void;
    const promise = new Promise<T>((done) => {
        resolve = done;
    });
    return { promise, resolve };
}
function setup() {
    let identity = { ...initialIdentity };
    let nextId = 0;
    const transport = {
        audioIdentity: vi.fn(() => ({ ...identity })),
        prepareAuditionBundle: vi.fn<ImageTransport['prepareAuditionBundle']>(async () =>
            bundle(identity, `asset-${++nextId}`),
        ),
        readAuditionContent: vi.fn(async () => new ArrayBuffer(52)),
        deleteAudition: vi.fn(async () => {}),
    };
    const context = { sampleRate: 4, decodeAudioData: vi.fn(async () => decoded()) };
    const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {});
    return {
        transport,
        context,
        store,
        change: (next: Partial<Identity>) => {
            identity = { ...identity, ...next };
        },
        load: () => store.load(1, 'wave-1', context as unknown as BaseAudioContext, false),
    };
}

describe('audition asset identity', () => {
    it('replaces pending speculative preparation with foreground playback and cleans both resources', async () => {
        const fixture = setup();
        const preparation = deferred<AuditionBundleDescriptor>();
        fixture.transport.prepareAuditionBundle.mockImplementationOnce(() => preparation.promise);
        const speculative = fixture.store.load(1, 'wave-1', undefined, true).catch((error: unknown) => error);
        const foreground = fixture.load();
        try {
            expect(fixture.transport.prepareAuditionBundle).toHaveBeenCalledTimes(2);
            expect(fixture.transport.prepareAuditionBundle.mock.calls[1]?.[2]).toMatchObject({
                readIntent: 'PLAYBACK',
            });
            expect(await foreground).not.toBeNull();
        } finally {
            preparation.resolve(bundle(initialIdentity, 'cancelled-prefetch'));
            await Promise.allSettled([speculative, foreground]);
            await fixture.store.dispose();
        }
        expect(await speculative).toMatchObject({ name: 'AbortError' });
        expect(fixture.transport.deleteAudition).toHaveBeenCalledWith('cancelled-prefetch');
    });

    it.each([{ imageId: 'image-2' }, { documentId: 'document-2' }, { revision: 2 }])(
        'separates cached PCM when identity changes by %j',
        async (change) => {
            const fixture = setup();
            try {
                const first = await fixture.load();
                expect(await fixture.load()).toBe(first);
                expect(fixture.transport.prepareAuditionBundle).toHaveBeenCalledTimes(1);
                fixture.change(change);
                fixture.context.decodeAudioData.mockResolvedValueOnce(decoded(2));
                const second = await fixture.load();
                expect(fixture.transport.prepareAuditionBundle).toHaveBeenCalledTimes(2);
                expect(second).not.toBe(first);
                expect(second?.buffer.getChannelData(0)[0]).toBe(2);
                expect(await fixture.load()).toBe(second);
            } finally {
                await fixture.store.dispose();
            }
        },
    );

    it.each(
        (['prepare', 'read', 'decode'] as const).flatMap((stage) => [
            { stage, change: { documentId: 'document-2' } },
            { stage, change: { revision: 2 } },
        ]),
    )('discards and cleans a late $stage response after $change', async ({ stage, change }) => {
        const fixture = setup();
        const preparation = deferred<AuditionBundleDescriptor>();
        const content = deferred<ArrayBuffer>();
        const decoding = deferred<AudioBuffer>();
        if (stage === 'prepare')
            fixture.transport.prepareAuditionBundle.mockImplementationOnce(() => preparation.promise);
        if (stage === 'read') fixture.transport.readAuditionContent.mockImplementationOnce(() => content.promise);
        if (stage === 'decode') fixture.context.decodeAudioData.mockImplementationOnce(() => decoding.promise);
        const pending = fixture.load();
        const outcome = pending.then(
            (value) => ({ value, error: null }),
            (error: unknown) => ({ value: null, error }),
        );
        if (stage === 'read')
            await vi.waitFor(() => expect(fixture.transport.readAuditionContent).toHaveBeenCalledOnce());
        if (stage === 'decode') await vi.waitFor(() => expect(fixture.context.decodeAudioData).toHaveBeenCalledOnce());
        fixture.change(change);
        preparation.resolve(bundle(initialIdentity, 'late-asset'));
        content.resolve(new ArrayBuffer(52));
        decoding.resolve(decoded(9));
        try {
            expect(await outcome).toMatchObject({ value: null, error: { name: 'AbortError' } });
            expect(fixture.transport.deleteAudition).toHaveBeenCalledExactlyOnceWith(
                stage === 'prepare' ? 'late-asset' : 'asset-1',
            );
            if (stage === 'prepare') expect(fixture.transport.readAuditionContent).not.toHaveBeenCalled();
            if (stage !== 'decode') expect(fixture.context.decodeAudioData).not.toHaveBeenCalled();
            const current = await fixture.load();
            expect(fixture.transport.prepareAuditionBundle).toHaveBeenCalledTimes(2);
            expect(current?.buffer.getChannelData(0)[0]).toBe(1);
        } finally {
            await fixture.store.dispose();
        }
    });

    it('does not return stale PCM when revision changes during remote asset cleanup', async () => {
        const fixture = setup();
        const cleanup = deferred<void>();
        fixture.transport.deleteAudition.mockImplementationOnce(() => cleanup.promise);
        const pending = fixture.load();
        const outcome = pending.then(
            (value) => ({ value, error: null }),
            (error: unknown) => ({ value: null, error }),
        );
        await vi.waitFor(() => expect(fixture.transport.deleteAudition).toHaveBeenCalledOnce());
        fixture.change({ revision: 2 });
        cleanup.resolve();
        try {
            expect(await outcome).toMatchObject({ value: null, error: { name: 'AbortError' } });
            expect(fixture.transport.deleteAudition).toHaveBeenCalledTimes(1);
            await fixture.load();
            expect(fixture.transport.prepareAuditionBundle).toHaveBeenCalledTimes(2);
        } finally {
            await fixture.store.dispose();
        }
    });

    it('rejects a mismatched bundle identity before fetching bytes and still cleans it', async () => {
        const fixture = setup();
        fixture.transport.prepareAuditionBundle.mockResolvedValueOnce(bundle({ ...initialIdentity, revision: 2 }));
        try {
            await expect(fixture.load()).rejects.toMatchObject({ name: 'AbortError' });
            expect(fixture.transport.readAuditionContent).not.toHaveBeenCalled();
            expect(fixture.transport.deleteAudition).toHaveBeenCalledExactlyOnceWith('asset-1');
        } finally {
            await fixture.store.dispose();
        }
    });
});

function pcm16Wav(samples: readonly number[], sampleRate: number): Uint8Array {
    const dataBytes = samples.length * 2;
    const bytes = new Uint8Array(44 + dataBytes);
    const view = new DataView(bytes.buffer);
    const writeTag = (offset: number, tag: string) => {
        for (let index = 0; index < tag.length; ++index) bytes[offset + index] = tag.charCodeAt(index);
    };
    writeTag(0, 'RIFF');
    view.setUint32(4, 36 + dataBytes, true);
    writeTag(8, 'WAVE');
    writeTag(12, 'fmt ');
    view.setUint32(16, 16, true);
    view.setUint16(20, 1, true);
    view.setUint16(22, 1, true);
    view.setUint32(24, sampleRate, true);
    view.setUint32(28, sampleRate * 2, true);
    view.setUint16(32, 2, true);
    view.setUint16(34, 16, true);
    writeTag(36, 'data');
    view.setUint32(40, dataBytes, true);
    samples.forEach((sample, index) => view.setInt16(44 + index * 2, sample, true));
    return bytes;
}

function mockBufferContext(sampleRate: number) {
    const createBuffer = (numberOfChannels: number, length: number, rate: number): AudioBuffer => {
        const channels = Array.from({ length: numberOfChannels }, () => new Float32Array(length));
        return {
            length,
            sampleRate: rate,
            numberOfChannels,
            duration: length / rate,
            getChannelData: (channel: number) => channels[channel]!,
        } as unknown as AudioBuffer;
    };
    return {
        sampleRate,
        createBuffer: vi.fn(createBuffer),
        decodeAudioData: vi.fn(async () => createBuffer(1, 4, sampleRate)),
    };
}

describe('audition RIFF/WAVE direct PCM decode', () => {
    it('decodes mono PCM directly at native sample rate without calling decodeAudioData', async () => {
        const samples = Array.from({ length: 64 }, (_, index) => (index === 0 ? 16_384 : index === 1 ? -16_384 : 0));
        const wav = pcm16Wav(samples, 44_100);
        const context = mockBufferContext(48_000);
        const transport = {
            audioIdentity: () => ({ ...initialIdentity }),
            prepareAuditionBundle: vi.fn(async () => ({
                ...initialIdentity,
                auditionId: 'asset-pcm',
                contentSizeBytes: wav.byteLength,
                clips: [
                    {
                        objectId: 'wave-1',
                        direction: 'FORWARD',
                        looping: false,
                        warnings: [],
                        lanes: [
                            {
                                role: 'MONO',
                                sourceObjectId: 'wave-1',
                                sampleRate: 44_100,
                                sampleWidthBytes: 2,
                                frameCount: samples.length,
                                contentOffsetBytes: 0,
                                wavSizeBytes: wav.byteLength,
                                loopStartFrame: 0,
                                loopLengthFrames: 0,
                            },
                        ],
                    },
                ],
            })),
            readAuditionContent: vi.fn(async () => wav.buffer.slice(0)),
            deleteAudition: vi.fn(async () => {}),
        };
        const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {});
        try {
            // 64 frames at 44.1 kHz would require floor(64 * 48000 / 44100) = 69 frames if checked against context.sampleRate.
            const loaded = await store.load(1, 'wave-1', context as unknown as BaseAudioContext, true);
            expect(loaded).not.toBeNull();
            expect(context.decodeAudioData).not.toHaveBeenCalled();
            expect(loaded?.buffer.sampleRate).toBe(44_100);
            expect(loaded?.buffer.length).toBe(64);
            expect(loaded?.buffer.getChannelData(0)[0]).toBeCloseTo(0.5);
            expect(loaded?.buffer.getChannelData(0)[1]).toBeCloseTo(-0.5);
        } finally {
            await store.dispose();
        }
    });

    it('decodes speculative OfflineAudioContext prefetch directly via decodeRiffWavePcm', async () => {
        const samples = Array.from({ length: 64 }, (_, index) => (index % 2 === 0 ? 8_192 : -8_192));
        const wav = pcm16Wav(samples, 44_100);
        const offlineDecode = vi.fn(async () => {
            throw new Error('decodeAudioData should not be called for valid RIFF/WAVE PCM');
        });
        class StubOfflineAudioContext {
            readonly sampleRate: number;
            constructor(_channels: number, _length: number, sampleRate: number) {
                this.sampleRate = sampleRate;
            }
            readonly createBuffer = mockBufferContext(44_100).createBuffer;
            readonly decodeAudioData = offlineDecode;
        }
        vi.stubGlobal('OfflineAudioContext', StubOfflineAudioContext);
        const transport = {
            audioIdentity: () => ({ ...initialIdentity }),
            prepareAuditionBundle: vi.fn(async () => ({
                ...initialIdentity,
                auditionId: 'asset-prefetch',
                contentSizeBytes: wav.byteLength,
                clips: [
                    {
                        objectId: 'wave-1',
                        direction: 'FORWARD',
                        looping: false,
                        warnings: [],
                        lanes: [
                            {
                                role: 'MONO',
                                sourceObjectId: 'wave-1',
                                sampleRate: 44_100,
                                sampleWidthBytes: 2,
                                frameCount: samples.length,
                                contentOffsetBytes: 0,
                                wavSizeBytes: wav.byteLength,
                                loopStartFrame: 0,
                                loopLengthFrames: 0,
                            },
                        ],
                    },
                ],
            })),
            readAuditionContent: vi.fn(async () => wav.buffer.slice(0)),
            deleteAudition: vi.fn(async () => {}),
        };
        const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {});
        try {
            const loaded = await store.load(1, 'wave-1', undefined, true);
            expect(loaded).not.toBeNull();
            expect(offlineDecode).not.toHaveBeenCalled();
            expect(loaded?.buffer.sampleRate).toBe(44_100);
            expect(loaded?.buffer.length).toBe(64);
            expect(loaded?.buffer.getChannelData(0)[0]).toBeCloseTo(0.25);
        } finally {
            await store.dispose();
            vi.unstubAllGlobals();
        }
    });

    it('accounts for native frame count in working-set budget when source rate exceeds output rate', async () => {
        const frameCount = 1_000;
        const wavSizeBytes = 44 + frameCount * 2;
        const context = mockBufferContext(48_000);
        const transport = {
            audioIdentity: () => ({ ...initialIdentity }),
            prepareAuditionBundle: vi.fn(async () => ({
                ...initialIdentity,
                auditionId: 'asset-96k',
                contentSizeBytes: wavSizeBytes,
                clips: [
                    {
                        objectId: 'wave-96k',
                        direction: 'FORWARD',
                        looping: false,
                        warnings: [],
                        lanes: [
                            {
                                role: 'MONO',
                                sourceObjectId: 'wave-96k',
                                sampleRate: 96_000,
                                sampleWidthBytes: 2,
                                frameCount,
                                contentOffsetBytes: 0,
                                wavSizeBytes,
                                loopStartFrame: 0,
                                loopLengthFrames: 0,
                            },
                        ],
                    },
                ],
            })),
            readAuditionContent: vi.fn(async () => new ArrayBuffer(wavSizeBytes)),
            deleteAudition: vi.fn(async () => {}),
        };
        // Resampled 48 kHz estimate would be 2044 + 500*4 = 4044 bytes, whereas native 96 kHz is 2044 + 1000*4 = 6044 bytes.
        const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {
            maximumWorkingSetBytes: 5_000,
        });
        try {
            await expect(store.load(1, 'wave-96k', context as unknown as BaseAudioContext, false)).rejects.toThrow(
                'too large to audition safely',
            );
            expect(transport.readAuditionContent).not.toHaveBeenCalled();
            expect(transport.deleteAudition).toHaveBeenCalledWith('asset-96k');
        } finally {
            await store.dispose();
        }
    });

    it('rejects a direct RIFF/WAVE payload whose header disagrees with the lane descriptor', async () => {
        const wav = pcm16Wav([16_384, 0, 0, 0], 22_050);
        const context = mockBufferContext(48_000);
        const transport = {
            audioIdentity: () => ({ ...initialIdentity }),
            prepareAuditionBundle: vi.fn(async () => ({
                ...initialIdentity,
                auditionId: 'asset-mismatch',
                contentSizeBytes: wav.byteLength,
                clips: [
                    {
                        objectId: 'wave-1',
                        direction: 'FORWARD',
                        looping: false,
                        warnings: [],
                        lanes: [
                            {
                                role: 'MONO',
                                sourceObjectId: 'wave-1',
                                sampleRate: 44_100,
                                sampleWidthBytes: 2,
                                frameCount: 4,
                                contentOffsetBytes: 0,
                                wavSizeBytes: wav.byteLength,
                                loopStartFrame: 0,
                                loopLengthFrames: 0,
                            },
                        ],
                    },
                ],
            })),
            readAuditionContent: vi.fn(async () => wav.buffer.slice(0)),
            deleteAudition: vi.fn(async () => {}),
        };
        const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {});
        try {
            await expect(store.load(1, 'wave-1', context as unknown as BaseAudioContext, false)).rejects.toThrow(
                'does not match the audition descriptor',
            );
            expect(transport.deleteAudition).toHaveBeenCalledWith('asset-mismatch');
        } finally {
            await store.dispose();
        }
    });

    it('preserves native sample rate when combining stereo PCM lanes and falls back when lane rates differ', async () => {
        const left = pcm16Wav([16_384, 0, 0, 0], 44_100);
        const rightSame = pcm16Wav([-16_384, 0, 0, 0], 44_100);
        const rightDiff = pcm16Wav([-16_384, 0, 0, 0], 22_050);

        const concat = (a: Uint8Array, b: Uint8Array) => {
            const combined = new Uint8Array(a.byteLength + b.byteLength);
            combined.set(a, 0);
            combined.set(b, a.byteLength);
            return combined.buffer;
        };

        const runCase = async (right: Uint8Array, rightRate: number) => {
            const context = mockBufferContext(48_000);
            const transport = {
                audioIdentity: () => ({ ...initialIdentity }),
                prepareAuditionBundle: vi.fn(async () => ({
                    ...initialIdentity,
                    auditionId: 'asset-stereo',
                    contentSizeBytes: left.byteLength + right.byteLength,
                    clips: [
                        {
                            objectId: 'sample-1',
                            direction: 'FORWARD',
                            looping: false,
                            warnings: [],
                            lanes: [
                                {
                                    role: 'LEFT',
                                    sourceObjectId: 'wave-l',
                                    sampleRate: 44_100,
                                    sampleWidthBytes: 2,
                                    frameCount: 4,
                                    contentOffsetBytes: 0,
                                    wavSizeBytes: left.byteLength,
                                    loopStartFrame: 0,
                                    loopLengthFrames: 0,
                                },
                                {
                                    role: 'RIGHT',
                                    sourceObjectId: 'wave-r',
                                    sampleRate: rightRate,
                                    sampleWidthBytes: 2,
                                    frameCount: 4,
                                    contentOffsetBytes: left.byteLength,
                                    wavSizeBytes: right.byteLength,
                                    loopStartFrame: 0,
                                    loopLengthFrames: 0,
                                },
                            ],
                        },
                    ],
                })),
                readAuditionContent: vi.fn(async () => concat(left, right)),
                deleteAudition: vi.fn(async () => {}),
            };
            const store = new AuditionAssetStore(transport as unknown as ImageTransport, () => {}, {});
            try {
                const loaded = await store.load(1, 'sample-1', context as unknown as BaseAudioContext, false);
                return { loaded, decodeCalls: context.decodeAudioData.mock.calls.length };
            } finally {
                await store.dispose();
            }
        };

        const matched = await runCase(rightSame, 44_100);
        expect(matched.decodeCalls).toBe(0);
        expect(matched.loaded?.buffer.numberOfChannels).toBe(2);
        expect(matched.loaded?.buffer.sampleRate).toBe(44_100);
        expect(matched.loaded?.buffer.getChannelData(0)[0]).toBeCloseTo(0.5);
        expect(matched.loaded?.buffer.getChannelData(1)[0]).toBeCloseTo(-0.5);

        const mismatched = await runCase(rightDiff, 22_050);
        expect(mismatched.decodeCalls).toBe(2);
        expect(mismatched.loaded?.buffer.numberOfChannels).toBe(2);
        expect(mismatched.loaded?.buffer.sampleRate).toBe(48_000);
    });
});
