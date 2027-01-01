import { describe, expect, it, vi } from 'vitest';
import { openASeriesFloppy } from './floppyFilesImport';
import type { FloppyImportWorkflow } from '../../import/floppyWorkflow.svelte';
import type { FilesController } from '../../files/controller.svelte';
import { filesystemEntry } from '../../../lib/testing/filesystem';

function setup() {
    const volume = { id: 'semantic-volume', name: 'Not a filename' };
    const parent = filesystemEntry({
        id: 'directory',
        parentId: 'root',
        bindings: [{ documentId: 'document-a', objectId: null, contentScopeId: volume.id }],
    });
    const file = filesystemEntry({ id: 'file', parentId: parent.id, kind: 'file' });
    const workflow = {
        available: true,
        request: null,
        destinations: () => ({ volumeItems: [volume], partitionItems: [] }),
        open: vi.fn(),
    };
    const controller = { revision: 1, selected: null, root: parent, lookup: vi.fn().mockResolvedValue(parent) };
    const run = () =>
        openASeriesFloppy(
            workflow as unknown as FloppyImportWorkflow,
            controller as unknown as FilesController,
            'document-a',
            file,
        );
    return { run, workflow, controller, volume };
}

describe('A-series Files floppy destination', () => {
    it('resolves a selected file through its parent identity for explicit menu commands', async () => {
        const { run, workflow, volume } = setup();
        expect(await run()).toBe(true);
        expect(workflow.open).toHaveBeenCalledWith(volume);
    });
    it('rejects a revision change during ancestry lookup rather than opening a stale destination', async () => {
        const { run, controller, workflow } = setup();
        controller.lookup.mockImplementationOnce(async () => {
            controller.revision++;
            return controller.root;
        });
        await expect(run()).rejects.toThrow('destination changed');
        expect(workflow.open).not.toHaveBeenCalled();
    });
});
