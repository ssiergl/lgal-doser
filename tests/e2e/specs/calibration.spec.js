// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { expect, open, proMode, test } from './fixtures.js';

// refused on purpose: the implausible measurement with 400, applying while the pump runs with 409
test.use({ allowErrors: /status of (400|409) .*\/api\/v1\/pumps\/calibrate/ });

const card = page => page.locator('section.card').filter({ has: page.getByRole('heading', { name: 'Calibration', level: 2 }) });

// Start with a small target amount (pro view), the mock delivers it in a few seconds
async function run(page, target) {
  const c = card(page);
  await c.getByRole('textbox', { name: 'Target amount ml' }).fill(target);
  await c.getByRole('button', { name: 'Start calibration' }).click();
  const dlg = page.getByRole('dialog', { name: 'Calibrate pump 5' });
  await expect(dlg).toContainText(`about ${Number(target)} ml`);
  await dlg.getByRole('button', { name: 'Start', exact: true }).click();
  await expect(dlg).toBeHidden();
  await expect(c.getByText(/Calibration running/)).toBeVisible();
  await expect(c.getByText(`The pump should have delivered ${Number(target)} ml.`)).toBeVisible({ timeout: 15_000 });
  return c;
}

test('calibration: measure, apply, out of range, discard', async ({ page, request, cleanup }) => {
  // an open run would hide "Start calibration" from the tests after this one
  cleanup(async () => {
    await page.request.post('/api/v1/pumps/stop?pump=5');
    await page.request.post('/api/v1/pumps/calibrate?pump=5&action=cancel');
  });
  await open(page, '#/pump/5');
  await proMode(page);
  const before = await card(page).getByText(/^Calibrated: /).textContent();

  // 1.10 ml measured for 1.00 ml: the pump delivers 10 % more per revolution than assumed
  let c = await run(page, '1.00');
  await c.getByRole('textbox', { name: 'Measured amount' }).fill('1.1');
  await c.getByRole('button', { name: 'Apply' }).click();
  await expect(c.getByRole('status')).toHaveText('New calibration saved');
  // the line follows once the pump data is loaded again, a moment after the message
  await expect(c.getByText(/^Calibrated: /)).not.toHaveText(before);
  const after = await c.getByText(/^Calibrated: /).textContent();
  const mlrev = s => parseFloat(s.match(/([\d.]+) ml per revolution/)[1]);
  expect(mlrev(after) / mlrev(before)).toBeCloseTo(1.1, 2);

  // while a dose runs the value has to wait: the amount stays in the field. The progress of the dose
  // moves this card down and up again, and a click during the move is lost: wait for it both times
  c = await run(page, '1.00');
  const progress = page.getByText(/^[\d.]+ of 3 ml$/);
  await c.getByRole('textbox', { name: 'Measured amount' }).fill('1');
  expect((await request.post('/api/v1/pumps/dose?pump=5&ml=3')).ok()).toBeTruthy();
  await expect(progress).toBeVisible();
  await c.getByRole('button', { name: 'Apply' }).click();
  await expect(c.locator('.msg.err')).toHaveText('Pump is busy');
  await expect(c.getByRole('textbox', { name: 'Measured amount' })).toHaveValue('1');
  await request.post('/api/v1/pumps/stop?pump=5');
  await expect(progress).toHaveCount(0);

  // an implausible measurement (more than four times the nominal flow) is refused, the run can
  // then be discarded
  await c.getByRole('textbox', { name: 'Measured amount' }).fill('9');
  await c.getByRole('button', { name: 'Apply' }).click();
  await expect(c.locator('.msg.err')).toHaveText(/^Measured amount is implausible/);
  await c.getByRole('button', { name: 'Discard' }).click();
  await expect(c.getByRole('button', { name: 'Start calibration' })).toBeVisible();
  await expect(c.getByText(/^Calibrated: /)).toHaveText(after);
});

test('calibration: a pump that is off cannot be calibrated', async ({ page }) => {
  await open(page, '#/pump/4');
  await expect(card(page).getByRole('button', { name: 'Start calibration' })).toBeDisabled();
});
