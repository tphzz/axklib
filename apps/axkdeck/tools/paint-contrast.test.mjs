import assert from 'node:assert/strict';
import test from 'node:test';
import { contrastRatio, minimumGradientContrast } from './paint-contrast.js';

function compositeOver(fg, alpha, bg) {
    return fg.map((channel, index) => Math.round(channel * alpha + bg[index] * (1 - alpha)));
}

test('contrast includes black/white and symmetric pairings', () => {
    assert.equal(contrastRatio([0, 0, 0], [255, 255, 255]), 21);
    assert.equal(contrastRatio([255, 255, 255], [255, 255, 255]), 1);
    assert.equal(contrastRatio([12, 45, 78], [200, 150, 100]), contrastRatio([200, 150, 100], [12, 45, 78]));
});

test('restored v0.4.0-v0.5.1 and Option 2 action, mode, and semantic pairs meet their thresholds', () => {
    // Copper primary gradient #cc7832 -> #9d5b27 with #ffffff ink (bold command button)
    assert.ok(minimumGradientContrast([255, 255, 255], [[204, 120, 50], [157, 91, 39]]) >= 3.3);
    assert.ok(contrastRatio([255, 255, 255], [157, 91, 39]) >= 5.2);
    // Secondary default #c0c8cf on #1b1e20 (~9.79:1 AAA) and hover #f1f1f1 on 12% steel-blue over #1b1e20
    assert.ok(contrastRatio([192, 200, 207], [27, 30, 32]) >= 9.5);
    assert.ok(contrastRatio([241, 241, 241], compositeOver([104, 151, 187], 0.12, [27, 30, 32])) >= 12.0);
    // Translucent crimson danger #ffe8e8 on rgb(151 48 48 / 72%) over #1b1e20
    assert.ok(contrastRatio([255, 232, 232], compositeOver([151, 48, 48], 0.72, [27, 30, 32])) >= 7.5);
    assert.ok(contrastRatio([255, 232, 232], compositeOver([177, 57, 57], 0.82, [27, 30, 32])) >= 5.5);
    // Active segmented control #ffffff on deep steel blue #4e82a8
    assert.ok(contrastRatio([255, 255, 255], [78, 130, 168]) >= 4.1);
    // Bright accent #6897bb with dark action ink #0b0d0f (audition playhead & switch thumb)
    assert.ok(contrastRatio([11, 13, 15], [104, 151, 187]) >= 6.0);
    // Option 2 hardware-tinted DAW mode pills over #1c1f21 header (AAA >= 8:1)
    assert.ok(contrastRatio([245, 216, 184], compositeOver([204, 120, 50], 0.24, [28, 31, 33])) >= 8.0);
    assert.ok(contrastRatio([204, 240, 236], compositeOver([88, 189, 180], 0.2, [28, 31, 33])) >= 8.5);
    // Muted text #87919a on panel #1b1e20 (~5.4:1 AA), default #c0c8cf (~5.6:1 AA) and strong #e8edf1 (~8.1:1 AAA) on selection #294958
    assert.ok(contrastRatio([135, 145, 154], [27, 30, 32]) >= 5.2);
    assert.ok(contrastRatio([192, 200, 207], [41, 73, 88]) >= 5.5);
    assert.ok(contrastRatio([232, 237, 241], [41, 73, 88]) >= 8.0);
});

test('gradient checks do not substitute an accessible ancestor for a failing bright stop', () => {
    assert.ok(contrastRatio([255, 255, 255], [17, 19, 21]) > 4.5);
    assert.ok(minimumGradientContrast([255, 255, 255], [[204, 120, 50], [157, 91, 39]]) < 4.5);
    assert.ok(minimumGradientContrast([255, 255, 255], [[0, 0, 0], [255, 255, 255], [0, 0, 0]]) < 4.5);
});

test('missing gradient stops fail instead of returning a passing infinity', () => {
    assert.throws(() => minimumGradientContrast([255, 255, 255], []), RangeError);
    assert.throws(() => minimumGradientContrast([255, 255, 255], [[0, 0, 0]]), RangeError);
});
