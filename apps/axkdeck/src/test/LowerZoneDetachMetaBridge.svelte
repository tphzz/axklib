<script lang="ts">
    import { useLowerZone, type LowerZoneWorkspaceMeta } from '../features/lower-zone/context';

    let { meta }: { meta: LowerZoneWorkspaceMeta } = $props();
    const lowerZone = useLowerZone();

    $effect(() => {
        lowerZone?.setWorkspaceMeta?.(meta);
    });
</script>
