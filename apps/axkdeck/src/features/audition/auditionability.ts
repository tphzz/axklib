import {
    auditionableProgramIds,
    auditionableSampleBankIds,
    auditionableSampleIds,
    stereoSampleIds,
} from '../../lib/sampleRelationships';
import type { CatalogWorkflow } from '../catalog/workflow.svelte';

const emptyPrograms: CatalogWorkflow['programs'] = [];

export function auditionabilityIndex(catalog: CatalogWorkflow, cached?: AuditionabilityIndex) {
    const programs = catalog.programs ?? emptyPrograms;
    if (
        cached?.relationships === catalog.relationships &&
        cached.waveData === catalog.waveData &&
        cached.programs === programs &&
        cached.sampleBanks === catalog.sampleBanks &&
        cached.samples === catalog.samples
    )
        return cached;
    const sampleIds = auditionableSampleIds(catalog.relationships, catalog.waveData);
    const sampleBankIds = auditionableSampleBankIds(
        catalog.relationships,
        catalog.sampleBanks,
        catalog.samples,
        sampleIds,
    );
    return {
        relationships: catalog.relationships,
        waveData: catalog.waveData,
        programs,
        sampleBanks: catalog.sampleBanks,
        samples: catalog.samples,
        sampleIds,
        sampleBankIds,
        programIds: auditionableProgramIds(
            catalog.relationships,
            programs,
            catalog.sampleBanks,
            catalog.samples,
            sampleIds,
            sampleBankIds,
        ),
        stereoIds: stereoSampleIds(catalog.relationships, catalog.waveData),
        objectIds: new Set([...sampleIds, ...catalog.waveData.map((item) => item.objectKey)]),
    };
}

export interface AuditionabilityIndex {
    relationships: CatalogWorkflow['relationships'];
    waveData: CatalogWorkflow['waveData'];
    programs: CatalogWorkflow['programs'];
    sampleBanks: CatalogWorkflow['sampleBanks'];
    samples: CatalogWorkflow['samples'];
    objectIds: Set<string>;
    sampleIds: Set<string>;
    sampleBankIds: Set<string>;
    programIds: Set<string>;
    stereoIds: Set<string>;
}
