import assert from 'node:assert/strict';
import test from 'node:test';
import { contrastRatio, minimumGradientContrast } from './paint-contrast.js';

test('contrast includes black/white and symmetric pairings', () => {
    assert.equal(contrastRatio([0, 0, 0], [255, 255, 255]), 21);
    assert.equal(contrastRatio([255, 255, 255], [255, 255, 255]), 1);
    assert.equal(contrastRatio([12, 45, 78], [200, 150, 100]), contrastRatio([200, 150, 100], [12, 45, 78]));
});

test('approved Option 1 action, border, and semantic pairs meet WCAG 2.1 AA thresholds', () => {
    assert.ok(contrastRatio([245, 247, 250], [55, 101, 137]) >= 5.7); // Primary default #f5f7fa on #376589
    assert.ok(contrastRatio([245, 247, 250], [64, 113, 152]) >= 4.8); // Primary hover #f5f7fa on #407198
    assert.ok(contrastRatio([238, 241, 244], [33, 38, 44]) >= 13.0); // Secondary default #eef1f4 on #21262c
    assert.ok(contrastRatio([238, 241, 244], [42, 48, 56]) >= 11.0); // Secondary hover #eef1f4 on #2a3038
    assert.ok(contrastRatio([245, 247, 250], [135, 50, 56]) >= 7.6); // Danger default #f5f7fa on #873238
    assert.ok(contrastRatio([245, 247, 250], [153, 60, 66]) >= 6.3); // Danger hover #f5f7fa on #993c42
    assert.ok(contrastRatio([14, 18, 21], [101, 147, 184]) >= 5.7); // Action text #0e1215 on accent #6593b8 (5.75:1)
    assert.ok(contrastRatio([14, 18, 21], [78, 168, 160]) >= 6.6); // Files mode #0e1215 on #4ea8a0
    assert.ok(contrastRatio([94, 106, 119], [25, 28, 32]) >= 3.0); // Control border #5e6a77 vs panel #191c20
    assert.ok(contrastRatio([141, 152, 164], [35, 39, 45]) >= 5.0); // Muted text #8d98a4 on raised #23272d
    assert.ok(contrastRatio([200, 208, 216], [35, 60, 80]) >= 7.0); // Default text #c8d0d8 on selection #233c50
});

test('gradient checks do not substitute an accessible ancestor for a failing bright stop', () => {
    assert.ok(contrastRatio([255, 255, 255], [18, 21, 24]) > 4.5);
    assert.ok(minimumGradientContrast([255, 255, 255], [[204, 120, 50], [157, 91, 39]]) < 4.5);
    assert.ok(minimumGradientContrast([255, 255, 255], [[0, 0, 0], [255, 255, 255], [0, 0, 0]]) < 4.5);
});

test('missing gradient stops fail instead of returning a passing infinity', () => {
    assert.throws(() => minimumGradientContrast([255, 255, 255], []), RangeError);
    assert.throws(() => minimumGradientContrast([255, 255, 255], [[0, 0, 0]]), RangeError);
});
