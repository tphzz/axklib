<script lang="ts">
    import { batchDecisionKey } from '../../features/import/packageBatchPlanning';
    import type { BatchPackageItem } from '../../features/import/packageBatchTypes';
    import type { ImageSessionPackageImportPlan, PackageOpaqueSequenceDecision } from '../transport';

    interface Props {
        sequences: ImageSessionPackageImportPlan['opaqueSequences'];
        conflictItems: readonly BatchPackageItem[];
        opaqueSequenceActions: Record<string, PackageOpaqueSequenceDecision['action']>;
        busy: boolean;
        onopaquesequenceaction: (
            itemId: string,
            nodeId: string,
            action: PackageOpaqueSequenceDecision['action'],
        ) => void;
    }

    let { sequences, conflictItems, opaqueSequenceActions, busy, onopaquesequenceaction }: Props = $props();
</script>

<section class="batch-sequence-decisions" aria-label="Sequence decisions">
    {#each sequences as sequence (`${sequence.packageIndex}:${sequence.nodeId}`)}
        {@const packageIndex = sequence.packageIndex ?? 0}
        {@const item = conflictItems[packageIndex]}
        {@const selected = item
            ? (opaqueSequenceActions[batchDecisionKey(item.id, sequence.nodeId)] ?? sequence.action)
            : sequence.action}
        {#if item}
            <fieldset>
                <legend>Sequence “{sequence.name || 'Unnamed'}” could not be decoded</legend>
                <small>Choose whether to preserve its original bytes or leave it out.</small>
                <label>
                    <input
                        type="radio"
                        name={`batch-sequence-${packageIndex}-${sequence.nodeId}`}
                        checked={selected === 'PRESERVE_UNCHANGED'}
                        disabled={busy}
                        onchange={() => onopaquesequenceaction(item.id, sequence.nodeId, 'PRESERVE_UNCHANGED')}
                    />
                    Preserve unchanged
                </label>
                <label>
                    <input
                        type="radio"
                        name={`batch-sequence-${packageIndex}-${sequence.nodeId}`}
                        checked={selected === 'SKIP'}
                        disabled={busy}
                        onchange={() => onopaquesequenceaction(item.id, sequence.nodeId, 'SKIP')}
                    />
                    Skip Sequence
                </label>
            </fieldset>
        {/if}
    {/each}
</section>

<style>
    .batch-sequence-decisions {
        display: grid;
        gap: 10px;
        padding: 10px;
        border: 1px solid color-mix(in srgb, var(--color-warning) 50%, transparent);
        border-radius: 6px;
        background: color-mix(in srgb, var(--color-warning) 10%, transparent);
    }

    .batch-sequence-decisions fieldset {
        display: grid;
        gap: 8px;
        border: 0;
        padding: 0;
    }

    .batch-sequence-decisions small {
        color: var(--color-text-muted);
        font-size: var(--dialog-metadata-font-size);
    }

    .batch-sequence-decisions label {
        display: flex;
        align-items: center;
        gap: 8px;
    }
</style>
