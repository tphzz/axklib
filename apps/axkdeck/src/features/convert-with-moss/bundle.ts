import { ConvertWithMossExportWorkflow } from '../export/convertWithMossWorkflow.svelte';
import { ConvertWithMossImportWorkflow } from '../import/convertWithMossWorkflow.svelte';
import type { PackageBatchImportWorkflow } from '../import/packageBatchWorkflow.svelte';
import type { PickerController } from '../dialogs/picker';
import type { ImageSessionWorkflow } from '../image-session/workflow.svelte';
import type { JobController } from '../jobs/actions';
import type { ImageTransport } from '../../lib/transport';
import { ConvertWithMossState, provideConvertWithMoss, type ConvertWithMossContext } from './state.svelte';

interface BundleDependencies {
    transport: ImageTransport;
    jobs: JobController;
    picker: PickerController;
    isDesktop: boolean;
    imageSession: ImageSessionWorkflow;
    packageBatchImport: PackageBatchImportWorkflow;
}

export interface ConvertWithMossBundle {
    readonly state: ConvertWithMossState;
    readonly importWorkflow: ConvertWithMossImportWorkflow;
    readonly exportWorkflow: ConvertWithMossExportWorkflow;
    readonly context: ConvertWithMossContext;
    load: () => Promise<void>;
    dispose: () => void;
}

export function createConvertWithMossBundle(dependencies: BundleDependencies): ConvertWithMossBundle {
    const state = new ConvertWithMossState(dependencies.transport);
    const importWorkflow = new ConvertWithMossImportWorkflow({
        transport: dependencies.transport,
        jobs: dependencies.jobs,
        picker: dependencies.picker,
        packageBatchImport: dependencies.packageBatchImport,
        isDesktop: dependencies.isDesktop,
        setStatus: (status) => dependencies.imageSession.setStatus(status),
    });
    const exportWorkflow = new ConvertWithMossExportWorkflow({
        transport: dependencies.transport,
        jobs: dependencies.jobs,
        picker: dependencies.picker,
        isDesktop: dependencies.isDesktop,
        session: () => dependencies.imageSession.documentSnapshot,
        setStatus: (status) => dependencies.imageSession.setStatus(status),
    });

    const context = provideConvertWithMoss({
        state,
        isDesktop: dependencies.isDesktop,
        transport: dependencies.transport,
        startImport: (format, target) => {
            if (!dependencies.imageSession.packageImportAvailable) return;
            if (target) dependencies.imageSession.selectSource(target);
            const imageName = dependencies.imageSession.activeLocation?.displayName ?? 'Open image';
            const targetLabel = target ? `${imageName} · ${target.name}` : imageName;
            importWorkflow.open(format, target, targetLabel);
        },
        startTreeExport: (format, item) => {
            if (dependencies.imageSession.sessionId === null) return;
            dependencies.imageSession.selectSource(item);
            void exportWorkflow.startForTreeItem(format, item);
        },
        startObjectExport: (format, objects) => {
            if (dependencies.imageSession.sessionId === null || objects.length === 0) return;
            void exportWorkflow.startForObjects(format, objects);
        },
    });

    return {
        state,
        importWorkflow,
        exportWorkflow,
        context,
        load: async () => {
            await state.load();
        },
        dispose: () => {
            importWorkflow.dispose();
            exportWorkflow.dispose();
        },
    };
}
