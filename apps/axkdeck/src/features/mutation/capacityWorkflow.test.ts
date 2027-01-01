import { describe, expect, it, vi } from 'vitest';
import { MutationCapacityWorkflow } from './capacityWorkflow.svelte';
import { ASeriesPreferences } from '../../lib/aSeriesPreferences.svelte';
import { fitsCapacity } from '../../test/samplerCapacityFixture';
import type { CapacityAdmission } from '../../lib/importCapacity';
import { volumeCapacityFixture } from '../../test/volumeCapacityFixture';

function workflow(generation: 'A3000' | 'A4000_A5000' = 'A4000_A5000') {
    return new MutationCapacityWorkflow(new ASeriesPreferences({ load: async () => generation, save: async () => {} }));
}
const report = volumeCapacityFixture();
const fits: CapacityAdmission = { ...fitsCapacity, target: 'A4000_A5000', reports: [report] };

describe('mutation capacity review', () => {
    it.each(['A3000', 'A4000_A5000'] as const)(
        'automatically validates fitting mutations for %s without opening a dialog',
        async (target) => {
            const review = workflow(target);
            const check = vi.fn(async (policy) => ({ ...fits, target: policy.target }));
            const pending = review.review(check);
            try {
                await vi.waitFor(() => expect(check).toHaveBeenCalledOnce());
                expect(review.request).toBeNull();
                expect(await pending).toEqual({ target });
            } finally {
                review.dispose();
                await pending.catch(() => undefined);
            }
        },
    );

    it('rejects a failed or mismatched initial inspection without opening a review', async () => {
        for (const check of [
            async () => {
                throw new Error('Disconnected');
            },
            async () => ({ ...fits, target: 'A3000' as const }),
        ]) {
            const review = workflow('A4000_A5000');
            await expect(review.review(check)).rejects.toThrow();
            expect(review.request).toBeNull();
        }
    });

    it('uses the preference and skips the dialog for plain filesystem changes', async () => {
        const review = workflow();
        const check = vi.fn(async (policy) => ({ ...fitsCapacity, target: policy.target }));
        expect(await review.review(check)).toEqual({ target: 'A4000_A5000' });
        expect(review.request).toBeNull();
        expect(check).toHaveBeenCalledWith({ target: 'A4000_A5000' });
    });

    it('opens the dialog on refusal and permits switching to a fitting target', async () => {
        const review = workflow('A3000');
        const check = vi.fn(async (policy) => ({
            ...fits,
            target: policy.target,
            allowed: policy.target === 'A4000_A5000',
        }));
        const pending = review.review(check);
        await vi.waitFor(() => expect(review.request).not.toBeNull());
        expect(review.request?.review.message).toContain('does not fit');
        await review.submit();
        expect(review.request?.review.message).toContain('does not fit');
        review.request!.review.target = 'A4000_A5000';
        review.request!.review.reset();
        await review.inspect();
        await review.submit();
        expect(await pending).toEqual({ target: 'A4000_A5000' });
        expect(check).toHaveBeenCalledTimes(4);
        expect(review.request).toBeNull();
    });

    it('retains the specific failure message when switching to another overflowing target', async () => {
        const review = workflow('A3000');
        const check = vi.fn(async (policy) => ({
            ...fits,
            target: policy.target,
            allowed: false,
            reports: [
                {
                    ...report,
                    profiles: report.profiles.map((profile) => ({
                        ...profile,
                        status: 'DOES_NOT_FIT' as const,
                        reasons: [
                            {
                                code: 'LOAD_ALLOCATION_FAILED' as const,
                                message:
                                    policy.target === 'A3000'
                                        ? 'A3000 memory limit exceeded.'
                                        : 'A4000/A5000 slot limit exceeded.',
                            },
                        ],
                    })),
                },
            ],
        }));
        const pending = review.review(check);
        const rejection = expect(pending).rejects.toThrow('cancelled');
        await vi.waitFor(() => expect(review.request).not.toBeNull());
        expect(review.request?.review.message).toContain('A3000 memory limit exceeded.');
        review.request!.review.target = 'A4000_A5000';
        review.request!.review.reset();
        await review.inspect();
        expect(review.request?.review.message).toContain('A4000/A5000 slot limit exceeded.');
        review.cancel();
        await rejection;
    });

    it('cancels a refused capacity review without a policy during re-inspection', async () => {
        const review = workflow();
        const pending = review.review(async (policy) => ({ ...fits, target: policy.target, allowed: false }));
        const rejection = expect(pending).rejects.toThrow('nothing was written');
        await vi.waitFor(() => expect(review.request).not.toBeNull());
        let resolve!: (value: CapacityAdmission) => void;
        review.request!.check = () =>
            new Promise((done) => {
                resolve = done;
            });
        const inspect = review.inspect();
        review.cancel();
        resolve(fits);
        await inspect;
        await rejection;
        expect(review.request).toBeNull();
    });

    it('clears a prior admission when re-inspection fails', async () => {
        const review = workflow();
        const pending = review.review(async (policy) => ({ ...fits, target: policy.target, allowed: false }));
        const rejection = expect(pending).rejects.toThrow('cancelled');
        await vi.waitFor(() => expect(review.request).not.toBeNull());
        review.request!.check = async () => {
            throw new Error('Disconnected');
        };
        await review.inspect();
        expect(review.request?.review.message).toBe('Disconnected');
        expect(review.request?.review.admission).toBeNull();
        review.cancel();
        await rejection;
    });

    it('disposes a pending refusal review without a policy', async () => {
        const review = workflow();
        const pending = review.review(async (policy) => ({ ...fits, target: policy.target, allowed: false }));
        const rejection = expect(pending).rejects.toThrow('cancelled');
        await vi.waitFor(() => expect(review.request).not.toBeNull());
        review.dispose();
        await rejection;
        expect(review.request).toBeNull();
    });
});
