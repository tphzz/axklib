export class AxklibApiError extends Error {
    readonly code: string;
    readonly status: number;
    readonly requestId?: string;
    readonly context?: unknown;
    readonly retryable: boolean;

    constructor(
        code: string,
        message: string,
        status: number,
        requestId?: string,
        context?: unknown,
        retryable = false,
    ) {
        super(message);
        this.name = 'AxklibApiError';
        this.code = code;
        this.status = status;
        this.requestId = requestId;
        this.context = context;
        this.retryable = retryable;
    }
}

export function definiteDeviceRefusal(error: unknown): boolean {
    return error instanceof AxklibApiError && error.status >= 400 && error.status < 500 && error.status !== 408;
}
