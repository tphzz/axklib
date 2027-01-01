<script lang="ts">
    import {
        collectionPageStep,
        focusCollectionIndex,
        hasDisallowedNavigationModifier,
        linearNavigationIndex,
    } from '../collectionNavigation';
    import type { InspectorSelection, ProgramSampleSelectRow } from '../types';
    import AuditionRowButton from './AuditionRowButton.svelte';
    import CollectionToolbar from './CollectionToolbar.svelte';
    import Icon from './Icon.svelte';
    import TabBar from './TabBar.svelte';
    import TabStrip from './TabStrip.svelte';
    import { editorAudio } from '../../features/object-editor/audioContext';
    import { useLowerZone } from '../../features/lower-zone/context';

    type ProgramEditorTab = 'sample-select' | 'easy-edit' | 'effect-setup' | 'setup' | 'control';
    type SampleEditorTab = 'trim-loop' | 'map-out' | 'filter-eg' | 'lfo' | 'midi-ctrl';

    interface Tab<T extends string> {
        id: T;
        label: string;
    }

    interface Props {
        selection: InspectorSelection;
        assignmentQuery: string;
        onassignmentquerychange: (value: string) => void;
        onassignmentselect: (row: ProgramSampleSelectRow) => void;
        multiPartContext?: { partLabel: string; programNumber: number } | null;
        embedded?: boolean;
    }

    let {
        selection,
        assignmentQuery,
        onassignmentquerychange,
        onassignmentselect,
        multiPartContext = null,
        embedded = false,
    }: Props = $props();
    let programTab = $state<ProgramEditorTab>('sample-select');
    let sampleTab = $state<SampleEditorTab>('trim-loop');
    let showOnlyAssigned = $state(true);
    const lowerZone = useLowerZone();
    const audio = editorAudio();
    const showPlayback = $derived(Boolean(audio?.audition.playAssignmentTarget));

    const programTabs: Tab<ProgramEditorTab>[] = [
        { id: 'sample-select', label: 'Sample Select' },
        { id: 'easy-edit', label: 'Easy Edit' },
        { id: 'effect-setup', label: 'Effect Setup' },
        { id: 'setup', label: 'Setup' },
        { id: 'control', label: 'Control' },
    ];
    const sampleTabs: Tab<SampleEditorTab>[] = [
        { id: 'trim-loop', label: 'Trim/Loop' },
        { id: 'map-out', label: 'Map/Out' },
        { id: 'filter-eg', label: 'Filter/EG' },
        { id: 'lfo', label: 'LFO' },
        { id: 'midi-ctrl', label: 'MIDI/CTRL' },
    ];

    const normalizedAssignmentQuery = $derived(assignmentQuery.trim().toLocaleLowerCase());
    const sampleSelectRows = $derived(
        selection?.kind === 'program'
            ? showOnlyAssigned
                ? selection.sampleSelect.assigned
                : selection.sampleSelect.all
            : [],
    );
    const filteredAssignments = $derived(
        selection?.kind === 'program'
            ? normalizedAssignmentQuery
                ? sampleSelectRows.filter((row) =>
                      `${row.targetType} ${row.targetName} ${row.receiveChannelDisplays.join(' ')}`
                          .toLocaleLowerCase()
                          .includes(normalizedAssignmentQuery),
                  )
                : sampleSelectRows
            : [],
    );
    const navigableAssignments = $derived(filteredAssignments.filter((row) => row.navigable));

    function navigateAssignments(event: KeyboardEvent, row: ProgramSampleSelectRow): void {
        if (hasDisallowedNavigationModifier(event)) return;
        const currentIndex = navigableAssignments.findIndex((candidate) => candidate.id === row.id);
        const targetIndex = linearNavigationIndex(
            event.key,
            currentIndex,
            navigableAssignments.length,
            collectionPageStep(event.currentTarget),
        );
        if (targetIndex === null) return;
        event.preventDefault();
        const target = navigableAssignments[targetIndex];
        if (target && target.id !== row.id) onassignmentselect(target);
        void focusCollectionIndex(event.currentTarget, targetIndex);
    }

    function rowAuditionable(row: ProgramSampleSelectRow): boolean {
        if (!audio || !row.targetObjectId) return false;
        if (row.targetType === 'SBAC')
            return audio.audition.auditionableSampleBankObjectIds?.has(row.targetObjectId) ?? false;
        if (row.targetType === 'SBNK')
            return audio.audition.auditionableSampleObjectIds?.has(row.targetObjectId) ?? false;
        return false;
    }

    function rowPlaybackActive(row: ProgramSampleSelectRow): boolean {
        if (!audio || !row.targetObjectId) return false;
        const state = audio.audition.state;
        const active = state.status === 'playing' || state.status === 'preparing';
        if (row.targetType === 'SBAC') return audio.audition.playingSampleBankId === row.targetObjectId;
        if (row.targetType === 'SBNK') return active && state.objectId === row.targetObjectId;
        return false;
    }

    function multiPartContextLabel(): string {
        if (!multiPartContext) return '';
        return `Multi Part ${multiPartContext.partLabel} → Program ${String(multiPartContext.programNumber).padStart(3, '0')}`;
    }
</script>

{#snippet detachTool()}
    {#if lowerZone?.canDetach}
        <button
            class="icon-button editor-detach-button"
            type="button"
            title="Detach editor to window"
            aria-label="Detach editor to window"
            onclick={() => lowerZone.detach()}
        >
            <Icon name="window-detach" size={14} />
        </button>
    {/if}
{/snippet}

<section class="object-editor" aria-label="Object editor" data-navigation-workspace>
    {#if multiPartContext}
        <div class="multi-part-editor-context">
            <strong>{multiPartContextLabel()}</strong><span>Part routing is authoritative in Multi mode.</span>
        </div>
    {/if}
    {#if selection?.kind === 'program'}
        {#if !embedded}
            <TabBar>
                <TabStrip
                    tabs={programTabs}
                    active={programTab}
                    onselect={(id) => {
                        programTab = id;
                    }}
                    label="Program editor"
                    idPrefix="program-tab"
                    panelId={`program-panel-${programTab}`}
                />
                {#snippet tools()}{@render detachTool()}{/snippet}
            </TabBar>
        {/if}
        <div
            id={`program-panel-${programTab}`}
            class="editor-panel"
            role="tabpanel"
            aria-labelledby={`program-tab-${programTab}`}
        >
            {#if programTab === 'sample-select'}
                <CollectionToolbar
                    title="Assignments"
                    count={sampleSelectRows.length}
                    query={assignmentQuery}
                    onquerychange={onassignmentquerychange}
                    filterLabel="Show only assigned"
                    filterChecked={showOnlyAssigned}
                    onfilterchange={(checked) => (showOnlyAssigned = checked)}
                />
                <div class="editor-body" data-navigation-list>
                    <div
                        class="assignment-table"
                        class:has-playback={showPlayback}
                        role="table"
                        aria-label="Program assignments"
                    >
                        <div class="assignment-header" role="row">
                            <span>Target</span>{#if showPlayback}<span></span>{/if}<span>Rch Assign</span>
                        </div>
                        {#each filteredAssignments as row (row.id)}
                            {#if showPlayback}
                                <div class="assignment-row" role="row">
                                    <button
                                        type="button"
                                        class="assignment-row-trigger"
                                        data-navigation-index={navigableAssignments.indexOf(row)}
                                        onclick={() => onassignmentselect(row)}
                                        onkeydown={(event) => navigateAssignments(event, row)}
                                    >
                                        <span><strong>{row.targetName}</strong><small>{row.targetType}</small></span>
                                    </button>
                                    <AuditionRowButton
                                        name={row.targetName}
                                        active={rowPlaybackActive(row)}
                                        preparing={Boolean(
                                            row.targetType === 'SBNK' &&
                                            row.targetObjectId &&
                                            audio?.audition.state.status === 'preparing' &&
                                            audio.audition.state.objectId === row.targetObjectId,
                                        )}
                                        auditionable={rowAuditionable(row)}
                                        unavailableTitle={row.targetType === 'SBAC'
                                            ? 'No Samples with confirmed Wave Data'
                                            : 'No confirmed Wave Data'}
                                        onplay={() => {
                                            if (
                                                row.targetObjectId &&
                                                (row.targetType === 'SBNK' || row.targetType === 'SBAC')
                                            ) {
                                                void audio?.audition.playAssignmentTarget?.(
                                                    row.targetObjectId,
                                                    row.targetType,
                                                );
                                            }
                                        }}
                                        onstop={() => void audio?.audition.stop()}
                                    />
                                    <span class="assignment-channel"
                                        >{row.receiveChannelDisplays.join(', ')}
                                        {#if row.sourceLoad}
                                            <small
                                                title="Stored CD-ROM selector; the sampler activates this assignment when it is loaded."
                                                >Source load</small
                                            >
                                        {/if}</span
                                    >
                                </div>
                            {:else}
                                <button
                                    type="button"
                                    data-navigation-index={navigableAssignments.indexOf(row)}
                                    onclick={() => onassignmentselect(row)}
                                    onkeydown={(event) => navigateAssignments(event, row)}
                                >
                                    <span><strong>{row.targetName}</strong><small>{row.targetType}</small></span>
                                    <span class="assignment-channel"
                                        >{row.receiveChannelDisplays.join(', ')}
                                        {#if row.sourceLoad}
                                            <small
                                                title="Stored CD-ROM selector; the sampler activates this assignment when it is loaded."
                                                >Source load</small
                                            >
                                        {/if}</span
                                    >
                                </button>
                            {/if}
                        {:else}
                            <p class="empty-copy">
                                {normalizedAssignmentQuery
                                    ? 'No matching Sample Banks or Samples'
                                    : showOnlyAssigned
                                      ? 'No assigned Sample Banks or Samples'
                                      : 'No Sample Banks or Samples'}
                            </p>
                        {/each}
                    </div>
                </div>
            {:else}
                <div class="editor-canvas"></div>
            {/if}
        </div>
    {:else if selection?.kind === 'sample'}
        <TabBar>
            <TabStrip
                tabs={sampleTabs}
                active={sampleTab}
                onselect={(id) => {
                    sampleTab = id;
                }}
                label="Sample editor"
                idPrefix="sample-tab"
                panelId={`sample-panel-${sampleTab}`}
            />
            {#snippet tools()}{@render detachTool()}{/snippet}
        </TabBar>
        <div
            id={`sample-panel-${sampleTab}`}
            class="editor-panel editor-canvas"
            role="tabpanel"
            aria-labelledby={`sample-tab-${sampleTab}`}
        ></div>
    {:else if selection?.kind === 'sample-bank'}
        {#if lowerZone?.canDetach}<TabBar
                >{#snippet status()}<span class="empty-header-status">Sample Bank editor unavailable</span
                    >{/snippet}{#snippet tools()}{@render detachTool()}{/snippet}</TabBar
            >{/if}
        <div class="editor-placeholder"><p class="empty-copy">Sample Bank editor unavailable</p></div>
    {:else if selection?.kind === 'wave-data'}
        {#if lowerZone?.canDetach}<TabBar
                >{#snippet status()}<span class="empty-header-status">Wave Data editor unavailable</span
                    >{/snippet}{#snippet tools()}{@render detachTool()}{/snippet}</TabBar
            >{/if}
        <div class="editor-placeholder"><p class="empty-copy">Wave Data editor unavailable</p></div>
    {:else if multiPartContext}
        {#if lowerZone?.canDetach}<TabBar
                >{#snippet status()}<span class="empty-header-status">No editable object selected</span
                    >{/snippet}{#snippet tools()}{@render detachTool()}{/snippet}</TabBar
            >{/if}
        <div class="editor-placeholder">
            <p class="empty-copy">
                Program {String(multiPartContext.programNumber).padStart(3, '0')} is not present in the selected Volume.
            </p>
        </div>
    {:else}
        {#if lowerZone?.canDetach}<TabBar
                >{#snippet status()}<span class="empty-header-status">No editable object selected</span
                    >{/snippet}{#snippet tools()}{@render detachTool()}{/snippet}</TabBar
            >{/if}
        <div class="editor-placeholder"><p class="empty-copy">No object selected</p></div>
    {/if}
</section>

<style>
    .empty-header-status {
        display: block;
        padding-left: 10px;
        font-size: 11px;
        color: var(--color-text-muted);
    }
    .editor-detach-button {
        width: 26px;
        min-width: 26px;
        height: var(--density-control);
        padding: 0;
        flex: none;
    }
</style>
