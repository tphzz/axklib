<script lang="ts">
    import { onMount, untrack } from 'svelte';
    import type { AuditionWorkflow } from '../audition/workflow.svelte';
    import type { ObjectEditorDocument, ObjectEditorWorkflow } from '../object-editor/workflow.svelte';
    import { objectEditorAdapter } from '../object-editor/registry';
    import { BankDraft } from '../devices/a-series/bank/draft.svelte';
    import type { LowerZoneController } from './controller.svelte';
    import type { LowerZoneHostAdapter } from './protocol';

    let {
        controller,
        editors,
        audition,
        sessionId,
        adapter,
    }: {
        controller: LowerZoneController;
        editors: ObjectEditorWorkflow;
        audition: AuditionWorkflow;
        sessionId: number | null;
        adapter?: LowerZoneHostAdapter;
    } = $props();

    const selectedObjectId = $derived.by(() => {
        const selection = controller.workspaceMeta.selection;
        if (!selection) return null;
        if (selection.kind === 'program') return selection.program.objectId;
        if (selection.kind === 'sample-bank' || selection.kind === 'sample') return selection.item.objectId;
        return null;
    });

    $effect(() => {
        controller.handleSessionChange(sessionId);
    });

    $effect(() => {
        const detached = controller.detached;
        const session = sessionId;
        const objectId = selectedObjectId;
        const mode = controller.workspaceMeta.mode;
        const formatId = controller.workspaceMeta.documentFormatId;
        const view = controller.workspaceMeta.workspaceView;
        const isActiveView =
            mode === 'device' &&
            (!formatId || formatId === 'yamaha.a-series') &&
            view !== 'wave-data' &&
            view !== 'sequences';
        let current = true;
        if (!detached || session === null || !objectId || !isActiveView) {
            controller.activeDocument = null;
            if (detached) editors.visible = false;
            return;
        }
        const existing = untrack(() => editors.find(session, objectId));
        if (existing) {
            controller.activeDocument = existing;
            editors.visible = Boolean(existing.detail && objectEditorAdapter(existing.detail));
            return;
        }
        controller.activeDocument = null;
        void untrack(() => editors.load(session, objectId))
            .then((doc) => {
                if (!current) return;
                controller.activeDocument = doc;
                if (controller.detached) {
                    editors.visible = Boolean(doc?.detail && objectEditorAdapter(doc.detail));
                }
            })
            .catch(() => {
                if (current) {
                    controller.activeDocument = null;
                    if (controller.detached) editors.visible = false;
                }
            });
        return () => {
            current = false;
        };
    });

    $effect(() => {
        if (!controller.detached) return;
        const doc: ObjectEditorDocument | null = controller.activeDocument;
        // Track all reactive fields that must push a fresh snapshot to the detached window.
        controller.workspaceMeta;
        controller.aSeriesMeta;
        editors.locked;
        editors.documents;
        editors.comparison.count;
        editors.comparison.status;
        editors.comparison.entries;
        audition.state.status;
        audition.state.objectId;
        audition.state.draft;
        audition.state.error;
        audition.playingProgramId;
        audition.playingSampleBankId;
        audition.auditionableSampleObjectIds;
        audition.auditionableSampleBankObjectIds;
        audition.autoplay;
        if (doc) {
            doc.detail;
            doc.draft.revision;
            doc.draft.storedValues;
            if (doc.draft instanceof BankDraft) doc.draft.member;
            doc.conflict;
            doc.status;
            doc.phase;
            doc.jobId;
            doc.inputErrors;
            doc.previewMemberId;
            doc.previewDetail;
            doc.previewStatus;
            doc.programAssignmentId;
        }
        untrack(() => controller.publishIfChanged());
    });

    onMount(() => {
        let disposed = false;
        if (adapter) {
            void controller.connect(adapter);
        } else if ('__TAURI_INTERNALS__' in window) {
            void import('./desktop')
                .then(async ({ desktopLowerZoneHostAdapter }) => {
                    if (disposed) return;
                    await controller.connect(desktopLowerZoneHostAdapter);
                    if (disposed) controller.dispose();
                })
                .catch(() => undefined);
        }
        return () => {
            disposed = true;
            controller.dispose();
        };
    });
</script>
