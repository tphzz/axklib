import type { FloppyImportWorkflow } from '../../import/floppyWorkflow.svelte';
import type { FilesController } from '../../files/controller.svelte';
import type { FilesystemEntry } from '../../../lib/filesystem';

export async function openASeriesFloppy(
    workflow: FloppyImportWorkflow,
    controller: FilesController,
    documentId: string,
    target?: FilesystemEntry,
): Promise<boolean> {
    if (!workflow.available || workflow.request) return true;
    const revision = controller.revision;
    const destinations = workflow.destinations();
    const scopes = [...destinations.volumeItems, ...destinations.partitionItems];
    let entry = target ?? controller.selected ?? controller.root;
    const visited = new Set<string>();
    while (entry && !visited.has(entry.id)) {
        visited.add(entry.id);
        const bindings = entry.bindings.filter((binding) => binding.documentId === documentId);
        const item = scopes.find((scope) => bindings.some((binding) => scope.id === binding.contentScopeId));
        if (item) {
            if (controller.revision !== revision) throw new Error('The destination changed. Choose it again.');
            workflow.open(item);
            return true;
        }
        entry = entry.parentId ? await controller.lookup({ entryId: entry.parentId }) : null;
    }
    throw new Error('No corresponding A-series partition or volume was found for this destination.');
}
