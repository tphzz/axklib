import type { ASeriesPreferences } from '../../../lib/aSeriesPreferences.svelte';
import { createTransport } from '../../../lib/createTransport';
import { MutationCapacityWorkflow } from '../../mutation/capacityWorkflow.svelte';

export function createCapacityConnection(preferences: ASeriesPreferences) {
    const capacity = new MutationCapacityWorkflow(preferences);
    const transport = createTransport((check) => capacity.review(check));
    return { transport, capacity };
}
