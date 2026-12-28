import type { components } from './generated/axklibApiV1';

export type JobOutputStream = components['schemas']['JobOutputStream'];
export type JobOutputLine = components['schemas']['JobOutputLine'];
export type JobOutputSnapshot = components['schemas']['JobOutputSnapshot'];

export interface JobConsoleState {
    readonly lines: readonly JobOutputLine[];
    readonly truncated: boolean;
}

export const defaultMaxJobConsoleLines = 500;

/**
 * Merges live WebSocket delta lines (`outputLines`) and/or a reconnect `JobSnapshot.output`
 * tail into a bounded, lineNumber-sorted, deduplicated console buffer.
 */
export function mergeJobConsoleOutput(
    current: JobConsoleState,
    incoming: { outputLines?: readonly JobOutputLine[]; output?: JobOutputSnapshot | null },
    maxLines = defaultMaxJobConsoleLines,
): JobConsoleState {
    const delta = incoming.outputLines;
    const snapshot = incoming.output;
    if ((!delta || delta.length === 0) && (!snapshot || (snapshot.lines.length === 0 && !snapshot.truncated))) {
        return current;
    }

    const byLine = new Map<number, JobOutputLine>();
    for (const line of current.lines) byLine.set(line.lineNumber, line);
    if (snapshot) {
        for (const line of snapshot.lines) byLine.set(line.lineNumber, line);
    }
    if (delta) {
        for (const line of delta) byLine.set(line.lineNumber, line);
    }

    const sorted = Array.from(byLine.values()).sort((left, right) => left.lineNumber - right.lineNumber);
    const trimmed = sorted.length > maxLines ? sorted.slice(sorted.length - maxLines) : sorted;
    const truncated = current.truncated || Boolean(snapshot?.truncated) || sorted.length > maxLines;

    if (
        truncated === current.truncated &&
        trimmed.length === current.lines.length &&
        trimmed.every(
            (line, index) =>
                line.lineNumber === current.lines[index]?.lineNumber &&
                line.stream === current.lines[index]?.stream &&
                line.text === current.lines[index]?.text,
        )
    ) {
        return current;
    }

    return { lines: trimmed, truncated };
}
