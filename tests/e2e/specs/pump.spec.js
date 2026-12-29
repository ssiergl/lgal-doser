// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { expect, open, proMode, test } from './fixtures.js';

const schedule = page => page.locator('section, .card').filter({ has: page.getByRole('heading', { name: 'Schedule', level: 2 }) }).last();

test('change the daily amount, save, reload', async ({ page, cleanup }) => {
  await open(page, '#/pump/2');
  const amount = page.getByRole('textbox', { name: 'Daily amount ml' });
  const save = async value => {
    await amount.fill(value);
    const done = page.waitForResponse(r => r.url().includes('/api/v1/pumps/schedule') && r.request().method() === 'PUT');
    await schedule(page).getByRole('button', { name: 'Save' }).click();
    expect((await done).ok()).toBe(true);
    await expect(page.getByRole('status').filter({ hasText: 'Schedule saved' })).toBeVisible();
  };
  const mlOf = async () => (await (await page.request.get('/api/v1/pumps/schedule?pump=2')).json()).ml;
  const before = await amount.inputValue();
  const restore = cleanup(() => save(before));
  await save('24');
  expect(await mlOf()).toBe(24);
  await expect(page.getByText(/\b4 ml/).first()).toBeVisible();  // 6 doses × 4 ml
  await page.reload();
  await expect(amount).toHaveValue('24');
  await restore();
  expect(String(await mlOf())).toBe(before);
});

test('pro view: unsaved changes can be discarded', async ({ page }) => {
  await open(page, '#/pump/1');
  await proMode(page);
  const amount = page.getByRole('textbox', { name: 'Amount per day ml' });
  const save = schedule(page).getByRole('button', { name: 'Save' });
  await expect(save).toBeDisabled();
  await amount.fill('66');
  await expect(save).toBeEnabled();
  await expect(schedule(page).getByText('Unsaved')).toBeVisible();
  await schedule(page).getByRole('button', { name: 'Discard' }).click();
  await expect(amount).toHaveValue('60');
  await expect(save).toBeDisabled();
});

test('dose now runs and shows on the overview', async ({ page }) => {
  await open(page, '#/pump/1');
  await page.getByRole('textbox', { name: 'Amount ml', exact: true }).fill('3');
  await page.getByRole('button', { name: 'Dose', exact: true }).click();
  await expect(page.getByText('3 ml started')).toBeVisible();
  await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
  await expect(page.locator('a.pump-card').first().locator('.running')).toBeVisible();
});

// In the simple view filling the tube only in the calibration dialog: nothing to press by accident
test('hold to fill primes only while held', async ({ page }) => {
  await open(page, '#/pump/5');
  await expect(page.locator('main button.hold')).toHaveCount(0);
  await expect(page.getByRole('heading', { name: 'Fill tube' })).toHaveCount(0);
  await page.getByRole('button', { name: 'Start calibration' }).click();
  const dialog = page.getByRole('dialog', { name: 'Calibrate pump 5' });
  const hold = dialog.locator('button.hold');
  await expect(hold).toHaveText('Hold to fill');
  await hold.hover();
  await page.mouse.down();
  await expect(hold).toHaveClass(/held/);
  await expect.poll(async () => (await (await page.request.get('/api/v1/pumps')).json()).pumps[4].activity).toBe('priming');
  await page.mouse.up();
  await expect(hold).not.toHaveClass(/held/);
  await expect.poll(async () => (await (await page.request.get('/api/v1/pumps')).json()).pumps[4].activity).toBe('idle');
  await dialog.getByRole('button', { name: 'Cancel' }).click();
  await expect(dialog).toHaveCount(0);
});

const card = (page, title) => page.locator('section.card').filter({ has: page.getByRole('heading', { name: title, level: 2, exact: true }) });
const pumpOf = async (page, n) => (await (await page.request.get('/api/v1/pumps')).json()).pumps[n - 1];

test('a running dose can be stopped', async ({ page }) => {
  await open(page, '#/pump/3');
  const c = card(page, 'Dose now');
  await c.getByRole('textbox', { name: 'Amount ml', exact: true }).fill('40');
  await c.getByRole('button', { name: 'Dose', exact: true }).click();
  await expect(c.getByText(/^[\d.]+ of 40 ml$/)).toBeVisible();
  await expect(c.getByRole('button', { name: 'Dose', exact: true })).toBeDisabled();
  await c.getByRole('button', { name: /Stop$/ }).click();
  await expect(c.getByRole('button', { name: 'Dose', exact: true })).toBeEnabled();
  expect((await pumpOf(page, 3)).activity).toBe('idle');
  await expect(card(page, 'Consumption').getByText(/^Dose · [\d.]+ ml · stopped$/)).toBeVisible();
});

test('last run: a dose that a power cut ended', async ({ page }) => {
  await page.routeWebSocket(/./, () => {});  // no status push: it would bring the last run of the mock
  await page.route('**/api/v1/pumps', async route => {
    const j = await (await route.fetch()).json();
    j.pumps[0].last = { result: 'interrupted', activity: 'dosing', target_ml: 5, done_ml: 5, at: 1794000000 };
    await route.fulfill({ json: j });
  });
  await open(page, '#/pump/1');
  await expect(page.locator('section.usage').getByText('Dose · 5 ml · interrupted (device off), counted in full')).toBeVisible();
});

// The alarm stays until a dose succeeds, so it says why, and that it does not end by itself
test('a dose that failed or was missed is an alarm of the pump', async ({ page }) => {
  await page.routeWebSocket(/./, () => {});  // no status push: it would bring the last run of the mock
  let alarm = { level: 'critical', reason: 'supply_low' }, skipped = 1, skip = 'supply_low', last = 'success', mode = 'auto';
  await page.route('**/api/v1/pumps', async route => {
    const j = await (await route.fetch()).json();
    j.pumps[0].last = { result: last, activity: 'dosing', target_ml: 5, done_ml: 5, at: 1794000000 };
    j.pumps[0].mode = mode;
    j.pumps[0].calibration.tube_changed = false;  // other tests replace its tube
    await route.fulfill({ json: j });
  });
  await page.route('**/api/v1/schedule/status', async route => {
    const j = await (await route.fetch()).json();
    Object.assign(j.pumps[0], { dose_alarm: alarm, skipped, last_skip: { reason: skip, at: 1794000000, local: '2026-11-07 07:20' } });
    await route.fulfill({ json: j });
  });
  const red = page.locator('section.notice.err li'), yellow = page.locator('section.notice.warn li');
  await open(page, '#/pump/1');
  await expect(red).toHaveText(['Dose failed: 24 V supply too low – alarm until a dose runs again']);
  await expect(yellow).toHaveCount(0);  // the one skipped dose is that one
  await open(page);
  await expect(page.locator('main a.pump-card').first().getByLabel('1 error')).toBeVisible();

  const show = async set => { set(); await page.goto('/#/pump/1'); await page.reload(); };
  await show(() => { alarm = { level: 'warning', reason: 'missed' }; skipped = 3; skip = 'missed'; });
  await expect(yellow).toHaveText(['Dose failed: missed (device off) – alarm until a dose runs again', '3 doses skipped today']);
  await expect(red).toHaveCount(0);
  await show(() => { alarm = { level: 'critical', reason: 'driver_unavailable' }; skipped = 1; });
  await expect(red).toHaveText(['Pump driver did not answer – alarm until a dose runs again']);
  await expect(yellow).toHaveText(['1 doses skipped today']);  // for another reason
  await show(() => { mode = 'manual_only'; skipped = 0; });
  await expect(red).toHaveText(['Pump driver does not answer']);
  // the last run says it in more detail
  await show(() => { alarm = { level: 'critical', reason: 'fault' }; last = 'fault'; mode = 'auto'; });
  await expect(red).toHaveText(['Last run stopped: driver fault']);
  await show(() => { last = 'aborted'; });
  await expect(red).toHaveText(['Dose failed: driver fault – alarm until a dose runs again']);
  await show(() => { alarm = null; });
  await expect(page.locator('main .pump-tabs')).toBeVisible();
  await expect(page.locator('section.notice')).toHaveCount(0);
});

// The driver notices it some revolutions after the start (the mock after a second)
test('a motor that is not connected stops the dose, and the page says so', async ({ page, cleanup }) => {
  const connect = cleanup(() => page.request.post('/mock/motor?open=0'));
  await page.request.post('/mock/motor?open=3');
  await open(page, '#/pump/3');
  await proMode(page);
  const c = card(page, 'Dose now');
  await c.getByRole('textbox', { name: 'Amount ml', exact: true }).fill('4.5');
  await c.getByRole('button', { name: 'Dose', exact: true }).click();
  const notice = page.locator('section.notice.err');
  await expect(notice).toContainText('Last run stopped: motor not connected');
  await expect(card(page, 'Consumption').getByText('Dose · 0 ml · motor not connected')).toBeVisible();
  await open(page, '#/history/3');
  const row = page.locator('.hi-list li').filter({ hasText: '0 of 4.5 ml' }).first();  // each browser leaves one
  await expect(row.locator('.hi-c')).toHaveText('motor not connected');
  await expect(row.locator('.hi-c')).toHaveClass(/err/);

  // connected again: the next dose runs, and the cause of the fault is gone with it
  await connect();
  await open(page, '#/pump/3');
  await c.getByRole('textbox', { name: 'Amount ml', exact: true }).fill('0.5');
  await c.getByRole('button', { name: 'Dose', exact: true }).click();
  await expect(card(page, 'Consumption').getByText('Dose · 0.5 ml · done')).toBeVisible();
  await expect(notice).toHaveCount(0);
});

test('tube replaced (pro view): asks first, then resets the counter', async ({ page, cleanup }) => {
  const hours = Math.floor((await pumpOf(page, 2)).tube.hours);  // the counter is set in whole hours
  cleanup(async () => { await page.request.post(`/api/v1/pumps/tube?pump=2&hours=${hours}`); });
  await page.request.post('/api/v1/pumps/tube?pump=2&hours=120');
  await open(page, '#/pump/2');
  await proMode(page);
  const c = card(page, 'Consumption');
  await expect(c.getByText(/^120 of \d+ h$/)).toBeVisible();
  const ask = page.getByRole('alertdialog');
  await c.getByRole('button', { name: 'Pump tube replaced' }).click();
  await expect(ask).toContainText('Reset the pump tube counter of pump 2?');
  await ask.getByRole('button', { name: 'Cancel' }).click();
  expect((await pumpOf(page, 2)).tube.hours).toBe(120);

  await c.getByRole('button', { name: 'Pump tube replaced' }).click();
  await ask.getByRole('button', { name: 'Pump tube replaced' }).click();
  await expect(c.getByRole('status')).toHaveText('Pump tube counter reset – please fill and calibrate again');
  await expect(c.getByText(/^0 of \d+ h$/)).toBeVisible();
  expect((await pumpOf(page, 2)).tube.hours).toBe(0);
  // a new tube: calibrate again
  await expect(page.locator('section.notice.warn')).toContainText('New pump tube – calibrate again');
});

// Pro view: fill and empty the tube from the consumption card, both always there; emptying
// runs backwards
test('empty and fill the tube (pro view)', async ({ page }) => {
  await open(page, '#/pump/5');
  await expect(card(page, 'Consumption').locator('button.hold')).toHaveCount(0);
  await proMode(page);
  const c = card(page, 'Consumption');
  const fill = c.getByRole('button', { name: 'Hold to fill' });
  const empty = c.getByRole('button', { name: 'Hold to empty' });
  await expect(fill).toBeVisible();
  await expect(empty).toBeVisible();
  const hold = async (button, activity) => {
    await button.hover();
    await page.mouse.down();
    await expect.poll(async () => (await pumpOf(page, 5)).activity).toBe(activity);
    await expect(c.getByText(/^\d+ s · [\d.]+ ml$/)).toBeVisible();
    await page.mouse.up();
    await expect.poll(async () => (await pumpOf(page, 5)).activity).toBe('idle');
  };
  await hold(empty, 'draining');
  await expect(c.getByText(/^Emptying · [\d.]+ ml · done$/)).toBeVisible();
  await expect(fill).toBeVisible();
  await expect(empty).toBeVisible();
  await hold(fill, 'priming');
  await expect(c.getByText(/^Filling · [\d.]+ ml · done$/)).toBeVisible();
  await expect(fill).toBeVisible();
  await expect(empty).toBeVisible();
});

test('a boost above the daily limit warns before it starts', async ({ page, cleanup }) => {
  const limit = (await pumpOf(page, 1)).daily.limit_ml;
  cleanup(() => page.request.post(`/api/v1/pumps/settings?pump=1&daily_limit_ml=${limit}`));
  const planned = (await (await page.request.get('/api/v1/schedule/status')).json()).pumps[0].planned_today_ml;
  expect(planned).toBeGreaterThan(0);
  const setLimit = ml => page.request.post(`/api/v1/pumps/settings?pump=1&daily_limit_ml=${+ml.toFixed(2)}`);
  await setLimit(planned + 5);
  await open(page, '#/pump/1');
  const c = card(page, 'Boost');
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('30');
  await c.getByRole('textbox', { name: 'Spread over days' }).fill('3');
  // 10 ml a day on top of the plan, there is room for 5 ml
  await expect(c.getByText(`The daily limit of ${+(planned + 5).toFixed(2)} ml has room for only about 15 ml of it: the scheduled doses go first, and the rest is not dosed.`)).toBeVisible();
  await c.getByRole('textbox', { name: 'Spread over days' }).fill('30');  // 1 ml a day fits
  await expect(c.getByText(/The daily limit of/)).toHaveCount(0);
  await setLimit(planned);
  await page.reload();
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('30');
  await expect(c.getByText(`The daily limit of ${+planned.toFixed(2)} ml has no room for a boost: the schedule uses it up.`)).toBeVisible();
});
