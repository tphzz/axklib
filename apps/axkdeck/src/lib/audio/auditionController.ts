import { audioDiagnosticsEnabled, reportDiagnostic, type DiagnosticLevel } from '../diagnostics';
import { AxklibApiError } from '../httpApiClient';
import type { AudioIdentity, ImageTransport } from '../transport';
import { userFacingMessage } from '../userFacingMessage';
import { AuditionAssetStore, isAbortError } from './auditionAssetStore';
import { initialPlaybackFrame, playbackFrameAtTime, playbackOffsetSeconds } from './playbackTimeline';
import type {
    AuditionControllerOptions,
    AuditionDiagnosticEvent,
    AuditionDiagnosticSink,
    AuditionSequenceResult,
    AuditionState,
    CachedAudition,
    PlaybackRun,
} from './auditionTypes';
import { planDirectPlayback } from './directPlaybackSchedule';
import { bufferLevelSummary } from './bufferLevels';
import { audibleContextTime, finishAfterOutput } from './audibleCompletion';
import type {
    ActivePlayback,
    ActiveSequence,
    SequenceCompletion,
    OutputContextAccess,
    ScheduledSequenceSegment,
} from './auditionPlaybackState';
import { HeldVoices, type PrepareVoices } from './heldVoices';
import { sameAudioIdentity } from './audioIdentity';

export type {
    AuditionControllerOptions,
    AuditionDiagnosticEvent,
    AuditionSequenceResult,
    AuditionState,
} from './auditionTypes';

const startLeadSeconds = 0.01;
const fadeSeconds = 0.005;
const minimumForwardLoopSequenceSeconds = 0.5;

function monotonicNow(): number {
    return globalThis.performance?.now() ?? Date.now();
}

function newPlaybackId(): string {
    return globalThis.crypto?.randomUUID?.() ?? `playback-${Date.now()}-${Math.random().toString(16).slice(2)}`;
}

function defaultDiagnosticSink({ event, level, ...fields }: AuditionDiagnosticEvent): void {
    reportDiagnostic(event, { ...fields, source: 'audio' }, level === 'info' ? 'debug' : level);
}

export class AuditionController {
    private readonly assets: AuditionAssetStore;
    private context?: AudioContext;
    private active?: ActivePlayback;
    private sequence?: ActiveSequence;
    private sequenceCompletion?: SequenceCompletion;
    private generation = 0;
    private sequenceGeneration = 0;
    private run?: PlaybackRun;
    private readonly voices: HeldVoices;

    constructor(
        private readonly transport: ImageTransport,
        private readonly update: (state: AuditionState) => void,
        private readonly diagnostic: AuditionDiagnosticSink = defaultDiagnosticSink,
        private readonly detailedDiagnosticsEnabled: () => boolean = audioDiagnosticsEnabled,
        options: AuditionControllerOptions = {},
    ) {
        this.assets = new AuditionAssetStore(transport, (run, event, fields) => this.emit(run, event, fields), options);
        this.voices = new HeldVoices(
            () => this.ensureContext().context,
            () => void this.stop(),
            update,
        );
    }

    playVoices(sessionId: number, objectId: string, token: string, prepare: PrepareVoices): Promise<void> {
        return this.voices.play(sessionId, objectId, token, prepare);
    }
    releaseVoices(token?: string, immediate = false): void {
        if (immediate) this.voices.stop(token);
        else if (token) this.voices.release(token);
    }
    unlock(): void {
        this.voices.unlock();
    }

    async prefetch(sessionId: number, objectId: string): Promise<void> {
        const key = this.assets.key(sessionId, objectId);
        this.assets.cancelSpeculativeExcept(key);
        try {
            await this.assets.load(sessionId, objectId, undefined, true);
        } catch (error) {
            if (!isAbortError(error) && this.detailedDiagnosticsEnabled()) {
                reportDiagnostic('audio_prefetch_failed', { objectId, message: String(error) }, 'warn');
            }
        }
    }

    cancelPrefetch(): void {
        this.assets.cancelSpeculative();
    }

    async play(
        sessionId: number,
        objectId: string,
        prepare?: (context: AudioContext, signal: AbortSignal) => Promise<CachedAudition>,
    ): Promise<void> {
        this.sequenceGeneration += 1;
        this.cancelSequenceCompletion();
        await this.playOne(sessionId, objectId, prepare);
    }

    playSequence(
        sessionId: number,
        objectIds: readonly string[],
        oncomplete: (result: AuditionSequenceResult) => void = () => undefined,
        sequenceObjectId?: string,
        sequenceLabel = 'Sample Bank',
    ): void {
        const sequenceGeneration = ++this.sequenceGeneration;
        this.cancelSequenceCompletion();
        this.sequenceCompletion = { generation: sequenceGeneration, memberCount: objectIds.length, oncomplete };
        if (objectIds.length === 0) {
            this.generation += 1;
            this.assets.cancelActiveRequest();
            this.releaseActive('replaced');
            this.releaseSequence('replaced');
            this.run = undefined;
            this.update({ objectId: null, status: 'idle', playheadFrame: 0 });
            this.settleSequence(sequenceGeneration, { status: 'completed', playedCount: 0, skippedCount: 0 });
            return;
        }
        void this.prepareAndStartSequence(sessionId, objectIds, sequenceGeneration, sequenceObjectId, sequenceLabel);
    }

    private async prepareAndStartSequence(
        sessionId: number,
        objectIds: readonly string[],
        sequenceGeneration: number,
        sequenceObjectId?: string,
        sequenceLabel = 'Sample Bank',
    ): Promise<void> {
        const generation = ++this.generation;
        this.assets.cancelActiveRequest();
        this.releaseActive('replaced');
        this.releaseSequence('replaced');
        this.voices.stop();
        const firstObjectId = objectIds[0]!;
        const run: PlaybackRun = {
            id: newPlaybackId(),
            objectId: sequenceObjectId ?? firstObjectId,
            startedAt: monotonicNow(),
            diagnosticsEnabled: this.detailedDiagnosticsEnabled(),
            oneShot: true,
        };
        this.run = run;
        this.emit(run, 'sequence_requested', { sessionId, memberCount: objectIds.length });
        this.update({ objectId: firstObjectId, status: 'preparing', playheadFrame: 0 });

        let failedObjectId = firstObjectId;
        try {
            const identity = { ...this.transport.audioIdentity(sessionId) };
            const output = this.ensureContext();
            const context = output.context;
            const resumed = this.resumeContext(output, run);
            const loading = this.assets.loadSequence(sessionId, objectIds, context, run, sequenceLabel);
            const [, entries] = await Promise.all([resumed, loading]);
            this.assets.finishRequest();
            if (generation !== this.generation || sequenceGeneration !== this.sequenceGeneration) return;
            const retainedDecodedBytes = entries.reduce((total, entry) => total + entry.weightBytes, 0);
            this.emit(run, 'sequence_prepared', {
                memberCount: entries.length,
                decodedBytes: retainedDecodedBytes,
                preparationDurationMs: Math.round(monotonicNow() - run.startedAt),
            });
            this.assertAudioIdentity(sessionId, identity);
            this.startSequence(entries, run, context, sequenceGeneration, sequenceLabel);
        } catch (error) {
            if (
                generation !== this.generation ||
                sequenceGeneration !== this.sequenceGeneration ||
                isAbortError(error)
            ) {
                return;
            }
            this.assets.finishRequest();
            const message = userFacingMessage(error);
            const typed = this.typedError(error);
            if (typed.errorContext && typeof typed.errorContext === 'object' && 'objectId' in typed.errorContext) {
                const contextObjectId = (typed.errorContext as { objectId?: unknown }).objectId;
                if (typeof contextObjectId === 'string') failedObjectId = contextObjectId;
            }
            this.emit(run, 'sequence_failed', { message, failedObjectId }, 'error');
            this.releaseSequence('failed');
            this.run = undefined;
            await this.discardOutputContext('failed', run);
            this.update({
                objectId: failedObjectId,
                status: 'failed',
                playheadFrame: 0,
                error: message,
                ...typed,
            });
            this.settleSequence(sequenceGeneration, {
                status: 'failed',
                playedCount: 0,
                skippedCount: objectIds.length,
                error: message,
                ...typed,
                failedObjectId,
            });
        }
    }

    private async playOne(
        sessionId: number,
        objectId: string,
        prepare?: (context: AudioContext, signal: AbortSignal) => Promise<CachedAudition>,
    ): Promise<void> {
        const generation = ++this.generation;
        const requestKey = this.assets.key(sessionId, objectId);
        this.assets.cancelActiveRequest(requestKey);
        this.releaseActive('replaced');
        this.releaseSequence('replaced');
        this.voices.stop();
        const run: PlaybackRun = {
            id: newPlaybackId(),
            objectId,
            startedAt: monotonicNow(),
            diagnosticsEnabled: this.detailedDiagnosticsEnabled(),
            oneShot: false,
        };
        this.run = run;
        this.assets.beginRequest(requestKey);
        this.emit(run, 'playback_requested', { sessionId });
        this.update({ objectId, status: 'preparing', playheadFrame: 0, ...(prepare ? { draft: true } : {}) });

        try {
            const identity = { ...this.transport.audioIdentity(sessionId) };
            const output = this.ensureContext();
            const context = output.context;
            // Resume synchronously from the click handler before any network await.
            const resumed = this.resumeContext(output, run);
            const loaded = prepare
                ? prepare(context, this.assets.beginPreparedRequest(requestKey))
                : this.assets.load(sessionId, objectId, context, false, run);
            let [, entry] = await Promise.all([resumed, loaded]);
            if (generation !== this.generation) return;
            this.assertAudioIdentity(sessionId, identity);
            // An oversized speculative request may finish just as an explicit play promotes it.
            if (!entry) entry = await this.assets.load(sessionId, objectId, context, false, run);
            if (generation !== this.generation || !entry) return;
            this.assets.finishRequest();
            this.assertAudioIdentity(sessionId, identity);
            this.startPlayback(entry, initialPlaybackFrame(entry.descriptor), run, context);
        } catch (error) {
            if (generation !== this.generation || isAbortError(error)) return;
            await this.fail(error, objectId, run);
        }
    }

    private assertAudioIdentity(sessionId: number, expected: AudioIdentity): void {
        if (!sameAudioIdentity(expected, this.transport.audioIdentity(sessionId))) {
            throw new Error('Audio document changed before playback could start.');
        }
    }

    seek(frame: number): void {
        const active = this.active;
        const run = this.run;
        if (!active || !run) return;
        const clamped = Math.max(0, Math.min(active.entry.descriptor.frameCount - 1, Math.floor(frame)));
        this.emit(run, 'playback_seek_requested', { sourceFrame: clamped });
        this.releaseActive('seek');
        this.startPlayback(active.entry, clamped, run);
    }

    async stop(): Promise<void> {
        this.sequenceGeneration += 1;
        this.generation += 1;
        this.assets.cancelActiveRequest();
        this.cancelSequenceCompletion();
        const run = this.run;
        if (run) this.emit(run, 'playback_stop_requested');
        this.releaseActive('stopped');
        this.releaseSequence('stopped');
        this.voices.stop();
        this.run = undefined;
        this.update({ objectId: null, status: 'idle', playheadFrame: 0 });
    }

    async invalidateSession(sessionId: number): Promise<void> {
        if (
            this.active?.entry.sessionId === sessionId ||
            this.sequence?.segments.some((segment) => segment.entry.sessionId === sessionId) ||
            this.assets.hasActiveRequestForSession(sessionId) ||
            this.voices.sessionId === sessionId
        ) {
            await this.stop();
        }
        await this.assets.invalidateSession(sessionId);
    }

    async dispose(): Promise<void> {
        await this.stop();
        await this.assets.dispose();
        await this.discardOutputContext('disposed');
    }

    private ensureContext(): OutputContextAccess {
        if (this.context && this.context.state !== 'closed') {
            return { context: this.context, reused: true, creationDurationMs: 0 };
        }
        const started = monotonicNow();
        const context = new AudioContext({ latencyHint: 'playback' });
        this.context = context;
        return {
            context,
            reused: false,
            creationDurationMs: Math.round(monotonicNow() - started),
        };
    }

    private async resumeContext(output: OutputContextAccess, run: PlaybackRun): Promise<void> {
        const { context, reused, creationDurationMs } = output;
        this.emit(run, 'audio_context_ready', {
            state: context.state,
            reused,
            creationDurationMs,
            outputSampleRate: context.sampleRate,
            baseLatencySeconds: context.baseLatency,
            outputLatencySeconds: 'outputLatency' in context ? context.outputLatency : null,
        });
        const started = monotonicNow();
        await context.resume();
        this.emit(run, 'audio_context_resumed', {
            state: context.state,
            resumeDurationMs: Math.round(monotonicNow() - started),
        });
    }

    private startPlayback(entry: CachedAudition, sourceFrame: number, run: PlaybackRun, context = this.context): void {
        if (!context || context !== this.context || context.state === 'closed') {
            throw new Error('Audio output became unavailable before playback started');
        }
        const source = context.createBufferSource();
        const gain = context.createGain();
        source.buffer = entry.buffer;
        const schedule = planDirectPlayback(
            entry.descriptor,
            entry.buffer.duration,
            run.oneShot ? 'forced-one-shot' : 'interactive',
        );
        source.loop = schedule.loop;
        source.loopStart = schedule.loopStartSeconds;
        source.loopEnd = schedule.loopEndSeconds;
        source.connect(gain);
        gain.connect(entry.output ?? context.destination);
        const startTime = context.currentTime + startLeadSeconds;
        const stopTime = schedule.stopAfterSeconds === null ? null : startTime + schedule.stopAfterSeconds;
        gain.gain.value = 0;
        gain.gain.setValueAtTime(0, context.currentTime);
        gain.gain.setValueAtTime(0, startTime);
        gain.gain.linearRampToValueAtTime(1, startTime + fadeSeconds);
        if (stopTime !== null) {
            gain.gain.setValueAtTime(1, stopTime - fadeSeconds);
            gain.gain.linearRampToValueAtTime(0, stopTime);
        }
        const active: ActivePlayback = {
            entry,
            source,
            gain,
            startFrame: sourceFrame,
            startTime,
            endTime:
                stopTime ?? startTime + entry.buffer.duration - playbackOffsetSeconds(entry.descriptor, sourceFrame),
            timelineDescriptor: schedule.timeline,
        };
        this.active = active;
        source.onended = () => {
            source.disconnect();
            gain.disconnect();
            active.cancelCompletion = finishAfterOutput(
                active.endTime,
                () => this.audibleContextTime(),
                () => this.active === active,
                () => this.handleEnded(active, run),
            );
        };
        source.start(startTime, playbackOffsetSeconds(entry.descriptor, sourceFrame));
        if (stopTime !== null) source.stop(stopTime);
        if (run.diagnosticsEnabled) {
            this.emit(run, 'audio_buffer_levels', {
                ...bufferLevelSummary(entry.buffer),
                decodedFrames: entry.buffer.length,
                decodedChannels: entry.buffer.numberOfChannels,
                decodedSampleRate: entry.buffer.sampleRate,
            });
        }
        this.emit(run, 'playback_scheduled', {
            startLeadMs: startLeadSeconds * 1000,
            attackMs: fadeSeconds * 1000,
            sourceFrame,
            sourceOffsetSeconds: playbackOffsetSeconds(entry.descriptor, sourceFrame),
            loop: source.loop,
            previewMode: schedule.kind,
            naturalDurationSeconds: entry.buffer.duration,
            scheduledDurationSeconds: schedule.stopAfterSeconds ?? (schedule.loop ? null : entry.buffer.duration),
        });
        this.update({
            objectId: entry.objectId,
            status: 'playing',
            playheadFrame: sourceFrame,
            ...(entry.transient ? { draft: true } : {}),
        });
        this.scheduleCursor(active);
    }

    private startSequence(
        entries: readonly CachedAudition[],
        run: PlaybackRun,
        context: AudioContext,
        completionGeneration: number,
        sequenceLabel = 'Sample Bank',
    ): void {
        if (context !== this.context || context.state === 'closed')
            throw new Error(`Audio output became unavailable before ${sequenceLabel} playback started`);
        const gain = context.createGain();
        gain.connect(context.destination);
        const sequenceStart = context.currentTime + startLeadSeconds;
        gain.gain.value = 0;
        gain.gain.setValueAtTime(0, context.currentTime);
        gain.gain.setValueAtTime(0, sequenceStart);
        gain.gain.linearRampToValueAtTime(1, sequenceStart + fadeSeconds);

        let memberStart = sequenceStart;
        let naturalDurationSeconds = 0;
        let loopedMemberCount = 0;
        let extendedMemberCount = 0;
        const segments = entries.map((entry) => {
            if (!Number.isFinite(entry.buffer.duration) || entry.buffer.duration <= 0)
                throw new Error(`${sequenceLabel} member duration is invalid`);
            const source = context.createBufferSource();
            source.buffer = entry.buffer;
            const schedule = planDirectPlayback(entry.descriptor, entry.buffer.duration, 'interactive');
            source.loop = schedule.loop;
            source.loopStart = schedule.loopStartSeconds;
            source.loopEnd = schedule.loopEndSeconds;
            source.connect(gain);
            const startFrame = initialPlaybackFrame(entry.descriptor);
            const durationSeconds =
                schedule.stopAfterSeconds ??
                (schedule.loop
                    ? Math.max(entry.buffer.duration, minimumForwardLoopSequenceSeconds)
                    : entry.buffer.duration);
            naturalDurationSeconds += entry.buffer.duration;
            if (schedule.loop) loopedMemberCount += 1;
            if (durationSeconds > entry.buffer.duration) extendedMemberCount += 1;
            const segment: ScheduledSequenceSegment = {
                entry,
                source,
                startTime: memberStart,
                endTime: memberStart + durationSeconds,
                startFrame,
                timelineDescriptor: schedule.timeline,
            };
            memberStart = segment.endTime;
            return segment;
        });
        const sequence: ActiveSequence = { segments, gain, completionGeneration };
        this.sequence = sequence;
        for (const [index, segment] of segments.entries()) {
            segment.source.onended = () => {
                segment.source.disconnect();
                if (index === segments.length - 1)
                    sequence.cancelCompletion = finishAfterOutput(
                        segment.endTime,
                        () => this.audibleContextTime(),
                        () => this.sequence === sequence,
                        () => void this.handleSequenceEnded(sequence, run),
                    );
            };
            segment.source.start(segment.startTime);
            segment.source.stop(segment.endTime);
        }
        const scheduledDurationSeconds = memberStart - sequenceStart;
        this.emit(run, 'sequence_scheduled', {
            memberCount: segments.length,
            startLeadMs: startLeadSeconds * 1000,
            attackMs: fadeSeconds * 1000,
            durationSeconds: scheduledDurationSeconds,
            naturalDurationSeconds,
            scheduledDurationSeconds,
            loopedMemberCount,
            extendedMemberCount,
        });
        this.update({ objectId: entries[0]!.objectId, status: 'playing', playheadFrame: segments[0]!.startFrame });
        this.scheduleSequenceCursor(sequence, run);
    }

    private scheduleCursor(active: ActivePlayback): void {
        if (typeof requestAnimationFrame !== 'function') return;
        const tick = () => {
            if (this.active !== active) return;
            const elapsed = Math.max(0, this.audibleContextTime() - active.startTime);
            const frame = playbackFrameAtTime(active.timelineDescriptor, active.startFrame, elapsed);
            if (frame !== null) {
                this.update({
                    objectId: active.entry.objectId,
                    status: 'playing',
                    playheadFrame: frame,
                    ...(active.entry.transient ? { draft: true } : {}),
                });
            }
            active.animationFrame = requestAnimationFrame(tick);
        };
        active.animationFrame = requestAnimationFrame(tick);
    }

    private scheduleSequenceCursor(sequence: ActiveSequence, run: PlaybackRun): void {
        if (typeof requestAnimationFrame !== 'function') return;
        const tick = () => {
            if (this.sequence !== sequence) return;
            const audibleTime = this.audibleContextTime();
            const segment =
                sequence.segments.find((candidate) => audibleTime < candidate.endTime) ?? sequence.segments.at(-1);
            if (segment) {
                const elapsed = Math.max(0, audibleTime - segment.startTime);
                const frame = playbackFrameAtTime(segment.timelineDescriptor, segment.startFrame, elapsed);
                if (frame !== null) {
                    if (sequence.displayedObjectId !== segment.entry.objectId) {
                        sequence.displayedObjectId = segment.entry.objectId;
                        this.emit(run, 'sequence_member_changed', { memberObjectId: segment.entry.objectId });
                    }
                    this.update({ objectId: segment.entry.objectId, status: 'playing', playheadFrame: frame });
                }
            }
            sequence.animationFrame = requestAnimationFrame(tick);
        };
        sequence.animationFrame = requestAnimationFrame(tick);
    }

    private audibleContextTime(): number {
        return audibleContextTime(this.context);
    }

    private releaseActive(reason: string): void {
        this.voices.stop();
        const active = this.active;
        if (!active) return;
        this.active = undefined;
        active.cancelCompletion?.();
        if (active.animationFrame !== undefined && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(active.animationFrame);
        }
        const context = this.context;
        const stopTime = context ? context.currentTime + fadeSeconds : 0;
        if (context) {
            active.gain.gain.cancelScheduledValues(context.currentTime);
            active.gain.gain.setValueAtTime(active.gain.gain.value, context.currentTime);
            active.gain.gain.linearRampToValueAtTime(0, stopTime);
        }
        active.source.onended = () => {
            active.source.disconnect();
            active.gain.disconnect();
        };
        try {
            active.source.stop(stopTime);
        } catch {
            active.source.disconnect();
            active.gain.disconnect();
        }
        if (this.run) this.emit(this.run, 'playback_released', { reason, transient: active.entry.transient });
    }

    private releaseSequence(reason: string): void {
        const sequence = this.sequence;
        if (!sequence) return;
        this.sequence = undefined;
        sequence.cancelCompletion?.();
        if (sequence.animationFrame !== undefined && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(sequence.animationFrame);
        }
        const context = this.context;
        const stopTime = context ? context.currentTime + fadeSeconds : 0;
        if (context) {
            sequence.gain.gain.cancelScheduledValues(context.currentTime);
            sequence.gain.gain.setValueAtTime(sequence.gain.gain.value, context.currentTime);
            sequence.gain.gain.linearRampToValueAtTime(0, stopTime);
        }
        for (const segment of sequence.segments) {
            segment.source.onended = () => segment.source.disconnect();
            try {
                segment.source.stop(stopTime);
            } catch {
                segment.source.disconnect();
            }
        }
        if (this.run) this.emit(this.run, 'sequence_released', { reason, memberCount: sequence.segments.length });
    }

    private handleEnded(active: ActivePlayback, run: PlaybackRun): void {
        active.source.disconnect();
        active.gain.disconnect();
        if (this.active !== active) return;
        this.active = undefined;
        if (active.animationFrame !== undefined && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(active.animationFrame);
        }
        this.emit(run, 'playback_ended');
        this.run = undefined;
        this.update({ objectId: null, status: 'idle', playheadFrame: 0 });
    }

    private async handleSequenceEnded(sequence: ActiveSequence, run: PlaybackRun): Promise<void> {
        if (this.sequence !== sequence) return;
        this.sequence = undefined;
        if (sequence.animationFrame !== undefined && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(sequence.animationFrame);
        }
        for (const segment of sequence.segments) segment.source.disconnect();
        sequence.gain.disconnect();
        this.emit(run, 'sequence_ended', { memberCount: sequence.segments.length });
        this.run = undefined;
        this.update({ objectId: null, status: 'idle', playheadFrame: 0 });
        await Promise.resolve();
        this.settleSequence(sequence.completionGeneration, {
            status: 'completed',
            playedCount: sequence.segments.length,
            skippedCount: 0,
        });
    }

    private async discardOutputContext(reason: string, run?: PlaybackRun): Promise<void> {
        const context = this.context;
        if (!context) return;
        this.context = undefined;
        context.onstatechange = null;
        try {
            if (context.state !== 'closed') await context.close();
            if (run) this.emit(run, 'audio_context_closed', { reason });
        } catch (error) {
            reportDiagnostic('audio_context_close_failed', { reason, message: userFacingMessage(error) }, 'warn');
        }
    }

    private settleSequence(generation: number, result: AuditionSequenceResult): void {
        const completion = this.sequenceCompletion;
        if (!completion || completion.generation !== generation) return;
        this.sequenceCompletion = undefined;
        completion.oncomplete(result);
    }

    private cancelSequenceCompletion(): void {
        const completion = this.sequenceCompletion;
        if (!completion) return;
        this.settleSequence(completion.generation, {
            status: 'cancelled',
            playedCount: 0,
            skippedCount: completion.memberCount,
        });
    }

    private async fail(error: unknown, objectId: string, run: PlaybackRun): Promise<void> {
        this.generation += 1;
        this.assets.finishRequest();
        const message = userFacingMessage(error);
        const typed = this.typedError(error);
        this.emit(run, 'playback_failed', { message }, 'error');
        this.run = undefined;
        await this.discardOutputContext('failed', run);
        this.update({ objectId, status: 'failed', playheadFrame: 0, error: message, ...typed });
    }

    private typedError(error: unknown): Pick<AuditionState, 'errorCode' | 'errorContext'> {
        if (!(error instanceof AxklibApiError)) return {};
        return { errorCode: error.code, errorContext: error.context };
    }

    private emit(
        run: PlaybackRun,
        event: string,
        fields: Record<string, unknown> = {},
        level: DiagnosticLevel = 'info',
    ): void {
        if (!run.diagnosticsEnabled && level !== 'error') return;
        this.diagnostic({
            ...fields,
            event,
            level,
            playbackId: run.id,
            objectId: run.objectId,
            elapsedMs: Math.round(monotonicNow() - run.startedAt),
        });
    }
}
