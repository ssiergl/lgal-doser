// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { expect, open, proMode, test } from './fixtures.js';

const card = page => page.locator('section.card').filter({ has: page.getByRole('heading', { name: 'Boost', level: 2 }) });

const boostOf = async (page, n) => (await (await page.request.get('/api/v1/schedule/status')).json()).pumps[n - 1].boost;

// "YYYY-MM-DD" n days from today, local time as the mock counts days
function dayAhead(n) {
  const d = new Date();
  d.setDate(d.getDate() + n);
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

// Ends a running boost through the card (it always asks first)
async function endBoost(page) {
  const c = card(page);
  const end = c.getByRole('button', { name: 'End boost' });
  await expect(c.getByRole('button', { name: /^(End|Start) boost$/ })).toBeVisible();
  if (!(await end.count())) return;
  await end.click();
  const ask = page.getByRole('alertdialog');
  await expect(ask).toContainText('The remaining');
  await ask.getByRole('button', { name: 'End boost' }).click();
  await expect(c.getByRole('status')).toHaveText('Boost ended');
  await expect(c.getByRole('button', { name: 'Start boost' })).toBeVisible();
}

test('boost over days: preview, start, overview, end', async ({ page, cleanup }) => {
  await open(page, '#/pump/1');
  const c = card(page);
  const start = c.getByRole('button', { name: 'Start boost' });
  await expect(start).toBeDisabled();
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('6');
  await c.getByRole('textbox', { name: 'Spread over days' }).fill('3');
  // the device counts the doses of the 3 days: 12 a day
  await expect(c.getByText(/^36 doses until .+ · ≈ 0\.17 ml extra per dose$/)).toBeVisible();
  cleanup(() => page.request.post('/api/v1/pumps/boost?pump=1&action=stop'));  // safety net when the test stops before the end
  await start.click();
  await expect(c.getByRole('status')).toHaveText('Boost started');
  await expect(c.getByText('6 of 6 ml still to dose')).toBeVisible();
  await expect(c.getByRole('button', { name: 'End boost' })).toBeVisible();

  await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
  await expect(page.locator('a.pump-card').first().getByLabel('Boost running')).toBeVisible();
  await page.locator('a.pump-card').first().click();
  await endBoost(page);
  expect(await boostOf(page, 1)).toBeNull();
  await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
  await expect(page.locator('a.pump-card').first().locator('.chip')).not.toHaveCount(0);
  await expect(page.locator('a.pump-card').first().getByLabel('Boost running')).toHaveCount(0);
});

test('boost over doses (pro view)', async ({ page, cleanup }) => {
  await open(page, '#/pump/2');
  await proMode(page);
  const c = card(page);
  await c.getByRole('radio', { name: 'Doses' }).click();
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('3');
  const doses = c.getByRole('textbox', { name: /Spread over/ });
  await doses.fill('6');
  await expect(c.getByText(/0\.5 ml extra per dose/)).toBeVisible();
  cleanup(() => page.request.post('/api/v1/pumps/boost?pump=2&action=stop'));  // safety net when the test stops before the end
  await c.getByRole('button', { name: 'Start boost' }).click();
  await expect(c.getByRole('status')).toHaveText('Boost started');
  await expect(c.getByText(/6 doses left/)).toBeVisible();
  expect((await boostOf(page, 2)).doses).toBe(6);
  await endBoost(page);
  expect(await boostOf(page, 2)).toBeNull();
});

// Pump 3 every 7 days, the next dose in 3 days: the card spreads over doses, as days would
// land on the one dose day; over days (pro) it names the doses the days hold
test('boost for a plan that does not run every day', async ({ page, cleanup }) => {
  const before = await (await page.request.get('/api/v1/pumps/schedule?pump=3')).json();
  const restore = cleanup(() => page.request.put('/api/v1/pumps/schedule?pump=3', { data: before }));
  expect((await page.request.put('/api/v1/pumps/schedule?pump=3', {
    data: { kind: 'times', times: [{ time: '10:00', ml: 5 }], days: { mode: 'interval', every: 7, anchor: dayAhead(3) } },
  })).ok()).toBe(true);
  await open(page, '#/pump/3');
  const c = card(page);
  // simple view: doses, no choice; the window ends with the second dose in 10 days
  await expect(c.getByRole('radio')).toHaveCount(0);
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('3');
  await c.getByRole('textbox', { name: 'Spread over doses' }).fill('2');
  await expect(c.getByText(/^≈ 1\.5 ml extra per dose · until \d+\.\d+\. 10:00$/)).toBeVisible();

  await proMode(page);
  await expect(c.getByRole('radio', { name: 'Doses' })).toHaveAttribute('aria-checked', 'true');
  await c.getByRole('radio', { name: 'Days' }).click();
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('3');
  const days = c.getByRole('textbox', { name: 'Spread over days' });
  await days.fill('1');
  await expect(c.getByText('No scheduled doses in this period')).toBeVisible();
  await expect(c.getByRole('button', { name: 'Start boost' })).toBeDisabled();
  await days.fill('4');
  await expect(c.getByText(/^Only one dose until .+ – it gets all 3 ml extra\.$/)).toBeVisible();
  await expect(c.getByRole('button', { name: 'Start boost' })).toBeEnabled();
  // the daily limit of 20 ml: the whole boost lands on the one dose day, 5 + 18 ml
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('18');
  await expect(c.getByText('The daily limit of 20 ml has room for only about 15 ml of it: the scheduled doses go first, and the rest is not dosed.')).toBeVisible();
  await restore();
});

// The scheduled doses go first: a running boost says that the daily limit cuts it; then its last dose
test('a running boost that the daily limit cuts', async ({ page }) => {
  let limited = false, left = 9;
  await page.route('**/api/v1/schedule/status', async route => {
    const j = await (await route.fetch()).json();
    j.pumps[1].boost = { active: true, total_ml: 6, remaining_ml: 4.5, days: 3, doses: 0, start: '2026-11-07', doses_left: left,
      per_dose_ml: 0.5, today_ml: 1, limited, start_utc: 1794000000, start_local: '2026-11-07 07:20', end_utc: 1794259200, end_local: '2026-11-10 07:20' };
    await route.fulfill({ json: j });
  });
  await open(page, '#/pump/2');
  const hint = card(page).getByText('The daily limit has no room for all of it: the scheduled doses go first.');
  await expect(card(page).getByText('4.5 of 6 ml still to dose')).toBeVisible();
  await expect(hint).toHaveCount(0);
  await expect(card(page).getByText(/^Until .+ · 9 doses left at 0\.5 ml$/)).toBeVisible();
  limited = true; left = 1;
  await page.reload();
  await expect(hint).toBeVisible();
  await expect(card(page).getByText(/^Until .+ · 1 dose left with 0\.5 ml$/)).toBeVisible();
});

test('boost needs a valid amount', async ({ page }) => {
  await open(page, '#/pump/1');
  const c = card(page);
  await c.getByRole('textbox', { name: 'Extra amount ml' }).fill('6');
  await c.getByRole('textbox', { name: 'Spread over days' }).fill('0');
  await expect(c.getByRole('button', { name: 'Start boost' })).toBeDisabled();
});
