export const packageBatchTableVirtualizeThreshold = 60;
export const packageBatchTableOverscanRows = 8;

export interface TableWindowInput {
    itemCount: number;
    scrollTop: number;
    viewportHeight: number;
    rowHeight: number;
}

export interface TableWindow {
    virtualized: boolean;
    startIndex: number;
    endIndex: number;
    topSpacerPx: number;
    bottomSpacerPx: number;
}

export function computePackageBatchTableWindow(input: TableWindowInput): TableWindow {
    const itemCount = Math.max(0, Math.floor(input.itemCount));
    if (itemCount <= packageBatchTableVirtualizeThreshold) {
        return {
            virtualized: false,
            startIndex: 0,
            endIndex: itemCount,
            topSpacerPx: 0,
            bottomSpacerPx: 0,
        };
    }

    const rowHeight = Math.max(24, Number.isFinite(input.rowHeight) ? input.rowHeight : 36);
    const viewportHeight = Math.max(
        rowHeight * 6,
        Number.isFinite(input.viewportHeight) && input.viewportHeight > 0 ? input.viewportHeight : rowHeight * 10,
    );
    const maxScrollTop = Math.max(0, itemCount * rowHeight - viewportHeight);
    const clampedScrollTop = Math.max(
        0,
        Math.min(Number.isFinite(input.scrollTop) ? input.scrollTop : 0, maxScrollTop),
    );

    const firstVisible = Math.floor(clampedScrollTop / rowHeight);
    const visibleCount = Math.ceil(viewportHeight / rowHeight);
    const startIndex = Math.max(0, firstVisible - packageBatchTableOverscanRows);
    const endIndex = Math.min(itemCount, firstVisible + visibleCount + packageBatchTableOverscanRows);

    return {
        virtualized: true,
        startIndex,
        endIndex,
        topSpacerPx: startIndex * rowHeight,
        bottomSpacerPx: (itemCount - endIndex) * rowHeight,
    };
}
