// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { expect, open, test } from '../../../components/lgal_core/tests/e2e/fixtures.js';

// The dialog covers the whole window, sits in the middle and nothing lies on top of it
async function expectModal(page, dialog) {
  const vp = page.viewportSize();
  const overlay = page.locator('.overlay');
  await expect(overlay).toBeVisible();
  const o = await overlay.boundingBox();
  expect([o.x, o.y, o.width, o.height]).toEqual([0, 0, vp.width, vp.height]);
  const d = await dialog.boundingBox();
  expect(Math.abs(d.x + d.width / 2 - vp.width / 2)).toBeLessThan(2);
  expect(d.y).toBeGreaterThanOrEqual(0);
  expect(d.y + d.height).toBeLessThanOrEqual(vp.height + 1);
  const onTop = await dialog.evaluate(el => {
    const r = el.getBoundingClientRect();
    return el.contains(document.elementFromPoint(r.x + r.width / 2, r.y + 8));
  });
  expect(onTop).toBe(true);
}

test('calibration dialog is modal and can be cancelled', async ({ page }) => {
  await open(page, '#/pump/1');
  await page.getByRole('button', { name: 'Start calibration' }).click();
  const dlg = page.getByRole('dialog', { name: 'Calibrate pump 1' });
  await expect(dlg).toBeVisible();
  const start = dlg.getByRole('button', { name: 'Start', exact: true });
  await expect(start).toBeFocused();  // focus moves into the dialog once it is ready
  await expectModal(page, dlg);
  await dlg.getByRole('button', { name: 'Cancel' }).click();
  await expect(dlg).toBeHidden();

  // by keyboard (Safari does not focus a clicked button): focus goes back to the opener
  const trigger = page.getByRole('button', { name: 'Start calibration' });
  await trigger.focus();
  await page.keyboard.press('Enter');
  await expect(start).toBeFocused();
  await dlg.getByRole('button', { name: 'Cancel' }).press('Enter');
  await expect(dlg).toBeHidden();
  await expect(trigger).toBeFocused();
  await page.keyboard.press('Enter');
  await expect(start).toBeFocused();
  await page.keyboard.press('Escape');
  await expect(dlg).toBeHidden();
});
