<script lang="ts">
    import type { PickerRequest } from '../dialogs/picker';
    import type { DeviceWorkflow } from './workflow.svelte';
    import DeviceBackupDialog from './DeviceBackupDialog.svelte';
    import DeviceWriteDialog from './DeviceWriteDialog.svelte';

    let {
        workflow,
        pickerRequest,
    }: {
        workflow: DeviceWorkflow | undefined;
        pickerRequest: PickerRequest | null;
    } = $props();
</script>

{#if workflow?.backup.visible && pickerRequest?.parentDialog !== 'device-backup'}
    <DeviceBackupDialog workflow={workflow.backup} />
{/if}

{#if workflow?.writeImage.visible && pickerRequest?.parentDialog !== 'device-write-image'}
    <DeviceWriteDialog workflow={workflow.writeImage} onrecovery={() => void workflow.show()} />
{/if}
