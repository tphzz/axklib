import { matchesSearch, playbackRowVisible } from '../../lib/auditionVisibility';
import { isStandaloneSample } from '../../lib/sampleRelationships';
import type { WorkspaceView } from '../../lib/types';
import type { CatalogWorkflow } from '../catalog/workflow.svelte';
import type { LaneQueries } from './workflow.svelte';

export interface ActivePlaybackVisibilityInput {
    catalog: CatalogWorkflow;
    view: WorkspaceView;
    queries: LaneQueries;
    showOnlyStandaloneSamples: boolean;
    playingProgramId: string;
    playingSampleBankId: string;
    playingObjectId: string | null;
}

export function isCurrentPlaybackRowVisible(input: ActivePlaybackVisibilityInput): boolean {
    const { catalog, view, queries } = input;
    const bankMembers = catalog.selectedBankId ? catalog.membersForBank(catalog.selectedBankId) : [];
    const memberWaveData = catalog.selectedBankMemberId ? catalog.waveDataForSample(catalog.selectedBankMemberId) : [];
    const sampleWaveData = catalog.selectedSampleId ? catalog.waveDataForSample(catalog.selectedSampleId) : [];

    const visibleProgramIds =
        view === 'programs'
            ? catalog.programs
                  .filter((item) => matchesSearch(`${item.slot} ${item.name}`, queries.primary))
                  .map((item) => item.objectId)
            : [];
    const visibleSampleBankIds =
        view === 'sample-banks'
            ? catalog.sampleBanks
                  .filter((item) => matchesSearch(item.name, queries.primary))
                  .map((item) => item.objectId)
            : view === 'programs'
              ? catalog.sampleBanks
                    .filter((item) => matchesSearch(`${item.name} Sample Bank`, queries.secondary))
                    .map((item) => item.objectId)
              : [];
    const visibleSampleIds =
        view === 'sample-banks'
            ? bankMembers.filter((item) => matchesSearch(item.name, queries.secondary)).map((item) => item.objectId)
            : view === 'samples'
              ? catalog.samples
                    .filter(
                        (item) =>
                            (!input.showOnlyStandaloneSamples || isStandaloneSample(item)) &&
                            matchesSearch(item.name, queries.primary),
                    )
                    .map((item) => item.objectId)
              : view === 'programs'
                ? catalog.samples
                      .filter((item) => matchesSearch(`${item.name} Sample`, queries.secondary))
                      .map((item) => item.objectId)
                : [];
    const visibleWaveDataIds =
        view === 'sample-banks'
            ? memberWaveData.filter((item) => matchesSearch(item.name, queries.tertiary)).map((item) => item.objectKey)
            : view === 'samples'
              ? sampleWaveData
                    .filter((item) => matchesSearch(item.name, queries.secondary))
                    .map((item) => item.objectKey)
              : view === 'wave-data'
                ? catalog.waveData
                      .filter((item) => matchesSearch(item.name, queries.primary))
                      .map((item) => item.objectKey)
                : [];

    return playbackRowVisible({
        view,
        playingProgramId: input.playingProgramId,
        playingSampleBankId: input.playingSampleBankId,
        playingObjectId: input.playingObjectId,
        visibleProgramIds,
        visibleSampleBankIds,
        visibleSampleIds,
        visibleWaveDataIds,
    });
}
