import { invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { getCurrentWindow } from '@tauri-apps/api/window';
import type { LowerZoneCommand, LowerZoneHostAdapter, LowerZoneStateMessage, LowerZoneWindowAdapter } from './protocol';

export const desktopLowerZoneHostAdapter: LowerZoneHostAdapter = {
    open: () => invoke('open_lower_zone'),
    close: () => invoke('close_lower_zone'),
    focus: () => invoke('focus_lower_zone'),
    focusMain: () => invoke('focus_main_window'),
    publish: (message) => invoke('publish_lower_zone', { message }),
    authorizeAudition: (auditionId, sizeBytes) => invoke('authorize_lower_zone_audition', { auditionId, sizeBytes }),
    listenCommands: (handler) => listen<LowerZoneCommand>('lower-zone-command', (event) => handler(event.payload)),
    listenReattached: (handler) => listen('lower-zone-reattached', () => handler()),
};

export const desktopLowerZoneWindowAdapter: LowerZoneWindowAdapter = {
    send: (command) => invoke('command_lower_zone', { command }),
    listenState: (handler) => listen<LowerZoneStateMessage>('lower-zone-state', (event) => handler(event.payload)),
    readAuditionBytes: (auditionId) => invoke<ArrayBuffer>('read_lower_zone_audition_bytes', { auditionId }),
    setTitle: async (title) => {
        document.title = title;
        await getCurrentWindow()
            .setTitle(title)
            .catch(() => undefined);
    },
};

// BroadcastChannel adapter for multi-window browser/Playwright test harnesses.
export function createBrowserLowerZoneHostAdapter(
    channelName: string,
    openUrl: string,
    readAudition: (auditionId: string) => Promise<ArrayBuffer> = async () => new ArrayBuffer(0),
): LowerZoneHostAdapter & { dispose(): void } {
    const channel = new BroadcastChannel(channelName);
    let popup: Window | null = null;
    let closePoll: ReturnType<typeof setInterval> | null = null;
    const commandHandlers = new Set<(command: LowerZoneCommand) => void>();
    const reattachHandlers = new Set<() => void>();

    const stopPoll = () => {
        if (closePoll !== null) {
            clearInterval(closePoll);
            closePoll = null;
        }
    };

    channel.onmessage = (event: MessageEvent) => {
        const data = event.data as
            | { type: 'command'; payload: LowerZoneCommand }
            | { type: 'read-audition'; requestId: string; auditionId: string }
            | { type: 'reattached' }
            | undefined;
        if (!data) return;
        if (data.type === 'command') {
            for (const handler of commandHandlers) handler(data.payload);
        } else if (data.type === 'reattached') {
            stopPoll();
            popup = null;
            for (const handler of reattachHandlers) handler();
        } else if (data.type === 'read-audition') {
            void readAudition(data.auditionId)
                .then((buffer) =>
                    channel.postMessage({ type: 'audition-bytes', requestId: data.requestId, ok: true, buffer }),
                )
                .catch((error) =>
                    channel.postMessage({
                        type: 'audition-bytes',
                        requestId: data.requestId,
                        ok: false,
                        error: String(error),
                    }),
                );
        }
    };

    return {
        open: async () => {
            if (popup && !popup.closed) {
                popup.focus();
                return;
            }
            popup = window.open(openUrl, 'axkdeck-lower-zone', 'width=920,height=560');
            stopPoll();
            closePoll = setInterval(() => {
                if (popup && popup.closed) {
                    stopPoll();
                    popup = null;
                    for (const handler of reattachHandlers) handler();
                }
            }, 150);
        },
        close: async () => {
            stopPoll();
            if (popup && !popup.closed) popup.close();
            popup = null;
        },
        focus: async () => {
            if (popup && !popup.closed) popup.focus();
        },
        focusMain: async () => {
            window.focus();
        },
        publish: async (message) => {
            channel.postMessage({ type: 'state', payload: JSON.parse(JSON.stringify(message)) });
        },
        authorizeAudition: async () => undefined,
        listenCommands: async (handler) => {
            commandHandlers.add(handler);
            return () => commandHandlers.delete(handler);
        },
        listenReattached: async (handler) => {
            reattachHandlers.add(handler);
            return () => reattachHandlers.delete(handler);
        },
        dispose: () => {
            stopPoll();
            if (popup && !popup.closed) popup.close();
            popup = null;
            channel.close();
        },
    };
}

export function createBrowserLowerZoneWindowAdapter(channelName: string): LowerZoneWindowAdapter & { dispose(): void } {
    const channel = new BroadcastChannel(channelName);
    const stateHandlers = new Set<(message: LowerZoneStateMessage) => void>();
    const pendingReads = new Map<string, { resolve: (b: ArrayBuffer) => void; reject: (e: Error) => void }>();
    let readCounter = 0;

    channel.onmessage = (event: MessageEvent) => {
        const data = event.data as
            | { type: 'state'; payload: LowerZoneStateMessage }
            | { type: 'audition-bytes'; requestId: string; ok: boolean; buffer?: ArrayBuffer; error?: string }
            | undefined;
        if (!data) return;
        if (data.type === 'state') {
            for (const handler of stateHandlers) handler(data.payload);
        } else if (data.type === 'audition-bytes') {
            const pending = pendingReads.get(data.requestId);
            if (!pending) return;
            pendingReads.delete(data.requestId);
            if (data.ok && data.buffer) pending.resolve(data.buffer);
            else pending.reject(new Error(data.error || 'Audition read failed'));
        }
    };

    const onBeforeUnload = () => {
        channel.postMessage({ type: 'reattached' });
    };
    window.addEventListener('beforeunload', onBeforeUnload);

    return {
        send: async (command) => {
            channel.postMessage({ type: 'command', payload: JSON.parse(JSON.stringify(command)) });
        },
        listenState: async (handler) => {
            stateHandlers.add(handler);
            return () => stateHandlers.delete(handler);
        },
        readAuditionBytes: (auditionId) =>
            new Promise<ArrayBuffer>((resolve, reject) => {
                const requestId = `read-${++readCounter}`;
                pendingReads.set(requestId, { resolve, reject });
                channel.postMessage({ type: 'read-audition', requestId, auditionId });
            }),
        setTitle: async (title) => {
            document.title = title;
        },
        dispose: () => {
            for (const pending of pendingReads.values()) {
                pending.reject(new Error('Detached editor channel closed'));
            }
            pendingReads.clear();
            window.removeEventListener('beforeunload', onBeforeUnload);
            channel.close();
        },
    };
}
