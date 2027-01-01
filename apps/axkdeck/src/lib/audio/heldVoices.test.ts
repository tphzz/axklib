import { describe, expect, it, vi } from 'vitest';
import { HeldVoices, type PreparedVoice } from './heldVoices';

function setup() {
    const parameter = () => ({
        value: 1,
        setValueAtTime: vi.fn(),
        linearRampToValueAtTime: vi.fn(),
        cancelScheduledValues: vi.fn(),
    });
    const nodes: any[] = [];
    const context = {
        currentTime: 1,
        state: 'running',
        resume: vi.fn().mockResolvedValue(undefined),
        destination: {},
        createBufferSource: () => {
            const source = {
                context,
                playbackRate: parameter(),
                connect: vi.fn(() => gain),
                disconnect: vi.fn(),
                start: vi.fn(),
                stop: vi.fn(),
            };
            nodes.push(source);
            return source;
        },
        createGain: () => gain,
        createStereoPanner: () => pan,
    };
    const pan = { pan: parameter(), connect: vi.fn(() => context.destination), disconnect: vi.fn() };
    const gain = { gain: parameter(), connect: vi.fn(() => pan), disconnect: vi.fn() };
    const update = vi.fn(),
        held = new HeldVoices(
            () => context as unknown as AudioContext,
            () => held.stop(),
            update,
        );
    const voice: PreparedVoice = {
        buffer: { duration: 2 } as AudioBuffer,
        start: 0.1,
        length: 1,
        speed: 2,
        gain: 0.4,
        pan: -0.5,
        loop: true,
        loopStart: 0.2,
        loopEnd: 0.7,
    };
    return { held, context, nodes, gain, update, voice };
}
describe('layered held voice output', () => {
    it('starts every matching voice together with individual pitch and loop settings', async () => {
        const { held, context, nodes, gain, update, voice } = setup();
        await held.play(1, 'program', 'first', async () => [voice, { ...voice, speed: 1, loop: false }]);
        expect(context.resume).toHaveBeenCalledOnce();
        expect(gain.gain.value).toBe(0);
        expect(gain.gain.setValueAtTime).toHaveBeenCalledWith(0, 1);
        expect(gain.gain.setValueAtTime).toHaveBeenCalledWith(0, 1.01);
        expect(nodes).toHaveLength(2);
        expect(nodes[0].start).toHaveBeenCalledWith(1.01, 0.1);
        expect(nodes[1].start).toHaveBeenCalledWith(1.01, 0.1, 1);
        expect(nodes[0].playbackRate.value).toBe(2);
        expect(nodes[1].playbackRate.value).toBe(1);
        expect(update).toHaveBeenLastCalledWith({
            objectId: 'program',
            status: 'playing',
            playheadFrame: 0,
            mapping: true,
        });
        held.stop('first');
        expect(nodes.every((node) => node.stop.mock.calls.length === 1)).toBe(true);
    });
    it('cancels preparation before release and does not allow stale releases to stop a replacement', async () => {
        const { held, nodes, voice } = setup();
        let complete!: (voices: PreparedVoice[]) => void;
        const first = held.play(1, 'program', 'first', async (_, signal) => {
            await new Promise<void>((resolve) => {
                complete = () => resolve();
            });
            signal.throwIfAborted();
            return [voice];
        });
        held.stop('first');
        complete([]);
        await first;
        expect(nodes).toHaveLength(0);
        await held.play(1, 'program', 'second', async () => [voice]);
        held.stop('first');
        expect(nodes[0].stop).not.toHaveBeenCalled();
        held.stop();
    });
    it('schedules the shared onset after all voice nodes have been allocated', async () => {
        const { held, context, nodes, voice } = setup();
        const allocate = context.createBufferSource;
        context.createBufferSource = () => {
            context.currentTime += 0.02;
            return allocate();
        };
        await held.play(1, 'program', 'slow-allocation', async () => [voice, voice]);
        const when = context.currentTime + 0.01;
        expect(nodes[0].start).toHaveBeenCalledWith(when, voice.start);
        expect(nodes[1].start).toHaveBeenCalledWith(when, voice.start);
        held.stop();
    });
    it('does not start any voice when preparation rejects', async () => {
        const { held, nodes, update } = setup();
        await held.play(1, 'program', 'first', async () => {
            throw new Error('Unsupported member');
        });
        expect(nodes).toHaveLength(0);
        expect(update).toHaveBeenLastCalledWith(
            expect.objectContaining({ status: 'failed', error: 'Unsupported member' }),
        );
    });
    it('validates the whole group before scheduling any output', async () => {
        const { held, nodes, update, voice } = setup();
        await held.play(1, 'program', 'invalid', async () => [voice, { ...voice, gain: NaN }]);
        expect(nodes.every((node) => !node.start.mock.calls.length)).toBe(true);
        expect(update).toHaveBeenLastCalledWith(expect.objectContaining({ status: 'failed' }));
    });
    it('lets one-shots finish after a quick click release during preparation and enforces minimum preview for loops', async () => {
        const { held, context, nodes, voice } = setup();
        let finishOneShot!: () => void;
        const oneShotPlay = held.play(1, 'sample', 'oneshot', async () => {
            await new Promise<void>((resolve) => {
                finishOneShot = resolve;
            });
            return [{ ...voice, loop: false }];
        });
        held.release('oneshot');
        finishOneShot();
        await oneShotPlay;
        expect(nodes).toHaveLength(1);
        expect(nodes[0].start).toHaveBeenCalledWith(1.01, 0.1, 1);
        expect(nodes[0].stop).not.toHaveBeenCalled();

        let finishLoop!: () => void;
        const loopPlay = held.play(1, 'sample', 'loop-quick', async () => {
            await new Promise<void>((resolve) => {
                finishLoop = resolve;
            });
            return [voice];
        });
        held.release('loop-quick');
        finishLoop();
        await loopPlay;
        expect(nodes).toHaveLength(2);
        expect(nodes[1].start).toHaveBeenCalledWith(1.01, 0.1);
        expect(nodes[1].stop).toHaveBeenCalledWith(expect.closeTo(1.19, 5));

        context.currentTime = 2;
        await held.play(1, 'sample', 'loop-held', async () => [voice]);
        context.currentTime = 2.5;
        held.release('loop-held');
        expect(nodes[2].stop).toHaveBeenCalledWith(expect.closeTo(2.505, 5));
    });
    it('bounds a hanging AudioContext resume and tolerates 1-ULP buffer duration rounding', async () => {
        vi.useFakeTimers();
        try {
            const { held, context, nodes, update, voice } = setup();
            context.state = 'suspended';
            context.resume = vi.fn(() => new Promise<void>(() => {}));
            const play = held.play(1, 'sample', 'suspended', async () => [voice]);
            await vi.advanceTimersByTimeAsync(350);
            expect(update).not.toHaveBeenCalledWith(expect.objectContaining({ status: 'failed' }));
            await vi.advanceTimersByTimeAsync(1200);
            await play;
            expect(nodes).toHaveLength(0);
            expect(update).toHaveBeenLastCalledWith(
                expect.objectContaining({ status: 'failed', error: expect.stringContaining('Activate audio') }),
            );

            context.state = 'running';
            context.resume = vi.fn().mockResolvedValue(undefined);
            const buffer = { duration: 1, sampleRate: 44100 } as AudioBuffer;
            await held.play(1, 'sample', 'rounding', async () => [
                {
                    ...voice,
                    buffer,
                    start: 0.3,
                    length: 0.7 + 1e-12,
                    loopStart: 0.3,
                    loopEnd: 1 + 1e-12,
                },
            ]);
            expect(nodes).toHaveLength(1);
            expect(nodes[0].loopEnd).toBe(1);
            held.stop();
        } finally {
            vi.useRealTimers();
        }
    });
    it('unlocks AudioContext on non-Linux-desktop platforms and defers AudioContext creation on Linux desktop WebKitGTK', () => {
        const { held, context } = setup();
        held.unlock();
        expect(context.resume).toHaveBeenCalledTimes(1);

        const originalPlatform = Object.getOwnPropertyDescriptor(navigator, 'platform');
        const originalUserAgent = Object.getOwnPropertyDescriptor(navigator, 'userAgent');
        const hadTauri = '__TAURI_INTERNALS__' in window;
        const originalTauri = (window as unknown as Record<string, unknown>).__TAURI_INTERNALS__;
        try {
            Object.defineProperty(window, '__TAURI_INTERNALS__', {
                value: {},
                configurable: true,
                writable: true,
            });
            Object.defineProperty(navigator, 'platform', { value: 'Linux x86_64', configurable: true });
            Object.defineProperty(navigator, 'userAgent', {
                value: 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15',
                configurable: true,
            });
            const lazyContext = vi.fn(() => context as unknown as AudioContext);
            const linuxHeld = new HeldVoices(lazyContext, () => {}, vi.fn());
            linuxHeld.unlock();
            expect(lazyContext).not.toHaveBeenCalled();

            Object.defineProperty(navigator, 'platform', { value: 'MacIntel', configurable: true });
            Object.defineProperty(navigator, 'userAgent', {
                value: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15',
                configurable: true,
            });
            linuxHeld.unlock();
            expect(lazyContext).toHaveBeenCalledTimes(1);
            expect(context.resume).toHaveBeenCalledTimes(2);
        } finally {
            if (originalPlatform) Object.defineProperty(navigator, 'platform', originalPlatform);
            else delete (navigator as unknown as Record<string, unknown>).platform;
            if (originalUserAgent) Object.defineProperty(navigator, 'userAgent', originalUserAgent);
            else delete (navigator as unknown as Record<string, unknown>).userAgent;
            if (hadTauri) {
                Object.defineProperty(window, '__TAURI_INTERNALS__', {
                    value: originalTauri,
                    configurable: true,
                    writable: true,
                });
            } else {
                delete (window as unknown as Record<string, unknown>).__TAURI_INTERNALS__;
            }
        }
    });
});
