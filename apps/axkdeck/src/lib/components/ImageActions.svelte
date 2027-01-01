<script lang="ts">
    import Icon from './Icon.svelte';
    import { useDevices } from '../../features/physical-devices/workflow.svelte';
    import DeviceWriteUpgradeModal from '../../features/physical-devices/DeviceWriteUpgradeModal.svelte';
    const devices = useDevices();
    interface Props {
        image: { displayName: string; kind?: string } | null;
        sourceNames?: string[];
        opening: boolean;
        storageLocationsAvailable: boolean;
        onopen: () => void;
        oncreate: () => void;
        onclose: () => void;
        onintegrity?: () => void;
        onconvert?: () => void;
        onmanagelocations: () => void;
    }
    let {
        image,
        sourceNames = [],
        opening,
        storageLocationsAvailable,
        onopen,
        oncreate,
        onclose,
        onintegrity = () => undefined,
        onconvert,
        onmanagelocations,
    }: Props = $props();
    let imageMenuOpen = $state(false);
    const isDevice = $derived(image?.kind === 'device');
    const live = $derived(isDevice ? devices?.live : undefined);
    const liveAccess = $derived(isDevice ? (live?.access ?? 'read-only') : null);
    const pathParts = $derived(
        isDevice ? [] : (image?.displayName.replaceAll('\\', '/').split('/').filter(Boolean) ?? []),
    );
    const multiple = $derived(!isDevice && sourceNames.length > 1);
    const imageName = $derived(
        isDevice
            ? live?.model || image?.displayName || 'USB device'
            : multiple
              ? 'Multiple'
              : (pathParts.at(-1) ?? 'No image open'),
    );
    const imageLocation = $derived(
        isDevice
            ? [live?.serial, live?.targetLabel].filter(Boolean).join(' · ') || 'Physical device'
            : multiple
              ? `${sourceNames.length} sources`
              : pathParts.slice(0, -1).join('/'),
    );
    const imageTitle = $derived(multiple ? sourceNames.join('\n') : image?.displayName);
    const ejectLabel = $derived(isDevice ? 'Eject device' : multiple ? 'Eject all images' : 'Eject image');
</script>

<svelte:window
    onclick={() => (imageMenuOpen = false)}
    onkeydown={(event) => {
        if (event.key === 'Escape') imageMenuOpen = false;
    }}
/>
<section class="image-summary" aria-label={isDevice ? 'Open USB device' : 'Open images'}>
    <header class="image-summary-heading">
        <p class="eyebrow" class:device-rw-eyebrow={liveAccess === 'read-write'}>
            {isDevice ? 'USB Device' : 'Image'}
        </p>
        {#if storageLocationsAvailable}
            <button
                class="icon-button"
                type="button"
                aria-label="Image options"
                aria-expanded={imageMenuOpen}
                title="Image options"
                disabled={opening}
                onclick={(event) => {
                    event.stopPropagation();
                    imageMenuOpen = !imageMenuOpen;
                }}
            >
                <Icon name="more" size={15} />
            </button>
        {/if}
    </header>

    {#if image}
        <div
            class="active-image"
            class:multiple
            class:device-rw-card={liveAccess === 'read-write'}
            role="group"
            aria-label={isDevice
                ? `Current USB device: ${imageName}`
                : multiple
                  ? `${sourceNames.length} open sources`
                  : `Current image: ${imageName}`}
            aria-busy={opening}
        >
            <Icon name="hard-drive" size={16} />
            <span class="active-image-copy">
                <strong title={imageTitle}>{imageName}</strong>
                <small title={imageLocation}>{opening ? 'Opening image' : imageLocation || 'Storage location'}</small>
            </span>
            <div class="active-image-actions">
                <button
                    class="icon-button"
                    type="button"
                    aria-label="Open"
                    title="Open"
                    disabled={opening}
                    onclick={onopen}
                >
                    <Icon name="folder-open" size={15} />
                </button>
                <button
                    class="icon-button"
                    type="button"
                    aria-label={ejectLabel}
                    title={ejectLabel}
                    disabled={opening}
                    onclick={onclose}
                >
                    <Icon name="eject" size={15} />
                </button>
            </div>
        </div>
        {#if isDevice && liveAccess}
            {@const readOnlyReason = liveAccess === 'read-only' ? (live?.readOnlyReason ?? '') : ''}
            <div
                class="live-device-strip"
                class:live-device-rw={liveAccess === 'read-write'}
                class:live-device-warning={Boolean(readOnlyReason)}
                role="status"
                aria-label={liveAccess === 'read-write' ? 'Live USB Read and Write' : 'USB Read-Only'}
            >
                <div class="live-device-strip-header">
                    <strong>{liveAccess === 'read-write' ? 'LIVE USB · READ & WRITE' : 'USB · READ-ONLY'}</strong>
                </div>
                <p>
                    {#if liveAccess === 'read-write'}
                        Writes directly to this physical card. Eject device before unplugging.
                    {:else if readOnlyReason}
                        Write access disabled: {readOnlyReason}{#if live?.readOnlyHasIntegrityDetails}{' '}Open Disk
                            integrity for details.{/if}
                    {:else}
                        Protected from writes while browsing.
                    {/if}
                </p>
                {#if (liveAccess === 'read-only' && live?.canAuthorizeWrites) || devices?.imagingAvailable}
                    <div class="live-device-actions">
                        {#if liveAccess === 'read-only' && live?.canAuthorizeWrites}
                            <button
                                class="secondary-button live-device-upgrade"
                                type="button"
                                disabled={opening || live.authorizing}
                                onclick={() => live.openUpgradeModal()}
                            >
                                Enable Read &amp; Write…
                            </button>
                        {/if}
                        {#if devices?.imagingAvailable}
                            <button
                                class="secondary-button live-device-upgrade"
                                type="button"
                                disabled={opening || Boolean(live?.authorizing)}
                                onclick={() => void devices.openBackup()}
                            >
                                Back up to image…
                            </button>
                        {/if}
                    </div>
                {/if}
            </div>
        {/if}
    {:else}
        <div class="image-empty-state">
            <div class="image-empty-actions">
                <button class="primary-button" type="button" disabled={opening} onclick={onopen}>
                    <Icon name="folder-open" size={14} /> Open
                </button>
                <button class="secondary-button" type="button" disabled={opening} onclick={oncreate}>
                    <Icon name="file-plus" size={14} /> Create
                </button>
            </div>
        </div>
    {/if}

    {#if imageMenuOpen}
        <div
            class="image-options-menu"
            role="menu"
            tabindex="-1"
            onclick={(event) => event.stopPropagation()}
            onkeydown={(event) => event.stopPropagation()}
        >
            {#if devices}
                {#if devices.imagingAvailable}
                    <button
                        type="button"
                        role="menuitem"
                        onclick={() => {
                            imageMenuOpen = false;
                            void devices.openBackup();
                        }}><Icon name="hard-drive" size={14} /> Read device to image…</button
                    >
                    <button
                        type="button"
                        role="menuitem"
                        onclick={() => {
                            imageMenuOpen = false;
                            void devices.openWriteImage();
                        }}><Icon name="upload" size={14} /> Write image to device…</button
                    >
                {/if}
                <button
                    type="button"
                    role="menuitem"
                    onclick={() => {
                        imageMenuOpen = false;
                        void devices.show();
                    }}><Icon name="refresh" size={14} /> Device operation status...</button
                >
                <div class="image-options-separator" role="separator"></div>
            {/if}
            {#if image}
                {#if onconvert}<button
                        type="button"
                        role="menuitem"
                        onclick={() => {
                            imageMenuOpen = false;
                            onconvert?.();
                        }}><Icon name="refresh" size={14} /> Convert...</button
                    >{/if}
                <button
                    type="button"
                    role="menuitem"
                    onclick={() => {
                        imageMenuOpen = false;
                        onintegrity();
                    }}
                >
                    <Icon name="info" size={14} /> Disk integrity...
                </button>
                <button
                    type="button"
                    role="menuitem"
                    onclick={() => {
                        imageMenuOpen = false;
                        oncreate();
                    }}
                >
                    <Icon name="file-plus" size={14} /> Create
                </button>
            {/if}
            <button
                type="button"
                role="menuitem"
                onclick={() => {
                    imageMenuOpen = false;
                    onmanagelocations();
                }}
            >
                <Icon name="settings" size={14} /> Storage locations
            </button>
        </div>
    {/if}
    {#if live}
        <DeviceWriteUpgradeModal {live} />
    {/if}
</section>

<style>
    .device-rw-eyebrow {
        color: var(--color-warning);
    }
    .active-image.device-rw-card {
        border-color: color-mix(in srgb, var(--color-warning) 55%, transparent);
    }
    .live-device-strip {
        margin-top: 6px;
        padding: 6px 8px;
        border-radius: 4px;
        border: 1px solid var(--color-border);
        background: color-mix(in srgb, var(--color-panel-raised) 85%, transparent);
        display: grid;
        gap: 4px;
    }
    .live-device-strip.live-device-rw,
    .live-device-strip.live-device-warning {
        border-color: color-mix(in srgb, var(--color-warning) 48%, transparent);
        background: color-mix(in srgb, var(--color-warning) 12%, var(--color-panel));
    }
    .live-device-strip-header {
        display: flex;
        align-items: center;
    }
    .live-device-strip-header strong {
        display: block;
        font-size: 8.5px;
        line-height: 1.25;
        color: var(--color-text-strong);
    }
    .live-device-strip.live-device-rw .live-device-strip-header strong,
    .live-device-strip.live-device-warning .live-device-strip-header strong {
        color: var(--color-warning);
    }
    .live-device-strip p {
        margin: 0;
        font-size: 9px;
        line-height: 1.35;
        color: var(--color-text);
        overflow-wrap: anywhere;
    }
    .live-device-strip.live-device-rw p {
        color: var(--color-warning);
    }
    @media (forced-colors: active) {
        .live-device-strip.live-device-rw,
        .live-device-strip.live-device-warning {
            border: 2px solid Highlight;
        }
    }
    .live-device-actions {
        display: flex;
        flex-wrap: wrap;
        gap: 6px;
        margin-top: 2px;
    }
    .live-device-upgrade {
        justify-self: start;
        font-size: 10px;
        height: 26px;
        padding: 0 8px;
    }
    @media (max-width: 540px) {
        .active-image.multiple {
            grid-template-columns: 18px minmax(0, 1fr);
        }
        .multiple .active-image-actions {
            grid-column: 1 / -1;
            justify-self: end;
        }
    }
</style>
