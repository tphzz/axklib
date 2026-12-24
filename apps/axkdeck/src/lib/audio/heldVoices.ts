import { reportDiagnostic } from '../diagnostics';
import { userFacingMessage } from '../userFacingMessage';
import type { AuditionState } from './auditionTypes';

export interface PreparedVoice {
    buffer: AudioBuffer;
    start: number;
    length: number;
    speed: number;
    gain: number;
    pan: number;
    loop: boolean;
    loopStart: number;
    loopEnd: number;
    stopAfter?: number | null;
}
export type PrepareVoices = (context: AudioContext, signal: AbortSignal) => Promise<PreparedVoice[]>;
interface VoiceNodes {
    source: AudioBufferSourceNode;
    gain: GainNode;
    pan: StereoPannerNode;
    loop: boolean;
    gainValue: number;
}
interface VoiceRequest {
    token: string;
    sessionId: number;
    abort: AbortController;
    nodes: VoiceNodes[];
    released: boolean;
    startedAt: number | null;
}

const resumeTimeoutMs = 1500;
const startLeadSeconds = 0.01;
const fadeSeconds = 0.005;
const minimumLoopAuditionSeconds = 0.18;

async function resumeWithin(context: AudioContext, timeoutMs = resumeTimeoutMs): Promise<void> {
    let timer: ReturnType<typeof setTimeout> | undefined;
    try {
        await Promise.race([
            context.resume(),
            new Promise<void>((resolve) => {
                timer = setTimeout(resolve, timeoutMs);
            }),
        ]);
    } finally {
        clearTimeout(timer);
    }
}

function isLinuxDesktopWebview(): boolean {
    if (typeof window === 'undefined' || !('__TAURI_INTERNALS__' in window)) return false;
    const platform = typeof navigator !== 'undefined' ? navigator.platform || '' : '';
    const ua = typeof navigator !== 'undefined' ? navigator.userAgent || '' : '';
    return /Linux/i.test(platform || ua) && !/Android/i.test(ua);
}

export class HeldVoices {
    private request: VoiceRequest | null = null;
    get sessionId(): number | undefined {
        return this.request?.sessionId;
    }
    constructor(
        private readonly context: () => AudioContext,
        private readonly claim: () => void,
        private readonly update: (state: AuditionState) => void,
    ) {}
    unlock(): void {
        // WebKitGTK configures AutoplayPolicy::Allow and synchronously opens a GStreamer
        // audio sink in `new AudioContext()`, which blocks the web process if the Linux
        // audio daemon is wedged. Defer AudioContext creation until actual playback.
        if (isLinuxDesktopWebview()) return;
        void this.context()
            .resume()
            .catch(() => {});
    }
    async play(sessionId: number, objectId: string, token: string, prepare: PrepareVoices): Promise<void> {
        this.stop();
        this.claim();
        const request: VoiceRequest = {
            token,
            sessionId,
            abort: new AbortController(),
            nodes: [],
            released: false,
            startedAt: null,
        };
        this.request = request;
        this.update({ objectId, status: 'preparing', playheadFrame: 0, mapping: true });
        reportDiagnostic('mapping_playback_requested', { source: 'audio', sessionId, objectId, token }, 'debug');
        try {
            const context = this.context();
            // Resume before starting network work; bound the wait so a suspended background window fails clearly.
            const resumed = resumeWithin(context);
            const [, voices] = await Promise.all([resumed, prepare(context, request.abort.signal)]);
            if (this.request !== request || request.abort.signal.aborted) return;
            if (!voices.length) {
                reportDiagnostic(
                    'mapping_playback_empty',
                    { source: 'audio', sessionId, objectId, token, contextState: context.state },
                    'debug',
                );
                this.stop(token);
                return;
            }
            if (context.state !== 'running')
                throw new Error('Audio output could not start. Activate audio in the main window and try again.');
            if (
                voices.some((voice) => {
                    const epsilon = voice.buffer.sampleRate > 0 ? 0.5 / voice.buffer.sampleRate : 1e-6;
                    return (
                        ![
                            voice.start,
                            voice.length,
                            voice.speed,
                            voice.gain,
                            voice.pan,
                            voice.loopStart,
                            voice.loopEnd,
                        ].every(Number.isFinite) ||
                        voice.start < 0 ||
                        voice.length <= 0 ||
                        voice.start + voice.length > voice.buffer.duration + epsilon ||
                        voice.speed <= 0 ||
                        voice.gain < 0 ||
                        Math.abs(voice.pan) > 1 ||
                        (voice.loop &&
                            (voice.loopStart < 0 ||
                                voice.loopEnd <= voice.loopStart ||
                                voice.loopEnd > voice.buffer.duration + epsilon)) ||
                        (voice.stopAfter != null && (!Number.isFinite(voice.stopAfter) || voice.stopAfter <= 0))
                    );
                })
            )
                throw new Error('A matching voice has invalid preview settings; no partial group was played.');
            for (const voice of voices) {
                const source = context.createBufferSource(),
                    gain = context.createGain(),
                    pan = context.createStereoPanner();
                request.nodes.push({ source, gain, pan, loop: voice.loop, gainValue: voice.gain });
                source.buffer = voice.buffer;
                source.playbackRate.value = voice.speed;
                source.loop = voice.loop;
                source.loopStart = Math.min(voice.loopStart, voice.buffer.duration);
                source.loopEnd = Math.min(voice.loopEnd, voice.buffer.duration);
                pan.pan.value = voice.pan;
                source.connect(gain).connect(pan).connect(context.destination);
                source.onended = () => {
                    source.disconnect();
                    gain.disconnect();
                    pan.disconnect();
                    request.nodes = request.nodes.filter((node) => node.source !== source);
                    if (this.request === request && !request.nodes.length) this.stop(token);
                };
            }
            // Every voice is validated and allocated before any is scheduled.
            const when = context.currentTime + startLeadSeconds;
            request.startedAt = when;
            request.nodes.forEach((node, index) => {
                const voice = voices[index]!;
                const start = Math.min(voice.start, voice.buffer.duration);
                const length = Math.min(voice.length, Math.max(0, voice.buffer.duration - start));
                node.gain.gain.value = 0;
                node.gain.gain.setValueAtTime(0, context.currentTime);
                node.gain.gain.setValueAtTime(0, when);
                node.gain.gain.linearRampToValueAtTime(voice.gain, when + fadeSeconds);
                if (voice.loop) node.source.start(when, start);
                else node.source.start(when, start, length);
                if (voice.stopAfter !== undefined && voice.stopAfter !== null) node.source.stop(when + voice.stopAfter);
            });
            reportDiagnostic(
                'mapping_playback_scheduled',
                {
                    source: 'audio',
                    sessionId,
                    objectId,
                    token,
                    voiceCount: voices.length,
                    contextState: context.state,
                    outputSampleRate: context.sampleRate,
                    releasedBeforeStart: request.released,
                },
                'debug',
            );
            this.update({ objectId, status: 'playing', playheadFrame: 0, mapping: true });
            if (request.released) this.applyRelease(request);
        } catch (error) {
            if (this.request !== request || request.abort.signal.aborted) return;
            const message = userFacingMessage(error);
            reportDiagnostic(
                'mapping_playback_failed',
                { source: 'audio', sessionId, objectId, token, message },
                'warn',
            );
            this.stop(token);
            this.update({
                objectId,
                status: 'failed',
                playheadFrame: 0,
                mapping: true,
                error: message,
            });
        }
    }
    release(token: string): void {
        const request = this.request;
        if (!request || request.token !== token || request.released) return;
        request.released = true;
        if (request.startedAt !== null) this.applyRelease(request);
    }
    private applyRelease(request: VoiceRequest): void {
        if (this.request !== request || request.startedAt === null) return;
        const looping = request.nodes.filter((node) => node.loop);
        if (!looping.length) return;
        const now = looping[0]!.source.context.currentTime;
        const minimumStop = request.startedAt + minimumLoopAuditionSeconds;
        if (now >= minimumStop && looping.length === request.nodes.length) {
            this.stop(request.token);
            return;
        }
        const stopAt = Math.max(minimumStop, now + fadeSeconds);
        const immediateFade = stopAt <= now + fadeSeconds + 1e-6;
        for (const node of looping) {
            if (immediateFade) {
                node.gain.gain.cancelScheduledValues(now);
                node.gain.gain.setValueAtTime(node.gain.gain.value, now);
            } else {
                const fadeStart = Math.max(request.startedAt + fadeSeconds, stopAt - fadeSeconds);
                node.gain.gain.setValueAtTime(node.gainValue, fadeStart);
            }
            node.gain.gain.linearRampToValueAtTime(0, stopAt);
            try {
                node.source.stop(stopAt);
            } catch {
                node.source.disconnect();
                node.gain.disconnect();
                node.pan.disconnect();
            }
        }
    }
    stop(token?: string): void {
        const request = this.request;
        if (!request || (token !== undefined && token !== request.token)) return;
        this.request = null;
        request.abort.abort();
        for (const node of request.nodes) {
            const now = node.source.context.currentTime;
            node.gain.gain.cancelScheduledValues(now);
            node.gain.gain.setValueAtTime(node.gain.gain.value, now);
            node.gain.gain.linearRampToValueAtTime(0, now + fadeSeconds);
            node.source.onended = () => {
                node.source.disconnect();
                node.gain.disconnect();
                node.pan.disconnect();
            };
            try {
                node.source.stop(now + fadeSeconds);
            } catch {
                node.source.disconnect();
                node.gain.disconnect();
                node.pan.disconnect();
            }
        }
        this.update({ objectId: null, status: 'idle', playheadFrame: 0 });
    }
}
