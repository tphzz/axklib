<script lang="ts">
    import Icon from './Icon.svelte';

    interface Props {
        name: string;
        active: boolean;
        preparing?: boolean;
        auditionable: boolean;
        unavailableTitle?: string;
        onplay: () => void;
        onstop: () => void;
        onkeydown?: (event: KeyboardEvent) => void;
    }

    let {
        name,
        active,
        preparing = false,
        auditionable,
        unavailableTitle = 'No confirmed Wave Data',
        onplay,
        onstop,
        onkeydown,
    }: Props = $props();

    const ariaLabel = $derived(
        active ? `Stop ${name}` : auditionable ? `Play ${name}` : `${name} cannot be auditioned`,
    );
    const title = $derived(
        preparing ? 'Stop preparing audio' : active ? 'Stop' : auditionable ? 'Play' : unavailableTitle,
    );
</script>

<button
    class="contained-playback icon-button"
    type="button"
    disabled={!active && !auditionable}
    aria-label={ariaLabel}
    {title}
    onclick={(event) => {
        event.stopPropagation();
        if (active) onstop();
        else if (auditionable) onplay();
    }}
    {onkeydown}
>
    <Icon name={active ? 'stop' : 'play'} size={13} />
</button>
