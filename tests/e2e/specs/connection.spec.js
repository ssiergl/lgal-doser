// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { adminPassword, expect, open, proMode, test, unlockEngineering } from './fixtures.js';

// Safari reports the dropped connection in the console
test.use({ allowErrors: /WebSocket connection to .* failed/ });

// /mock/kill drops every WebSocket connection like a lost network
const kill = page => page.request.post('/mock/kill');
const activity = async (page, n) => (await (await page.request.get('/api/v1/pumps')).json()).pumps[n - 1].activity;

test('live connection drops and comes back by itself', async ({ page }) => {
  await open(page);
  const live = page.locator('header .live');
  await expect(live).toHaveClass(/on/);
  await kill(page);
  await expect(live).not.toHaveClass(/on/);
  await expect(live).toHaveText('Connecting …');
  await expect(live).toHaveClass(/on/, { timeout: 5000 });  // first retry after 1 s
  await expect(live).toHaveText('Live');

  // live values arrive again: a dose shows its progress on the overview
  await page.request.post('/api/v1/pumps/dose?pump=1&ml=2');
  await expect(page.locator('a.pump-card').first().locator('.running')).toBeVisible();
});

// The clock of the page runs through seconds in a moment, and what the page asks for on the way gets
// here a little later. The answer to a request of our own says that all before it have arrived.
const arrived = page => page.evaluate(() => fetch('login').then(r => r.text()).then(() => {}));

// The device is gone without closing its connections (Wi-Fi off, power cut): requests get no answer
test('a device that does not answer', async ({ page }) => {
  await page.clock.install();
  await open(page, '#/settings');
  const time = page.locator('.card').filter({ has: page.getByRole('heading', { name: 'Time', level: 2, exact: true }) });
  const mqtt = page.locator('.card').filter({ has: page.getByRole('heading', { name: 'MQTT / Home Assistant', level: 2, exact: true }) });
  await expect(time).toContainText('Device time');
  await page.goto('/#/');
  const asked = {}, silent = [];
  await page.route('**/api/v1/**', route => {
    const path = new URL(route.request().url()).pathname;
    asked[path] = (asked[path] || 0) + 1;
    silent.push(route);
  });
  await page.goto('/#/settings');
  await expect(time).toContainText('…');
  await page.clock.runFor(15000);
  await expect(time).toContainText('…');
  // one question at a time, although the page asks every 3 seconds
  await arrived(page);
  expect(asked['/api/v1/net/status']).toBe(1);
  expect(asked['/api/v1/mqtt']).toBe(1);
  await page.clock.runFor(6000);
  await expect(time).toContainText('No connection to the device');
  await expect(mqtt).toContainText('No connection to the device');

  // it is back: the cards fill by themselves
  await page.unrouteAll({ behavior: 'ignoreErrors' });
  for (const r of silent) await r.abort().catch(() => {});
  await page.clock.runFor(16000);
  await expect(time).toContainText('Device time');
  await expect(mqtt).not.toContainText('No connection to the device');
});

test('the engineering area waits for an answer before it asks again', async ({ page, cleanup }) => {
  // what the page asks for when it opens gets an answer, what its timers ask for after that does not
  const asked = {}, silent = [];
  await page.route(/\/api\/v1\/(hw\/status|engineering\/telemetry)$/, route => {
    const path = new URL(route.request().url()).pathname;
    asked[path] = (asked[path] || 0) + 1;
    return asked[path] === 1 ? route.continue() : silent.push(route);
  });
  await page.clock.install();
  await unlockEngineering(page, cleanup);
  await expect(page.getByRole('heading', { name: 'Clock module (DS3231)' })).toBeVisible();
  await page.clock.runFor(12000);  // the timers: every 3 seconds for the drivers, every 5 for the telemetry
  await arrived(page);
  expect(asked).toEqual({ '/api/v1/hw/status': 2, '/api/v1/engineering/telemetry': 2 });
  await page.unrouteAll({ behavior: 'ignoreErrors' });
  for (const r of silent) await r.abort().catch(() => {});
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

// The session ends (sign-out elsewhere, restart): the next action leads to the sign-in and back
test.describe('expired session', () => {
  test.use({ allowErrors: /status of 401|WebSocket connection to .* failed/ });
  test('leads to the sign-in and back to the same page', async ({ page }) => {
    await open(page, '#/pump/2');
    await page.request.post('/api/v1/auth/logout');
    await page.getByRole('button', { name: 'Dose', exact: true }).click();
    await expect(page).toHaveURL(/\/login\?next=/);
    await expect(page.locator('#l_hint')).toBeVisible();
    await page.locator('#l_pw').fill(adminPassword);
    await page.locator('#f_login button').click();
    await expect(page).toHaveURL(/\/#\/pump\/2$/);
    await expect(page.getByRole('heading', { name: 'Calcium', level: 1 })).toBeVisible();
    expect(await activity(page, 2)).toBe('idle');  // the dose was not run without a session
  });

  test('the device log leads there as well', async ({ page }) => {
    await open(page, '#/maintenance');
    await proMode(page);
    await page.request.post('/api/v1/auth/logout');
    await page.getByRole('button', { name: 'Show log' }).click();
    await expect(page).toHaveURL(/\/login\?next=/);
    await page.locator('#l_pw').fill(adminPassword);
    await page.locator('#f_login button').click();
    await expect(page).toHaveURL(/\/#\/maintenance$/);
    await page.getByRole('button', { name: 'Show log' }).click();
    await expect(page.locator('pre.log')).toContainText('net: LAN up');
  });
});

// Data shows at once after loading, also when the device answers faster than the first paint
test.describe('fast reloads', () => {
  // WebKit reports a request that a reload cuts off as "cannot load … due to access control
  // checks", although the page catches it
  test.use({ allowErrors: /due to access control checks/ });
  test('data is there right after every reload', async ({ page }) => {
    await open(page, '#/pump/1');
    for (let i = 0; i < 8; i++) {
      await page.reload();
      await expect(page.getByRole('heading', { name: 'KH', level: 1 })).toBeVisible({ timeout: 2000 });
      await expect(page.locator('header .live')).toHaveClass(/on/, { timeout: 2000 });
    }
  });
});
