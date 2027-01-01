<script lang="ts">
    import AuditionRowButton from './AuditionRowButton.svelte';
    import CollectionRow from './CollectionRow.svelte';
    import {
        collectionPageStep,
        focusCollectionIndex,
        hasDisallowedNavigationModifier,
        keyboardSelectionMode,
        linearNavigationIndex,
    } from '../collectionNavigation';
    import {
        emptyPackageExportSelection,
        selectionMode,
        updatePackageExportSelection,
        type PackageExportSelectionState,
    } from '../objectSelection';
    import type { SystemProgramContexts, SystemProgramPart } from '../transport';
    import type { ObjectRenameTarget, PackageExportObject, Program } from '../types';
    import CollectionToolbar from './CollectionToolbar.svelte';
    import Icon from './Icon.svelte';
    import ObjectContextMenu from './ObjectContextMenu.svelte';
    import type { ConvertWithMossFormatDescriptor } from '../convertWithMoss';
    import { useConvertWithMoss } from '../../features/convert-with-moss/state.svelte';
    import ObjectSizeIdentity from './ObjectSizeIdentity.svelte';
    import ProgramFormatBadge from '../../features/object-editor/ProgramFormatBadge.svelte';
    import { programConversionTarget, programConversionTitle } from '../programFormatLabels';

    export type ProgramPresentation = 'single' | 'multi';

    interface Props {
        programs: Program[];
        contexts: SystemProgramContexts | null;
        contextsLoading: boolean;
        contextsError: string;
        presentation: ProgramPresentation;
        selectedPartNumber: number | null;
        activeObjectId: string;
        query: string;
        onquerychange: (value: string) => void;
        onpresentationchange: (value: ProgramPresentation) => void;
        onprogramselect: (program: Program) => void;
        onpartselect: (part: SystemProgramPart, program: Program | null) => void;
        objectRenameAvailable?: boolean;
        onrenameobject?: (target: ObjectRenameTarget) => void;
        onconvertprogram?: (program: Program) => void;
        objectDeletionAvailable?: boolean;
        ondeleteobjects?: (objects: PackageExportObject[]) => void;
        programGenerationAvailable?: boolean;
        onprogramgeneration?: () => void;
        programAssignmentCleanupAvailable?: boolean;
        onprogramassignmentcleanup?: () => void;
        packageExportAvailable?: boolean;
        onexportobjects?: (objects: PackageExportObject[]) => void;
        selection?: PackageExportSelectionState;
        onselectionchange?: (selection: PackageExportSelectionState) => void;
        onselectionlimit?: () => void;
        auditionableProgramIds?: ReadonlySet<string>;
        playingProgramId?: string;
        onplayprogram?: (program: Program) => void;
        onstop?: () => void;
    }

    let {
        programs,
        contexts,
        contextsLoading,
        contextsError,
        presentation,
        selectedPartNumber,
        activeObjectId,
        query,
        onquerychange,
        onpresentationchange,
        onprogramselect,
        onpartselect,
        objectRenameAvailable = false,
        onrenameobject = () => undefined,
        onconvertprogram,
        objectDeletionAvailable = false,
        ondeleteobjects = () => undefined,
        programGenerationAvailable = false,
        onprogramgeneration = () => undefined,
        programAssignmentCleanupAvailable = false,
        onprogramassignmentcleanup = () => undefined,
        packageExportAvailable = false,
        onexportobjects = () => undefined,
        selection = emptyPackageExportSelection(),
        onselectionchange = () => undefined,
        onselectionlimit = () => undefined,
        auditionableProgramIds = new Set<string>(),
        playingProgramId = '',
        onplayprogram,
        onstop = () => undefined,
    }: Props = $props();

    let objectMenu = $state<{ program: Program; objects: PackageExportObject[]; left: number; top: number } | null>(
        null,
    );
    const convertWithMoss = useConvertWithMoss();
    let systemInfoOpen = $state(false);
    let systemInfoPinned = $state(false);
    let systemInfoTrigger: HTMLButtonElement | undefined = $state();

    const normalizedQuery = $derived(query.trim().toLocaleLowerCase());
    const filteredPrograms = $derived(
        normalizedQuery
            ? programs.filter((item) => `${item.slot} ${item.name}`.toLocaleLowerCase().includes(normalizedQuery))
            : programs,
    );
    const system2Context = $derived(contexts?.files.find((context) => context.fileKind === 'SYSTEM2') ?? null);
    const availableSystem2 = $derived(
        system2Context?.fileKind === 'SYSTEM2' && system2Context.availability === 'AVAILABLE' ? system2Context : null,
    );
    const a3000Context = $derived(contexts?.files.find((context) => context.fileKind === 'SYSTEM') ?? null);
    const availableA3000 = $derived(
        a3000Context?.fileKind === 'SYSTEM' && a3000Context.availability === 'AVAILABLE' ? a3000Context : null,
    );
    const visibleSystemContexts = $derived(
        contexts?.files.filter((context) => context.availability !== 'NOT_PRESENT') ?? [],
    );
    const toolbarActions = $derived(
        presentation !== 'single'
            ? []
            : [
                  ...(programAssignmentCleanupAvailable
                      ? [
                            {
                                label: 'Clean unresolved Program assignments',
                                icon: 'broom' as const,
                                run: onprogramassignmentcleanup,
                            },
                        ]
                      : []),
                  ...(programGenerationAvailable
                      ? [{ label: 'Generate Programs', icon: 'sparkles' as const, run: onprogramgeneration }]
                      : []),
              ],
    );
    const filteredParts = $derived(
        availableSystem2
            ? availableSystem2.parts.filter((part) => {
                  const assigned = programFor(part.programNumber);
                  const role = part.master ? 'Master' : '';
                  return `${part.partLabel} ${programLabel(part.programNumber, assigned)} ${role}`
                      .toLocaleLowerCase()
                      .includes(normalizedQuery);
              })
            : [],
    );
    const count = $derived(presentation === 'single' ? programs.length : (availableSystem2?.parts.length ?? 0));
    const countText = $derived(presentation === 'multi' ? `${count} ${count === 1 ? 'part' : 'parts'}` : undefined);
    const multiUnavailableMessage = $derived.by(() => {
        if (availableA3000 && (!system2Context || system2Context.availability === 'NOT_PRESENT')) {
            return 'A3000 SYSTEM stores receive settings, but it does not contain Program Mode or Multi Part assignments.';
        }
        if (contexts?.message) return contexts.message;
        if (system2Context && system2Context.availability !== 'AVAILABLE') return system2Context.message;
        return 'Multi assignments are unavailable.';
    });

    $effect(() => {
        if (visibleSystemContexts.length !== 0) return;
        systemInfoOpen = false;
        systemInfoPinned = false;
    });

    function enabledLabel(enabled: boolean): string {
        return enabled ? 'On' : 'Off';
    }

    function showSystemInfo(): void {
        systemInfoOpen = true;
    }

    function hideSystemInfoPreview(): void {
        if (!systemInfoPinned) systemInfoOpen = false;
    }

    function toggleSystemInfo(event: MouseEvent): void {
        event.stopPropagation();
        systemInfoPinned = !systemInfoPinned;
        systemInfoOpen = systemInfoPinned;
    }

    function closeSystemInfo(restoreFocus = false): void {
        if (!systemInfoOpen && !systemInfoPinned) return;
        systemInfoPinned = false;
        if (restoreFocus && document.activeElement !== systemInfoTrigger) systemInfoTrigger?.focus();
        systemInfoOpen = false;
    }

    function handleWindowKeydown(event: KeyboardEvent): void {
        if (event.key === 'Escape' && systemInfoOpen) closeSystemInfo(true);
    }

    function programFor(programNumber: number): Program | null {
        const matches = programs.filter((program) => program.programNumber === programNumber);
        return matches.length === 1 ? matches[0]! : null;
    }

    function programSlot(programNumber: number): string {
        return String(programNumber).padStart(3, '0');
    }

    function programName(programNumber: number, program: Program | null): string {
        if (!program && programs.some((item) => item.programNumber === programNumber)) return 'Ambiguous Program slot';
        const slot = programSlot(programNumber);
        return program?.name ?? `Pgm ${slot}`;
    }

    function programLabel(programNumber: number, program: Program | null): string {
        return `${programSlot(programNumber)}: ${programName(programNumber, program)}`;
    }

    function exportProgram(program: Program): PackageExportObject {
        return {
            kind: 'PROGRAM',
            objectId: program.objectId,
            name: program.name,
            typeLabel: 'Program',
            partitionIndex: program.object.partitionIndex,
            partitionName: program.object.partitionName,
            volumeName: program.object.volumeName,
        };
    }

    function updateSelection(program: Program, mode: Parameters<typeof updatePackageExportSelection>[5]): void {
        const domain = programs.map(exportProgram);
        const visible = filteredPrograms.map(exportProgram);
        const first = domain[0];
        const key = `programs\u0000${first?.partitionIndex ?? ''}\u0000${first?.volumeName ?? ''}`;
        const result = updatePackageExportSelection(selection, key, domain, visible, program.objectId, mode);
        if (result.limitExceeded) onselectionlimit();
        else onselectionchange(result.selection);
    }

    function selectProgram(event: MouseEvent, program: Program): void {
        const mode = selectionMode(event);
        updateSelection(program, mode);
        if (mode === 'replace') onprogramselect(program);
    }

    function navigatePrograms(event: KeyboardEvent, currentIndex: number): void {
        if (event.key === 'ContextMenu' || (event.key === 'F10' && event.shiftKey)) {
            const program = filteredPrograms[currentIndex];
            if (program) openMenu(event, program);
            return;
        }
        if (hasDisallowedNavigationModifier(event)) return;
        const targetIndex = linearNavigationIndex(
            event.key,
            currentIndex,
            filteredPrograms.length,
            collectionPageStep(event.currentTarget),
        );
        if (targetIndex === null) return;
        event.preventDefault();
        const target = filteredPrograms[targetIndex];
        if (!target) return;
        const mode = keyboardSelectionMode(event);
        updateSelection(target, mode);
        if (mode === 'replace') onprogramselect(target);
        void focusCollectionIndex(event.currentTarget, targetIndex);
    }

    function navigateParts(event: KeyboardEvent, currentIndex: number): void {
        if (hasDisallowedNavigationModifier(event)) return;
        const targetIndex = linearNavigationIndex(
            event.key,
            currentIndex,
            filteredParts.length,
            collectionPageStep(event.currentTarget),
        );
        if (targetIndex === null) return;
        event.preventDefault();
        if (targetIndex === currentIndex) return;
        const target = filteredParts[targetIndex];
        if (!target) return;
        onpartselect(target, programFor(target.programNumber));
        void focusCollectionIndex(event.currentTarget, targetIndex);
    }

    function renameTarget(program: Program): ObjectRenameTarget {
        return { kind: 'program', object: program.object, name: program.name, programNumber: program.programNumber };
    }

    function openMenu(event: MouseEvent | KeyboardEvent, program: Program): void {
        if (!objectRenameAvailable && !objectDeletionAvailable && !packageExportAvailable && !onconvertprogram) return;
        event.preventDefault();
        const exported = exportProgram(program);
        const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
        objectMenu = {
            program,
            objects: selection.items.some((item) => item.objectId === program.objectId) ? selection.items : [exported],
            left: Math.max(8, Math.min('clientX' in event ? event.clientX : rect.left + 16, window.innerWidth - 180)),
            top: Math.max(8, Math.min('clientY' in event ? event.clientY : rect.bottom, window.innerHeight - 56)),
        };
    }
</script>

<svelte:window onclick={() => closeSystemInfo()} onkeydown={handleWindowKeydown} />

<section class="collection-panel" aria-label="Programs">
    {#snippet systemInfoControls()}
        {#if visibleSystemContexts.length > 0}
            <div
                class="program-system-info"
                role="group"
                aria-label="Saved System File information"
                onmouseenter={showSystemInfo}
                onmouseleave={hideSystemInfoPreview}
            >
                <button
                    bind:this={systemInfoTrigger}
                    class:active={systemInfoOpen}
                    class="program-system-info-trigger"
                    type="button"
                    aria-label="Saved System File details"
                    aria-haspopup="dialog"
                    aria-expanded={systemInfoOpen}
                    aria-controls="program-system-info-popover"
                    title="Saved System File details"
                    onclick={toggleSystemInfo}
                    onfocus={showSystemInfo}
                    onblur={hideSystemInfoPreview}
                >
                    <Icon name="info" size={12} />
                </button>
                {#if systemInfoOpen}
                    <div
                        id="program-system-info-popover"
                        class="program-system-info-popover"
                        role="dialog"
                        aria-label="Saved System File details"
                        tabindex="-1"
                        onclick={(event) => event.stopPropagation()}
                        onkeydown={handleWindowKeydown}
                    >
                        {#each visibleSystemContexts as context (context.fileKind)}
                            <section class="program-system-info-file">
                                <header>
                                    <strong>{context.fileKind}</strong>
                                    <span>
                                        {context.availability !== 'AVAILABLE'
                                            ? 'Invalid'
                                            : context.fileKind === 'SYSTEM'
                                              ? 'A3000'
                                              : 'A4000/A5000'}
                                    </span>
                                </header>
                                {#if context.availability === 'AVAILABLE'}
                                    <dl>
                                        <div>
                                            <dt>Basic receive</dt>
                                            <dd>{context.basicReceive.display}</dd>
                                        </div>
                                        <div>
                                            <dt>Omni</dt>
                                            <dd>{enabledLabel(context.omni)}</dd>
                                        </div>
                                        <div>
                                            <dt>Program Change</dt>
                                            <dd>{enabledLabel(context.programChangeEnabled)}</dd>
                                        </div>
                                        {#if context.fileKind === 'SYSTEM2'}
                                            <div>
                                                <dt>Saved mode</dt>
                                                <dd>{context.savedProgramMode === 'SINGLE' ? 'Single' : 'Multi'}</dd>
                                            </div>
                                        {/if}
                                    </dl>
                                {:else}
                                    <p>{context.message}</p>
                                {/if}
                            </section>
                        {/each}
                    </div>
                {/if}
            </div>
        {/if}
    {/snippet}
    {#snippet presentationControls()}
        <span
            class="inline-flex overflow-hidden rounded-md border border-[var(--color-border)]"
            role="group"
            aria-label="Program presentation"
        >
            <button
                class="grid size-6 place-items-center bg-transparent text-[var(--color-text-muted)] hover:bg-[var(--color-panel-raised)] aria-pressed:bg-[var(--color-accent-strong)] aria-pressed:text-white"
                type="button"
                aria-label="Single Program view"
                aria-pressed={presentation === 'single'}
                title="Single Program view"
                onclick={() => onpresentationchange('single')}><Icon name="program-single" size={14} /></button
            >
            <button
                class="grid size-6 place-items-center border-l border-[var(--color-border)] bg-transparent text-[var(--color-text-muted)] hover:bg-[var(--color-panel-raised)] aria-pressed:bg-[var(--color-accent-strong)] aria-pressed:text-white"
                type="button"
                aria-label="Multi Part view"
                aria-pressed={presentation === 'multi'}
                title="Multi Part view"
                onclick={() => onpresentationchange('multi')}><Icon name="program-multi" size={14} /></button
            >
        </span>
    {/snippet}
    <CollectionToolbar
        title="Programs"
        {count}
        {countText}
        {query}
        {onquerychange}
        actions={toolbarActions}
        titleControls={systemInfoControls}
        trailingControls={presentationControls}
    />

    {#if presentation === 'single'}
        <div
            class:empty-collection={filteredPrograms.length === 0}
            class="collection-body compact-collection-list"
            data-collection-list="programs"
            data-navigation-list
        >
            {#each filteredPrograms as program, index (program.id)}
                {@const playbackActive = playingProgramId === program.objectId}
                {@const auditionable = auditionableProgramIds.has(program.objectId)}
                {#snippet programPlayback()}
                    <AuditionRowButton
                        name={program.name}
                        active={playbackActive}
                        {auditionable}
                        unavailableTitle="No Samples with confirmed Wave Data"
                        onplay={() => onplayprogram?.(program)}
                        {onstop}
                    />
                {/snippet}
                <CollectionRow
                    slotLabel={program.slot}
                    active={activeObjectId === program.objectId}
                    selected={selection.items.some((item) => item.objectId === program.objectId)}
                    trailing={onplayprogram ? programPlayback : undefined}
                    data-collection-object-id={program.objectId}
                    data-navigation-index={index}
                    onclick={(event) => selectProgram(event, program)}
                    oncontextmenu={(event) => openMenu(event, program)}
                    onkeydown={(event) => navigatePrograms(event, index)}
                >
                    <ObjectSizeIdentity
                        name={program.name}
                        object={program.object}
                        metadata={program.assignmentSummary}
                    />
                </CollectionRow>
            {:else}
                <p class="empty-copy">No matching Programs</p>
            {/each}
        </div>
    {:else}
        <div class="collection-body program-multi-list" data-navigation-list>
            {#if contextsLoading}
                <p class="empty-copy">Reading the partition's saved System Files…</p>
            {:else if contextsError}
                <p class="empty-copy">{contextsError}</p>
            {:else if !availableSystem2}
                <p class="empty-copy">{multiUnavailableMessage}</p>
            {:else}
                <div
                    class="program-multi-table"
                    class:has-playback={Boolean(onplayprogram)}
                    role="region"
                    aria-label="Multi Part assignments"
                >
                    <div class="program-multi-header" aria-hidden="true">
                        <span>Part</span><span>Program</span><span>Role</span>{#if onplayprogram}<span></span>{/if}
                    </div>
                    {#each filteredParts as part, index (part.partNumber)}
                        {@const assigned = programFor(part.programNumber)}
                        {#if onplayprogram}
                            {@const playbackActive = Boolean(assigned && playingProgramId === assigned.objectId)}
                            {@const auditionable = Boolean(assigned && auditionableProgramIds.has(assigned.objectId))}
                            <div class="program-multi-row" class:active={selectedPartNumber === part.partNumber}>
                                <button
                                    type="button"
                                    class="program-multi-trigger"
                                    data-navigation-index={index}
                                    aria-label={`Part ${part.partLabel}, ${programLabel(part.programNumber, assigned)}${part.master ? ', Master' : ''}`}
                                    aria-pressed={selectedPartNumber === part.partNumber}
                                    onclick={() => onpartselect(part, assigned)}
                                    onkeydown={(event) => navigateParts(event, index)}
                                >
                                    <span class="program-multi-part">{part.partLabel}</span>
                                    <span class="program-multi-program">
                                        <span class="program-multi-program-slot"
                                            >{programSlot(part.programNumber)}:
                                        </span>
                                        <strong>{programName(part.programNumber, assigned)}</strong>
                                        {#if assigned?.object.programFormat}<ProgramFormatBadge
                                                format={assigned.object.programFormat}
                                            />{/if}
                                    </span>
                                    <span class="program-multi-role">{part.master ? 'Master' : '—'}</span>
                                </button>
                                <AuditionRowButton
                                    name={programName(part.programNumber, assigned)}
                                    active={playbackActive}
                                    {auditionable}
                                    unavailableTitle={assigned
                                        ? 'No Samples with confirmed Wave Data'
                                        : 'Program is not present in this Volume'}
                                    onplay={() => {
                                        if (assigned) onplayprogram(assigned);
                                    }}
                                    {onstop}
                                />
                            </div>
                        {:else}
                            <button
                                type="button"
                                class:active={selectedPartNumber === part.partNumber}
                                data-navigation-index={index}
                                aria-label={`Part ${part.partLabel}, ${programLabel(part.programNumber, assigned)}${part.master ? ', Master' : ''}`}
                                aria-pressed={selectedPartNumber === part.partNumber}
                                onclick={() => onpartselect(part, assigned)}
                                onkeydown={(event) => navigateParts(event, index)}
                            >
                                <span class="program-multi-part">{part.partLabel}</span>
                                <span class="program-multi-program">
                                    <span class="program-multi-program-slot">{programSlot(part.programNumber)}: </span>
                                    <strong>{programName(part.programNumber, assigned)}</strong>
                                    {#if assigned?.object.programFormat}<ProgramFormatBadge
                                            format={assigned.object.programFormat}
                                        />{/if}
                                </span>
                                <span class="program-multi-role">{part.master ? 'Master' : '—'}</span>
                            </button>
                        {/if}
                    {:else}
                        <p class="empty-copy">No matching Multi Parts</p>
                    {/each}
                </div>
            {/if}
        </div>
    {/if}
</section>

{#if objectMenu}
    <ObjectContextMenu
        objectName={objectMenu.objects.length === 1
            ? objectMenu.objects[0]!.name
            : `${objectMenu.objects.length} objects`}
        selectionCount={objectMenu.objects.length}
        left={objectMenu.left}
        top={objectMenu.top}
        onclose={() => (objectMenu = null)}
        onrename={objectRenameAvailable && objectMenu.objects.length === 1
            ? () => onrenameobject(renameTarget(objectMenu!.program))
            : undefined}
        onexportpackage={packageExportAvailable ? () => onexportobjects(objectMenu!.objects) : undefined}
        convertWithMossExportGroups={packageExportAvailable ? (convertWithMoss?.state.exportGroups ?? []) : []}
        onconvertwithmossexport={convertWithMoss
            ? (format: ConvertWithMossFormatDescriptor) => {
                  if (!objectMenu) return;
                  const objects = objectMenu.objects;
                  objectMenu = null;
                  convertWithMoss.startObjectExport(format, objects);
              }
            : undefined}
        convertLabel={`${programConversionTitle(programConversionTarget(objectMenu.program.object.programFormat?.format))}...`}
        onconvert={onconvertprogram &&
        objectMenu.objects.length === 1 &&
        objectMenu.program.object.programFormat?.structurallyValid &&
        programConversionTarget(objectMenu.program.object.programFormat.format)
            ? () => onconvertprogram!(objectMenu!.program)
            : undefined}
        ondelete={objectDeletionAvailable ? () => ondeleteobjects(objectMenu!.objects) : undefined}
    />
{/if}
