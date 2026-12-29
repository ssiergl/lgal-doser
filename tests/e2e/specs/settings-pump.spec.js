// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { expect, open, proMode, test } from './fixtures.js';

const card = (page, title) => page.locator('section.card').filter({ has: page.getByRole('heading', { name: title, level: 2 }) });
const pumpOf = async (page, n) => (await (await page.request.get('/api/v1/pumps')).json()).pumps[n - 1];

// Pump settings as the device has them, to put them back after a test
async function keep(page, n) {
  const p = await pumpOf(page, n);
  return () => page.request.post('/api/v1/pumps/settings?' + new URLSearchParams({
    pump: n, name: p.name, mode: p.mode, remind_months: p.calibration.remind_months, tier: p.speed.tier,
    daily_limit_ml: p.daily.limit_ml, retract_rev: p.retract.setting === 'own' ? p.retract.rev : p.retract.setting,
    direction: p.direction, warn_days: p.container.own_warn_days || 0, low_days: p.container.own_low_days || 0,
  }));
}

async function saveSettings(page) {
  const c = card(page, 'Settings');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.getByRole('status')).toHaveText('Settings saved');
}

test('container: refill, change, 2 decimals, empty, no tracking', async ({ page, cleanup }) => {
  await open(page, '#/pump/2');
  const c = page.locator('section.card.hero');
  const before = await pumpOf(page, 2);
  const restore = cleanup(() => page.request.post(`/api/v1/pumps/container?pump=2&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`));
  await expect(c.getByText('186 ml', { exact: true })).toBeVisible();
  await c.getByRole('button', { name: 'Refilled' }).click();
  await expect(c.getByRole('status')).toHaveText('Container set to full');
  await expect(c.getByText('2,000 ml', { exact: true })).toBeVisible();

  await c.getByRole('button', { name: 'Change' }).click();
  // the form shows the amounts with 2 decimals, not rounded to whole ml
  await expect(c.getByRole('textbox', { name: 'Container size' })).toHaveValue('2000');
  await expect(c.getByRole('textbox', { name: 'Content now' })).toHaveValue('2000');
  await c.getByRole('textbox', { name: 'Container size' }).fill('1000');
  await c.getByRole('textbox', { name: 'Content now' }).fill('1200');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.locator('.msg.err')).toBeVisible();  // more than fits
  await c.getByRole('textbox', { name: 'Content now' }).fill('750');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.getByRole('status')).toHaveText('Container saved');
  await expect(c.getByText('of 1,000 ml')).toBeVisible();
  expect((await pumpOf(page, 2)).container).toMatchObject({ tracked: true, capacity_ml: 1000, remaining_ml: 750 });

  // half a ml left: shown as 0.5 ml (not rounded up to 1 ml); less than a day with some left is
  // "< 1 day" (the device sends 0.0 days), "0 days" is for an empty container only
  await c.getByRole('button', { name: 'Change' }).click();
  await c.getByRole('textbox', { name: 'Content now' }).fill('0.5');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.getByText('0.5 ml', { exact: true })).toBeVisible();
  await expect(c.getByText('< 1 day', { exact: true })).toBeVisible();
  await c.getByRole('button', { name: 'Change' }).click();
  await expect(c.getByRole('textbox', { name: 'Content now' })).toHaveValue('0.5');
  await c.getByRole('textbox', { name: 'Content now' }).fill('0');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.getByText('0 ml', { exact: true })).toBeVisible();
  await expect(c.getByText('0 days', { exact: true })).toBeVisible();  // empty: the range is 0 days
  await expect(page.getByText('Container empty', { exact: true })).toBeVisible();  // not "almost empty"
  await expect(page.getByText('Container almost empty')).toHaveCount(0);

  // size 0: no tracking, no "Refilled"
  await c.getByRole('button', { name: 'Change' }).click();
  await c.getByRole('textbox', { name: 'Container size' }).fill('0');
  await c.getByRole('textbox', { name: 'Content now' }).fill('');
  await c.getByRole('button', { name: 'Save' }).click();
  await expect(c.getByText('No container tracking')).toBeVisible();
  await expect(c.getByRole('button', { name: 'Refilled' })).toHaveCount(0);
  await restore();
});

// Less than a day left with the alarm threshold off (the answer says low_days 0, as with "Alarm
// below" at 0 in the engineering area): the warning says it in words
test('container: less than a day left without an alarm threshold', async ({ page, cleanup }) => {
  const before = await pumpOf(page, 2);
  const restore = cleanup(() => page.request.post(
    `/api/v1/pumps/container?pump=2&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`));
  await page.request.post('/api/v1/pumps/container?pump=2&remaining_ml=10');  // 30 ml a day
  await page.route('**/api/v1/pumps', async route => {
    const res = await route.fetch();
    const j = await res.json();
    j.pumps.find(p => p.pump === 2).container.low_days = 0;
    await route.fulfill({ response: res, json: j });
  });
  await open(page, '#/pump/2');
  await expect(page.locator('section.card.hero').getByText('< 1 day', { exact: true })).toBeVisible();
  await expect(page.locator('section.card.notice.warn')).toContainText('Lasts less than 1 more day');
  await expect(page.getByText('Container almost empty')).toHaveCount(0);
  await restore();
});

// Dose 1 ml through the API and wait until the pump is idle again
async function doseApi(page, n, ml) {
  expect((await page.request.post(`/api/v1/pumps/dose?pump=${n}&ml=${ml}`)).ok()).toBe(true);
  await expect.poll(async () => (await pumpOf(page, n)).activity, { timeout: 15_000 }).toBe('idle');
}

// Pump 5: no lock rule with another pump, so these doses hold up no other test
test('empty container: amount since empty, make up after refilling', async ({ page, cleanup }) => {
  const before = await pumpOf(page, 5);
  const restore = cleanup(async () => {
    await page.request.post('/api/v1/pumps/boost?pump=5&action=stop');
    await page.request.post(`/api/v1/pumps/container?pump=5&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`);
  });
  await page.request.post('/api/v1/pumps/container?pump=5&remaining_ml=0.1');
  await doseApi(page, 5, 0.6);
  expect((await pumpOf(page, 5)).container).toMatchObject({ remaining_ml: 0, since_empty_ml: 0.5, since_empty_doses: 1 });
  // overview: "Empty" with the amount since then below the stats, the range is 0 days
  await open(page, '#/');
  const pc = page.locator('a.pump-card[href="#/pump/5"]');
  await expect(pc.getByText('Empty · 0.5 ml dosed since', { exact: true })).toBeVisible();
  await expect(pc.getByText('0 days', { exact: true })).toBeVisible();
  // the history marks the dose
  const ev = (await (await page.request.get('/api/v1/history?pump=5&kind=dose&limit=1')).json()).events[0];
  expect(ev).toMatchObject({ code: 'success', from_empty: true });

  await open(page, '#/pump/5');
  const c = page.locator('section.card.hero');
  await expect(c.getByText('Empty · 0.5 ml dosed since (1 dose)', { exact: true })).toBeVisible();
  await c.getByRole('button', { name: 'Refilled' }).click();
  const ask = page.getByRole('alertdialog', { name: 'Make up the missing amount?' });
  await expect(ask).toContainText('the pump has dosed 0.5 ml (1 dose)');
  await expect(ask.getByRole('listitem')).toHaveText('As a boost: 0.5 ml within the next 24 hours, on top of the scheduled doses.');
  // "Adjust…" fills the boost card instead
  await ask.getByRole('button', { name: 'Adjust…' }).click();
  const bc = page.locator('section.card.boost');
  await expect(bc.getByRole('textbox', { name: 'Extra amount' })).toHaveValue('0.5');
  await expect(bc.getByRole('textbox', { name: 'Spread over' })).toHaveValue('1');
  await expect(bc.getByRole('textbox', { name: 'Extra amount' })).toBeFocused();
  await expect(c.getByText(/ml dosed since/)).toHaveCount(0);  // refilled: the count starts again

  // once more, made up at once
  await page.request.post('/api/v1/pumps/container?pump=5&remaining_ml=0');
  await doseApi(page, 5, 0.3);
  await page.reload();
  await c.getByRole('button', { name: 'Refilled' }).click();
  await ask.getByRole('button', { name: 'Make up', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Container set to full · the missing amount is made up as a boost');
  await expect.poll(async () => (await (await page.request.get('/api/v1/schedule/status')).json()).pumps[4].boost?.total_ml).toBe(0.3);
  await restore();
});

// The page may load new data right after "Adjust…" (a status push, a slow answer). The question
// gives the focus back to "Refilled" before the boost card takes it, never after. Without
// animation frames the effects that wait for a paint run at Preact's 35 ms fallback, after the
// reload: the order is then the one a slow device shows.
test('empty container: "Adjust…" keeps the focus when the page reloads at once', async ({ page, cleanup }) => {
  const before = await pumpOf(page, 5);
  const restore = cleanup(() => page.request.post(
    `/api/v1/pumps/container?pump=5&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`));
  await page.request.post('/api/v1/pumps/container?pump=5&remaining_ml=0.1');
  await doseApi(page, 5, 0.6);
  await open(page, '#/pump/5');
  await page.locator('section.card.hero').getByRole('button', { name: 'Refilled' }).click();
  await expect(page.getByRole('alertdialog', { name: 'Make up the missing amount?' })).toBeVisible();
  await page.evaluate(async () => {
    const data = await import('/ui/lib/data.js');
    window.requestAnimationFrame = () => 0;
    [...document.querySelectorAll('[role=alertdialog] button')].find(b => b.textContent.startsWith('Adjust')).click();
    setTimeout(() => setTimeout(data.reloadPumps, 0), 0);  // after the boost card took the amount
    await new Promise(r => setTimeout(r, 500));
  });
  const amount = page.locator('section.card.boost').getByRole('textbox', { name: 'Extra amount' });
  await expect(amount).toHaveValue('0.5');
  await expect(amount).toBeFocused();
  await restore();
});

// The device counts the doses since empty up to 255: the answer is changed on the way, as 255
// doses take too long
test('empty container: from 255 doses since empty the page shows 255+', async ({ page, cleanup }) => {
  const before = await pumpOf(page, 5);
  const restore = cleanup(() => page.request.post(
    `/api/v1/pumps/container?pump=5&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`));
  await page.request.post('/api/v1/pumps/container?pump=5&remaining_ml=0.1');
  await doseApi(page, 5, 0.6);
  let doses = 254;
  await page.route('**/api/v1/pumps', async route => {
    const res = await route.fetch();
    const j = await res.json();
    j.pumps.find(p => p.pump === 5).container.since_empty_doses = doses;
    await route.fulfill({ response: res, json: j });
  });
  await open(page, '#/pump/5');
  const c = page.locator('section.card.hero');
  await expect(c.getByText('Empty · 0.5 ml dosed since (254 doses)', { exact: true })).toBeVisible();
  doses = 255;
  await page.reload();
  await expect(c.getByText('Empty · 0.5 ml dosed since (255+ doses)', { exact: true })).toBeVisible();
  await restore();
});

// Pump 3 doses on four weekdays (0.75 ml in 2 doses): the missing amount is made up over doses, each
// gets at most a normal dose (0.375 ml) on top, as days would land on the few dose days
test('empty container: a plan that does not run every day makes up over doses', async ({ page, cleanup }) => {
  const before = await pumpOf(page, 3);
  const plan = await (await page.request.get('/api/v1/pumps/schedule?pump=3')).json();
  const boost = async () => (await (await page.request.get('/api/v1/schedule/status')).json()).pumps[2].boost;
  const restore = cleanup(async () => {
    await page.request.post('/api/v1/pumps/boost?pump=3&action=stop');
    await page.request.put('/api/v1/pumps/schedule?pump=3', { data: plan });
    await page.request.post(`/api/v1/pumps/container?pump=3&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`);
  });
  expect((await page.request.put('/api/v1/pumps/schedule?pump=3', {
    data: { ...plan, times: [{ time: '10:00', ml: 0.5 }, { time: '22:00', ml: 0.25 }] },
  })).ok()).toBe(true);
  await page.request.post('/api/v1/pumps/container?pump=3&remaining_ml=0.1');
  await doseApi(page, 3, 0.5);
  await open(page, '#/pump/3');
  const c = page.locator('section.card.hero');
  await c.getByRole('button', { name: 'Refilled' }).click();
  const ask = page.getByRole('alertdialog', { name: 'Make up the missing amount?' });
  await expect(ask.getByRole('listitem')).toHaveText('As a boost: 0.4 ml over the next 2 scheduled doses, ≈ 0.2 ml on top of each.');
  await ask.getByRole('button', { name: 'Make up', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Container set to full · the missing amount is made up as a boost');
  await expect.poll(boost).toMatchObject({ total_ml: 0.4, days: 0, doses: 2 });

  // less than a normal dose: on top of the next one; "Adjust…" fills the card in doses
  await page.request.post('/api/v1/pumps/boost?pump=3&action=stop');
  await page.request.post('/api/v1/pumps/container?pump=3&remaining_ml=0');
  await doseApi(page, 3, 0.3);
  await page.reload();
  await c.getByRole('button', { name: 'Refilled' }).click();
  await expect(ask.getByRole('listitem')).toHaveText('As a boost: 0.3 ml on top of the next scheduled dose.');
  await ask.getByRole('button', { name: 'Adjust…' }).click();
  const bc = page.locator('section.card.boost');
  await expect(bc.getByRole('textbox', { name: 'Extra amount' })).toHaveValue('0.3');
  await expect(bc.getByRole('textbox', { name: 'Spread over doses' })).toHaveValue('1');
  expect(await boost()).toBeNull();
  await restore();
});

test.describe('paused', () => {
  test.use({ allowErrors: /status of 409 .*\/api\/v1\/pumps\/dose/ });  // the refused dose
  test('empty container: the pump can pause', async ({ page, cleanup }) => {
    const before = await pumpOf(page, 5);
    const restore = cleanup(async () => {
      await page.request.post('/api/v1/pumps/settings?pump=5&on_empty=continue');
      await page.request.post(`/api/v1/pumps/container?pump=5&capacity_ml=${before.container.capacity_ml}&remaining_ml=${before.container.remaining_ml}`);
    });
    await open(page, '#/pump/5');
    const s = card(page, 'Settings');
    await expect(s.getByText('The content is only calculated', { exact: false })).toBeVisible();
    await s.getByRole('radio', { name: 'Pause' }).click();
    await expect(s.getByText('No dose runs until the container is refilled', { exact: false })).toBeVisible();
    await saveSettings(page);
    expect((await pumpOf(page, 5)).container.on_empty).toBe('pause');
    await page.request.post('/api/v1/pumps/container?pump=5&remaining_ml=0');
    await page.reload();
    await expect(page.getByText('Paused', { exact: true }).first()).toBeVisible();
    await expect(page.getByText('Container empty – the pump pauses until it is refilled')).toBeVisible();
    const d = card(page, 'Dose now');
    await d.getByRole('button', { name: 'Dose', exact: true }).click();
    await expect(d.locator('.msg.err')).toHaveText('The container is empty and the pump pauses then – refill it first');
    await restore();
  });
});

test('name and operation: off greys the pump out', async ({ page, cleanup }) => {
  await open(page, '#/pump/1');
  const restore = cleanup(await keep(page, 1));
  const s = card(page, 'Settings');
  await s.getByRole('textbox', { name: 'Name' }).fill('Alkalinity');
  await s.getByRole('radio', { name: 'Off' }).first().click();
  await expect(s.getByText('The pump does not run.')).toBeVisible();
  await saveSettings(page);
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('Alkalinity');
  await expect(card(page, 'Dose now').getByRole('button', { name: 'Dose', exact: true })).toBeDisabled();
  await expect(card(page, 'Calibration').getByRole('button', { name: 'Start calibration' })).toBeDisabled();
  expect((await pumpOf(page, 1)).mode).toBe('disabled');

  await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
  const first = page.locator('a.pump-card').first();
  await expect(first).toHaveClass(/dim/);
  await expect(first.getByRole('heading', { level: 2 })).toHaveText('Alkalinity');
  await expect(first.locator('.chip').last()).toHaveText('Off');
  await restore();
  expect((await pumpOf(page, 1)).mode).toBe('auto');
});

test('off stops the dose that runs at that moment', async ({ page, cleanup }) => {
  const restore = cleanup(await keep(page, 1));
  await open(page, '#/pump/1');
  const d = card(page, 'Dose now');
  await d.getByRole('textbox', { name: 'Amount' }).fill('50');
  await d.getByRole('button', { name: 'Dose', exact: true }).click();
  await expect.poll(async () => (await pumpOf(page, 1)).activity).toBe('dosing');
  await card(page, 'Settings').getByRole('radio', { name: 'Off' }).first().click();
  await saveSettings(page);
  const p = await pumpOf(page, 1);
  expect(p.activity).toBe('idle');
  expect(p.last.result).toBe('aborted');
  expect(p.last.done_ml).toBeLessThan(50);
  await restore();
});

// Another browser or Home Assistant changes the pump while its page is open
test('changes made elsewhere stay, and the open form takes them over', async ({ page, cleanup }) => {
  await open(page, '#/pump/2');
  const settings = cleanup(await keep(page, 2));
  const { remaining_ml } = (await pumpOf(page, 2)).container;
  const content = cleanup(() => page.request.post('/api/v1/pumps/container?pump=2&remaining_ml=' + remaining_ml));
  const elsewhere = async q => expect((await page.request.post('/api/v1/pumps/settings?pump=2&' + q)).ok()).toBe(true);
  const sent = [];
  page.on('request', r => { if (r.url().includes('/pumps/settings?')) sent.push([...new URL(r.url()).searchParams.keys()]); });
  await proMode(page);
  const s = card(page, 'Settings');
  const limit = s.getByRole('textbox', { name: /^Daily limit/ });

  // saved before the page has loaded the change: only the name goes out
  await s.getByRole('textbox', { name: 'Name' }).fill('Calcium 2');
  await elsewhere('mode=manual_only&daily_limit_ml=55');
  await saveSettings(page);
  expect(await pumpOf(page, 2)).toMatchObject({ name: 'Calcium 2', mode: 'manual_only', daily: { limit_ml: 55 } });
  await expect(s.getByRole('radio', { name: 'Manual only' })).toHaveAttribute('aria-checked', 'true');
  await expect(limit).toHaveValue('55');

  // the page loads the pumps again while a value is typed in, but not saved yet: it stays
  await limit.fill('66');
  await elsewhere('mode=auto&direction=ccw');
  await page.locator('section.card.hero').getByRole('button', { name: 'Refilled' }).click();
  await expect(s.getByRole('radio', { name: 'Automatic' })).toHaveAttribute('aria-checked', 'true');
  await expect(s.getByRole('radio', { name: 'Counter-clockwise (CCW)' })).toHaveAttribute('aria-checked', 'true');
  await expect(limit).toHaveValue('66');
  await saveSettings(page);
  expect(await pumpOf(page, 2)).toMatchObject({ mode: 'auto', direction: 'ccw', daily: { limit_ml: 66 } });
  expect(sent).toEqual([['pump', 'name'], ['pump', 'daily_limit_ml']]);
  await settings();
  await content();
});

test('name: an emptied field takes the name away', async ({ page, cleanup }) => {
  await open(page, '#/pump/1');
  const restore = cleanup(await keep(page, 1));
  await card(page, 'Settings').getByRole('textbox', { name: 'Name' }).fill('');
  await saveSettings(page);
  expect((await pumpOf(page, 1)).name).toBe('');
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('Pump 1');
  await restore();
});

// The device takes 23 bytes, and an umlaut has two
test('name: too long with umlauts', async ({ page, cleanup }) => {
  await open(page, '#/pump/1');
  const restore = cleanup(await keep(page, 1));
  const before = (await pumpOf(page, 1)).name;
  const s = card(page, 'Settings'), name = s.getByRole('textbox', { name: 'Name' });
  await expect(name).not.toHaveClass(/bad/);
  await name.fill('Zusätze für Großpolyper');  // 23 characters, 26 bytes
  await expect(name).toHaveClass(/bad/);
  await s.getByRole('button', { name: 'Save' }).click();
  await expect(s.locator('.msg.err')).toHaveText('Name: at most 23 bytes (umlauts count twice)');
  expect((await pumpOf(page, 1)).name).toBe(before);
  await name.fill('Zusätze: Großpolypen');  // 20 characters, 22 bytes
  await expect(name).not.toHaveClass(/bad/);
  await saveSettings(page);
  expect((await pumpOf(page, 1)).name).toBe('Zusätze: Großpolypen');
  await restore();
});

test('manual only: the schedule and boosts pause, manual doses still run', async ({ page, cleanup }) => {
  await open(page, '#/pump/1');
  const restore = cleanup(await keep(page, 1));
  const s = card(page, 'Settings');
  await s.getByRole('radio', { name: 'Manual only' }).click();
  await expect(s.getByText('Only manual doses, the schedule is paused.')).toBeVisible();
  await saveSettings(page);
  expect((await pumpOf(page, 1)).mode).toBe('manual_only');
  await expect(page.getByText('The pump is set to “manual only” – the schedule is paused.')).toBeVisible();
  await expect(card(page, 'Boost').getByText('The pump is set to “manual only” – no boost possible.')).toBeVisible();

  const dose = card(page, 'Dose now');
  await expect(dose.getByRole('button', { name: 'Dose', exact: true })).toBeEnabled();
  await dose.getByRole('textbox').first().fill('0.5');
  await dose.getByRole('button', { name: 'Dose', exact: true }).click();
  await expect(dose.getByRole('status')).toHaveText('0.5 ml started');

  await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
  const first = page.locator('a.pump-card').first();
  await expect(first).not.toHaveClass(/dim/);
  await expect(first.locator('.chip.warn').last()).toHaveText('Manual only');
  await restore();
  expect((await pumpOf(page, 1)).mode).toBe('auto');
});

test('fine-tuning (pro view) and the hint in the simple view', async ({ page, cleanup }) => {
  await open(page, '#/pump/3');
  const restore = cleanup(await keep(page, 3));
  await proMode(page);
  const s = card(page, 'Settings');
  await s.getByRole('radio', { name: /^Fast/ }).click();
  await s.getByRole('radio', { name: 'Own value' }).click();
  await s.getByRole('textbox', { name: 'Anti-drip retraction' }).fill('3');  // more than 2 revolutions
  await s.getByRole('button', { name: 'Save' }).click();
  await expect(s.locator('.msg.err')).toBeVisible();
  await s.getByRole('textbox', { name: 'Anti-drip retraction' }).fill('0.125');
  await s.getByRole('textbox', { name: /^Daily limit/ }).fill('15');
  await s.getByRole('textbox', { name: 'Warning days' }).fill('10');
  await s.getByRole('textbox', { name: 'Alarm days' }).fill('5');
  await s.getByRole('radio', { name: 'Counter-clockwise (CCW)' }).click();
  await saveSettings(page);
  const p = await pumpOf(page, 3);
  expect(p.speed.tier).toBe(2);
  expect(p.retract).toMatchObject({ setting: 'own', rev: 0.125 });
  expect(p.daily.limit_ml).toBe(15);
  expect(p.container).toMatchObject({ own_warn_days: 10, own_low_days: 5 });
  expect(p.direction).toBe('ccw');

  // the simple view hides the fine-tuning but says what is active
  await page.locator('header .seg button').first().click();
  await expect(s.getByRole('group', { name: 'Fine-tuning' })).toHaveCount(0);
  const hint = s.locator('.prohint');
  await expect(hint).toContainText('Speed: Fast');
  await expect(hint).toContainText('Anti-drip retraction: 0.125 revolutions');
  await expect(hint).toContainText('Daily limit: 15 ml');
  await expect(hint).toContainText('Container lasts fewer than: 10 / 5 days');
  await expect(hint).toContainText('Direction of rotation: Counter-clockwise (CCW)');
  await restore();
});

// "Dose now" takes the speed of the pump as it is now, unless another one is picked for the dose
test('dose now follows the speed of the pump (pro view)', async ({ page, cleanup }) => {
  await open(page, '#/pump/3');
  const restore = cleanup(await keep(page, 3));
  await proMode(page);
  const tiers = [];
  await page.route('**/api/v1/pumps/dose?*', route => {
    tiers.push(new URL(route.request().url()).searchParams.get('tier'));
    return route.fulfill({ json: { status: 'started' } });
  });
  const dose = card(page, 'Dose now'), s = card(page, 'Settings');
  const start = async n => { await dose.getByRole('button', { name: 'Dose', exact: true }).click(); await expect.poll(() => tiers.length).toBe(n); };
  await dose.getByText('Speed', { exact: true }).click();  // only the title: picks nothing
  await expect(dose.getByRole('radio', { name: 'Normal' })).toHaveAttribute('aria-checked', 'true');
  await s.getByRole('radio', { name: /^Fast/ }).click();
  await saveSettings(page);
  await expect(dose.getByRole('radio', { name: 'Fast' })).toHaveAttribute('aria-checked', 'true');
  await start(1);
  await dose.getByRole('radio', { name: 'Slow' }).click();
  await start(2);
  await page.request.post('/api/v1/pumps/settings?pump=3&tier=1');  // elsewhere: the pick stays
  await start(3);  // after a dose the page loads the pumps again
  await expect(s.getByRole('radio', { name: /^Normal/ })).toHaveAttribute('aria-checked', 'true');
  await expect(dose.getByRole('radio', { name: 'Slow' })).toHaveAttribute('aria-checked', 'true');
  expect(tiers).toEqual([null, '0', '0']);
  await restore();
});

// A pump with a schedule but without a daily limit: pro suggests one, twice the plan of a day
test('no daily limit: the schedule card suggests one (pro view)', async ({ page, cleanup }) => {
  const restore = cleanup(await keep(page, 1));
  await page.request.post('/api/v1/pumps/settings?pump=1&daily_limit_ml=0');
  const planned = (await (await page.request.get('/api/v1/schedule/status')).json()).pumps[0].plan.day_ml;
  await open(page, '#/pump/1');
  const plan = card(page, 'Schedule'), s = card(page, 'Settings');
  const hint = plan.getByText('No daily limit set.'), limit = s.getByRole('textbox', { name: /^Daily limit/ });
  await expect(plan.getByText(/^Planned today/)).toBeVisible();
  await expect(hint).toHaveCount(0);  // the simple view has no field for it
  await proMode(page);
  await expect(hint).toBeVisible();

  await plan.getByRole('button', { name: 'Suggest a limit' }).click();
  await expect(limit).toHaveValue(String(2 * planned));
  await expect(limit).toBeFocused();
  await expect(limit).toBeInViewport();
  const why = s.getByText(`Suggestion: twice the ${planned} ml planned for a day.`);
  await expect(why).toBeVisible();
  expect((await pumpOf(page, 1)).daily.limit_ml).toBe(0);  // only filled in
  await limit.fill('100');
  await expect(why).toHaveCount(0);
  await saveSettings(page);
  expect((await pumpOf(page, 1)).daily.limit_ml).toBe(100);
  await expect(hint).toHaveCount(0);

  // nothing to suggest without a schedule
  expect((await pumpOf(page, 4)).daily.limit_ml).toBe(0);
  await page.goto('/#/pump/4');
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('Pump 4');
  await expect(plan.getByText(/^Planned today/)).toBeVisible();
  await expect(hint).toHaveCount(0);
  await restore();
});

test('fine-tuning in German: the fields take and show a decimal comma', async ({ page, cleanup }) => {
  const restore = cleanup(await keep(page, 3));
  const english = cleanup(() => page.request.post('/api/v1/system/language?lang=en'));
  await page.request.post('/api/v1/system/language?lang=de');
  await open(page, '#/pump/3');
  await proMode(page);
  const s = page.locator('section.card').filter({ has: page.getByRole('heading', { name: 'Einstellungen', exact: true, level: 2 }) });
  await s.getByRole('radio', { name: 'Eigener Wert' }).click();
  await s.getByRole('textbox', { name: 'Anti-Tropf-Rückzug' }).fill('0,125');
  await s.getByRole('textbox', { name: /^Tageslimit/ }).fill('12,5');
  await s.getByRole('button', { name: 'Speichern' }).click();
  await expect(s.getByRole('status')).toHaveText('Einstellungen gespeichert');
  const p = await pumpOf(page, 3);
  expect(p.retract).toMatchObject({ setting: 'own', rev: 0.125 });
  expect(p.daily.limit_ml).toBe(12.5);

  // filled again from the device after loading the page: with the comma of the language, like
  // the other fields
  await page.reload();
  await expect(page.locator('header .live.on')).toHaveCount(1);
  await expect(s.getByRole('textbox', { name: 'Anti-Tropf-Rückzug' })).toHaveValue('0,125');
  await expect(s.getByRole('textbox', { name: /^Tageslimit/ })).toHaveValue('12,5');
  await restore();
  await english();
});
