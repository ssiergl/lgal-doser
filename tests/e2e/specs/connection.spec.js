// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The connection to the device: what the pages of the doser do when it is lost or slow
import { expect, get, open, test, unlockEngineering } from '../../../components/lgal_core/tests/e2e/fixtures.js';

// Safari reports the dropped connection in the console
test.use({ allowErrors: /WebSocket connection to .* failed/ });

// /mock/kill drops every WebSocket connection like a lost network
const kill = page => page.request.post('mock/kill');
const activity = async (page, n) => (await get(page, 'pumps')).pumps[n - 1].activity;

// The clock of the page runs through seconds in a moment, and what the page asks for on the way gets
// here a little later. The answer to a request of our own says that all before it have arrived.
const arrived = page => page.evaluate(() => fetch('login').then(r => r.text()).then(() => {}));

test('the engineering area waits for an answer before it asks again', async ({ page }) => {
  // what the page asks for when it opens gets an answer, what its timers ask for after that has to wait
  const asked = {}, waiting = [];
  await page.route(/\/api\/v1\/(hw\/status|engineering\/telemetry)$/, route => {
    const path = new URL(route.request().url()).pathname;
    asked[path] = (asked[path] || 0) + 1;
    return asked[path] === 1 ? route.continue() : waiting.push(route);
  });
  await page.clock.install();
  await unlockEngineering(page);
  await expect(page.getByRole('heading', { name: 'Clock module (DS3231)' })).toBeVisible();
  await page.clock.runFor(12000);  // the timers: every 3 seconds for the drivers, every 5 for the telemetry
  await arrived(page);
  expect(asked).toEqual({ '/api/v1/hw/status': 2, '/api/v1/engineering/telemetry': 2 });
  for (const route of waiting) await route.continue();
});

// Dead man: priming must stop when the browser is gone
test('priming stops when the connection is lost', async ({ page }) => {
  await open(page, '#/pump/5');
  await page.getByRole('button', { name: 'Start calibration' }).click();
  const hold = page.getByRole('dialog', { name: 'Calibrate pump 5' }).locator('button.hold');
  await hold.hover();
  await page.mouse.down();
  await expect.poll(() => activity(page, 5)).toBe('priming');
  await kill(page);
  await expect.poll(() => activity(page, 5)).toBe('idle');
  await expect(hold).not.toHaveClass(/held/);
  await page.mouse.up();
  await expect(page.locator('header .live')).toHaveClass(/on/);
  expect(await activity(page, 5)).toBe('idle');
});
