import { invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { mount, tick, unmount } from 'svelte';
import DetachedLowerZoneWindow from './DetachedLowerZoneWindow.svelte';
import { createBrowserLowerZoneWindowAdapter, desktopLowerZoneWindowAdapter } from './desktop';
import { installDiagnostics, reportDiagnostic } from '../../lib/diagnostics';
import { createInterfaceScaleController, type InterfaceScaleMode } from '../../lib/interfaceScale';
import { createTauriInterfaceScaleAdapter, showCurrentTauriWindow } from '../../lib/tauriInterfaceScale';
import { revealAfterInterfaceScale, waitForVisibleScaleCommit } from '../../lib/startupVisibility';

const lowerZoneMinimumSize = { width: 460, height: 340 };

export async function startLowerZoneView(target: HTMLElement, desktop: boolean): Promise<void> {
    try {
        const params = new URLSearchParams(window.location.search);
        const browserChannel = params.get('channel');
        if (!desktop && !browserChannel) {
            target.textContent = 'Detached Editor is available in the desktop application.';
            return;
        }
        if (desktop) {
            await installDiagnostics();
            const mode = await invoke<InterfaceScaleMode>('desktop_interface_scale_mode');
            const scaling = await createInterfaceScaleController(
                createTauriInterfaceScaleAdapter(),
                mode,
                undefined,
                reportDiagnostic,
                { minimumSize: lowerZoneMinimumSize },
            );
            const unlistenScale = await listen<InterfaceScaleMode>('interface-scale-changed', (event) => {
                void scaling.setMode(event.payload).catch(() => undefined);
            });
            const app = mount(DetachedLowerZoneWindow, {
                target,
                props: { adapter: desktopLowerZoneWindowAdapter },
            });
            window.addEventListener(
                'pagehide',
                () => {
                    void unmount(app);
                    unlistenScale();
                    void scaling.dispose();
                },
                { once: true },
            );
        } else if (browserChannel) {
            const browserAdapter = createBrowserLowerZoneWindowAdapter(browserChannel);
            const app = mount(DetachedLowerZoneWindow, {
                target,
                props: { adapter: browserAdapter },
            });
            window.addEventListener(
                'pagehide',
                () => {
                    void unmount(app);
                    browserAdapter.dispose();
                },
                { once: true },
            );
        }
    } catch (error) {
        reportDiagnostic('lower_zone_startup_failed', { message: String(error) }, 'error');
        target.textContent = `Detached Editor could not be loaded: ${String(error)}`;
    } finally {
        await revealAfterInterfaceScale(Promise.resolve(), tick, {
            showWindow: desktop ? showCurrentTauriWindow : undefined,
            waitForScaleCommit: desktop ? waitForVisibleScaleCommit : undefined,
        });
    }
}
