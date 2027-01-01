<script lang="ts">
    import { untrack } from 'svelte';
    import ImageActions from '../lib/components/ImageActions.svelte';
    import { provideDevices, type DeviceWorkflow } from '../features/physical-devices/workflow.svelte';
    import type { DeviceService } from '../lib/httpDevices';
    import type { ImageSessionWorkflow } from '../features/image-session/workflow.svelte';

    let {
        service,
        images,
        image,
        onready,
    }: {
        service?: DeviceService;
        images: ImageSessionWorkflow;
        image: { displayName: string; kind?: string } | null;
        onready?: (workflow: DeviceWorkflow | undefined) => void;
    } = $props();

    const workflow = provideDevices(
        untrack(() => service),
        untrack(() => images),
    );
    untrack(() => onready?.(workflow));
</script>

<ImageActions
    {image}
    opening={false}
    storageLocationsAvailable={true}
    onopen={() => {}}
    oncreate={() => {}}
    onclose={() => {}}
    onmanagelocations={() => {}}
/>
