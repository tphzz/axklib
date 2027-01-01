<script lang="ts">
    import { tick } from 'svelte';
    import type {
        ImportDestinationMode,
        ImportPartitionOption,
        ImportVolumeOption,
    } from '../../features/import/packageDestinations';
    import { mountSelectPopup } from '../selectPopup';
    import Icon from './Icon.svelte';
    import SelectControl from './SelectControl.svelte';
    import AttributeHelp from './AttributeHelp.svelte';

    interface Props {
        mode: ImportDestinationMode;
        partitionIndex: number | null;
        volumeName: string;
        partitions: ImportPartitionOption[];
        volumes: ImportVolumeOption[];
        disabled: boolean;
        onmode: (mode: ImportDestinationMode) => void;
        onvolume: (partitionIndex: number | null, volumeName: string) => void;
        onpartition: (partitionIndex: number) => void;
        onname: (name: string) => void;
        unavailableModes?: Partial<Record<ImportDestinationMode, string>>;
        compact?: boolean;
        explainUnavailable?: boolean;
        placement?: boolean;
        nameError?: string;
    }

    let {
        mode,
        partitionIndex,
        volumeName,
        partitions,
        volumes,
        disabled,
        onmode,
        onvolume,
        onpartition,
        onname,
        unavailableModes = {},
        compact = false,
        explainUnavailable = false,
        placement = false,
        nameError = '',
    }: Props = $props();

    let query = $state('');
    const descriptionId = $props.id();
    let activeIndex = $state(-1);
    let listOpen = $state(false);
    let filtering = $state(false);
    let synchronizedSelection = $state('');
    let synchronizedPartition = $state<number | null>(null);
    let synchronizedMode = $state<ImportDestinationMode>('existing');
    let volumeCombobox = $state<HTMLDivElement>();
    let volumeInput = $state<HTMLInputElement>();
    let volumeList = $state<HTMLDivElement>();
    const normalizedQuery = $derived(query.trim().toLocaleLowerCase());
    const partitionVolumes = $derived(volumes.filter((option) => option.partitionIndex === partitionIndex));
    const filteredVolumes = $derived(
        filtering
            ? partitionVolumes.filter((option) => option.volumeName.toLocaleLowerCase().includes(normalizedQuery))
            : partitionVolumes,
    );
    const selectedVolume = $derived(
        volumes.find((option) => option.partitionIndex === partitionIndex && option.volumeName === volumeName),
    );

    $effect(() => {
        const nextSelection = selectedVolume ? volumeKey(selectedVolume) : '';
        const partitionChanged = partitionIndex !== synchronizedPartition;
        const modeChanged = mode !== synchronizedMode;
        if (selectedVolume && (nextSelection !== synchronizedSelection || partitionChanged || modeChanged)) {
            query = selectedVolume.volumeName;
            filtering = false;
            activeIndex = Math.max(0, partitionVolumes.indexOf(selectedVolume));
        } else if (partitionChanged || modeChanged) {
            query = '';
            filtering = false;
            activeIndex = -1;
            listOpen = false;
        }
        synchronizedSelection = nextSelection;
        synchronizedPartition = partitionIndex;
        synchronizedMode = mode;
    });

    $effect(() => {
        if (disabled || partitionIndex === null || partitionVolumes.length === 0) closeList();
    });

    function mountVolumePopup(node: HTMLDivElement) {
        if (!volumeCombobox) return;
        return mountSelectPopup(node, volumeCombobox, closeList);
    }

    async function scrollActive(): Promise<void> {
        await tick();
        volumeList?.querySelectorAll<HTMLElement>('[role="option"]')[activeIndex]?.scrollIntoView?.({
            block: 'nearest',
        });
    }

    function volumeKey(option: ImportVolumeOption): string {
        return `${option.partitionIndex}:${option.volumeName}`;
    }

    function optionId(option: ImportVolumeOption): string {
        return `import-volume-option-${option.partitionIndex}-${volumes.indexOf(option)}`;
    }

    function selectVolume(option: ImportVolumeOption): void {
        if (disabled) return;
        query = option.volumeName;
        filtering = false;
        synchronizedSelection = volumeKey(option);
        closeList();
        onvolume(option.partitionIndex, option.volumeName);
    }

    function updateQuery(value: string): void {
        query = value;
        filtering = true;
        activeIndex = -1;
        listOpen = true;
        onvolume(partitionIndex, '');
    }

    function openList(): void {
        if (disabled || partitionVolumes.length === 0) return;
        if (selectedVolume) filtering = false;
        listOpen = true;
        activeIndex = selectedVolume ? filteredVolumes.indexOf(selectedVolume) : -1;
        if (activeIndex >= 0) void scrollActive();
    }

    function clearVolume(): void {
        if (disabled) return;
        query = '';
        filtering = false;
        activeIndex = -1;
        listOpen = partitionVolumes.length > 0;
        synchronizedSelection = selectedVolume ? volumeKey(selectedVolume) : '';
        onvolume(partitionIndex, '');
        queueMicrotask(() => volumeInput?.focus());
    }

    function closeList(): void {
        listOpen = false;
        activeIndex = -1;
    }

    function changePartition(value: number): void {
        if (disabled) return;
        query = '';
        filtering = false;
        activeIndex = -1;
        listOpen = false;
        onpartition(value);
    }

    function handleKey(event: KeyboardEvent): void {
        if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
            event.preventDefault();
            listOpen = true;
            const direction = event.key === 'ArrowDown' ? 1 : -1;
            const startingIndex = activeIndex < 0 ? (direction > 0 ? -1 : filteredVolumes.length) : activeIndex;
            activeIndex = Math.max(0, Math.min(filteredVolumes.length - 1, startingIndex + direction));
            void scrollActive();
        } else if (event.key === 'Home' || event.key === 'End') {
            event.preventDefault();
            listOpen = true;
            activeIndex = event.key === 'Home' ? 0 : Math.max(0, filteredVolumes.length - 1);
            void scrollActive();
        } else if (event.key === 'Enter' && listOpen && filteredVolumes[activeIndex]) {
            event.preventDefault();
            selectVolume(filteredVolumes[activeIndex]);
        } else if (event.key === 'Escape' && listOpen) {
            event.preventDefault();
            event.stopPropagation();
            closeList();
        } else if (event.key === 'Tab' && listOpen) {
            closeList();
        }
    }
</script>

<section class="import-destination" class:compact class:placement aria-label="Import destination">
    <strong class="destination-label">{placement ? 'Volume placement' : 'Destination volume'}</strong>
    {#snippet modeControl()}
        <div class="destination-mode-group">
            <div
                class="destination-mode dialog-segmented-control"
                class:dialog-segmented-control--compact={compact}
                role="group"
                aria-label="Destination volume type"
            >
                <button
                    type="button"
                    aria-pressed={mode === 'existing'}
                    title={unavailableModes.existing ??
                        (volumes.length === 0 ? 'No existing volumes available' : undefined)}
                    aria-describedby={unavailableModes.existing ? `${descriptionId}-existing` : undefined}
                    disabled={disabled || !!unavailableModes.existing || volumes.length === 0}
                    onclick={() => {
                        if (!disabled && !unavailableModes.existing && volumes.length) onmode('existing');
                    }}>Existing</button
                >
                <button
                    type="button"
                    aria-pressed={mode === 'create'}
                    title={unavailableModes.create}
                    aria-describedby={unavailableModes.create ? `${descriptionId}-create` : undefined}
                    disabled={disabled || !!unavailableModes.create}
                    onclick={() => {
                        if (!disabled && !unavailableModes.create) onmode('create');
                    }}>New</button
                >
            </div>
            {#if explainUnavailable && (unavailableModes.create || unavailableModes.existing)}
                <AttributeHelp
                    label="Destination availability"
                    description={unavailableModes.create || unavailableModes.existing}
                >
                    <Icon name="info" size={13} />
                </AttributeHelp>
            {/if}
        </div>
    {/snippet}
    {#if placement}<span>Partition</span>{:else}{@render modeControl()}{/if}
    {#if unavailableModes.existing}<span hidden id={`${descriptionId}-existing`}>{unavailableModes.existing}</span>{/if}
    {#if unavailableModes.create}<span hidden id={`${descriptionId}-create`}>{unavailableModes.create}</span>{/if}

    <SelectControl
        class="destination-partition"
        label="Destination partition"
        value={partitionIndex ?? undefined}
        placeholder="Select partition"
        options={partitions.map((option) => ({ value: option.partitionIndex, label: option.name }))}
        disabled={disabled || partitions.length === 0}
        onchange={changePartition}
    />

    {#if placement}<span>Volume</span>{@render modeControl()}{/if}
    {#if mode === 'existing'}
        <div class="volume-combobox dialog-autocomplete-control" bind:this={volumeCombobox}>
            <input
                bind:this={volumeInput}
                id="import-volume-search"
                class="dialog-field-control"
                type="text"
                role="combobox"
                aria-label="Destination volume"
                aria-autocomplete="list"
                aria-expanded={listOpen}
                aria-controls="import-volume-options"
                aria-activedescendant={listOpen && filteredVolumes[activeIndex]
                    ? optionId(filteredVolumes[activeIndex])
                    : undefined}
                placeholder={partitionVolumes.length === 0 ? 'No volumes in this partition' : 'Select a volume'}
                value={query}
                disabled={disabled || partitionIndex === null || partitionVolumes.length === 0}
                autocomplete="off"
                oninput={(event) => updateQuery(event.currentTarget.value)}
                onclick={openList}
                onkeydown={handleKey}
            />
            {#if query.length > 0 || selectedVolume}
                <button
                    class="dialog-autocomplete-clear"
                    type="button"
                    aria-label="Clear volume"
                    title="Clear volume"
                    {disabled}
                    onclick={clearVolume}><Icon name="close" size={14} /></button
                >
            {/if}
            {#if listOpen}
                <div
                    bind:this={volumeList}
                    id="import-volume-options"
                    class="volume-options dialog-autocomplete-list"
                    role="listbox"
                    aria-label="Volumes"
                    use:mountVolumePopup
                >
                    {#each filteredVolumes as option, index (volumeKey(option))}
                        <button
                            id={optionId(option)}
                            type="button"
                            role="option"
                            class="dialog-autocomplete-option"
                            aria-selected={selectedVolume === option}
                            class:active={index === activeIndex}
                            onpointerdown={(event) => event.preventDefault()}
                            onpointermove={() => (activeIndex = index)}
                            onclick={() => selectVolume(option)}
                        >
                            {option.volumeName}
                        </button>
                    {:else}
                        <p class="dialog-autocomplete-empty">No matching volumes</p>
                    {/each}
                </div>
            {/if}
        </div>
    {:else}
        <input
            class="new-volume-name dialog-field-control"
            type="text"
            aria-label="New volume name"
            aria-invalid={!!nameError}
            aria-describedby={nameError ? descriptionId + '-error' : undefined}
            minlength="1"
            maxlength="16"
            value={volumeName}
            placeholder="Enter a volume name"
            {disabled}
            autocomplete="off"
            oninput={(event) => onname(event.currentTarget.value)}
        />
    {/if}
    {#if nameError}<small id={descriptionId + '-error'} class="name-error" role="status">{nameError}</small>{/if}
</section>

<style>
    .import-destination {
        display: grid;
        grid-template-columns: max-content max-content minmax(140px, 0.35fr) minmax(0, 1fr);
        align-items: center;
        gap: 8px;
        padding: 10px;
        border: 1px solid var(--color-border);
        border-radius: 5px;
        background: rgb(255 255 255 / 2%);
    }

    .destination-label {
        color: var(--color-text-strong);
        font-size: var(--dialog-section-font-size);
        white-space: nowrap;
    }

    .destination-mode {
        grid-template-columns: repeat(2, minmax(0, 1fr));
    }
    .destination-mode-group {
        display: flex;
        align-items: center;
        gap: 8px;
    }
    .compact .destination-mode-group {
        min-width: 112px;
    }

    .import-destination.compact {
        flex: 1 1 518px;
        min-width: 0;
        grid-template-columns: 104px max-content 140px minmax(150px, 1fr);
        gap: 4px;
        padding: 0;
        border: 0;
        background: none;
    }
    .compact .destination-label {
        color: var(--color-text);
    }
    @container audio-import (min-width: 1252px) {
        .import-destination.compact {
            flex: 0 0 518px;
        }
    }
    @container audio-import (max-width: 545px) {
        .import-destination.compact {
            grid-template-columns: minmax(0, 1fr) 112px;
        }
        .compact > :global(.destination-partition),
        .compact .volume-combobox,
        .compact .new-volume-name {
            grid-column: 1 / -1;
        }
    }
    @container audio-import (max-width: 365px) {
        .import-destination.compact {
            grid-template-columns: minmax(0, 1fr);
        }
    }
    @container disk-import (min-width: 600px) {
        .import-destination.compact {
            min-width: min-content;
            grid-template-columns: max-content max-content 140px minmax(150px, 1fr);
        }
    }
    @container disk-import (max-width: 600px) {
        .import-destination.compact {
            min-width: 0;
            grid-template-columns: minmax(140px, 0.8fr) minmax(0, 1fr);
        }
        .compact .destination-mode-group {
            justify-self: end;
        }
        .compact > :global(.destination-partition),
        .compact .volume-combobox,
        .compact .new-volume-name {
            grid-column: auto;
        }
    }
    @container disk-import (max-width: 365px) {
        .import-destination.compact {
            grid-template-columns: minmax(0, 1fr);
        }
        .compact .destination-mode-group {
            justify-self: start;
        }
    }

    .new-volume-name {
        min-width: 0;
        width: 100%;
    }
    .import-destination.compact.placement {
        display: flex;
        flex: 0 1 auto;
        flex-wrap: wrap;
        gap: 6px;
        min-width: 0;
    }
    .placement :global(.destination-partition) {
        width: 140px;
    }
    .placement .new-volume-name,
    .placement .volume-combobox {
        width: 160px;
        max-width: 100%;
    }
    .name-error {
        color: var(--color-danger);
    }
    .new-volume-name[aria-invalid='true'] {
        border-color: var(--color-danger);
    }
    .placement > span {
        color: var(--color-text-muted);
    }
    @container disk-import (max-width:600px) {
        .import-destination.compact.placement {
            display: grid;
            flex-basis: 100%;
            grid-template-columns: max-content minmax(0, 1fr);
        }
        .placement .destination-label,
        .placement .new-volume-name,
        .placement .volume-combobox,
        .placement .name-error {
            grid-column: 1 / -1;
        }
        .placement .destination-mode-group {
            justify-self: start;
        }
    }

    .volume-options {
        position: fixed;
        z-index: 2000;
    }

    .volume-options p {
        margin: 0;
        padding: 9px;
    }

    @media (max-width: 760px) {
        .import-destination {
            grid-template-columns: minmax(0, 1fr) max-content;
        }

        .import-destination:not(.compact) > :global(.destination-partition),
        .import-destination:not(.compact) .volume-combobox,
        .import-destination:not(.compact) .new-volume-name {
            grid-column: 1 / -1;
        }
    }
</style>
