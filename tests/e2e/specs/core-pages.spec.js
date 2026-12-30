// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// What the doser adds to the pages of the core (their own tests are in components/lgal_core/tests/e2e)
import { card, expect, open, proMode, test } from '../../../components/lgal_core/tests/e2e/fixtures.js';

test('status LED: a warning says where to look for the pump', async ({ page }) => {
  await open(page, '#/settings');
  await expect(card(page, 'Status LED').locator('.led-now'))
    .toHaveText(/^Now: Yellow blinking – warning\s*The overview shows which pump it is about\.$/);
});

test('MQTT: the topics of the pumps, control via MQTT adds their commands and warns', async ({ page }) => {
  await open(page, '#/settings');
  await proMode(page);
  const c = card(page, 'MQTT / Home Assistant');
  await expect(c.getByRole('textbox', { name: 'Base topic' })).toHaveAttribute('placeholder', 'lg-aquatic-life/doser/lgal-doser-e4f5');
  await c.getByText('Topics', { exact: true }).click();
  const topics = c.locator('.mq-topics li');
  const names = list => list.map(n => 'lg-aquatic-life/doser/lgal-doser-e4f5/' + n);
  const state = ['status', 'state', 'update', 'pump/1…5/state', 'event'];
  await expect(topics).toHaveText(names(state));
  await c.getByRole('switch', { name: /^Allow control via MQTT/ }).check();
  await expect(topics).toHaveText(names([...state, 'update/set', 'pump/1…5/dose/set', 'pump/1…5/amount/set',
    'pump/1…5/schedule/set', 'pump/1…5/stop/set']));
  await expect(c.getByText(/^Home Assistant – and anyone with access to the broker – can then start and stop doses/)).toHaveClass(/warn/);
});

test('the time format of the settings holds for the pump pages', async ({ page }) => {
  await open(page, '#/settings');
  await page.getByRole('button', { name: '12 hours (AM/PM)' }).click();
  await open(page, '#/pump/1');
  await expect(page.getByText(/\d{1,2}:\d\d (AM|PM)/).first()).toBeVisible();
});

test('no update while a pump runs', async ({ page }) => {
  expect((await page.request.post('api/v1/pumps/dose?pump=3&ml=20')).ok()).toBe(true);
  await open(page, '#/maintenance');
  const wait = card(page, 'Updates').getByText('A pump is running – the update is possible once it has finished.');
  const install = card(page, 'Updates').getByRole('button', { name: 'Install 0.6.0' });
  await expect(wait).toBeVisible();
  await expect(install).toBeDisabled();
  await page.request.post('api/v1/pumps/stop?pump=3');
  await expect(install).toBeEnabled();
  await expect(wait).toHaveCount(0);
});
