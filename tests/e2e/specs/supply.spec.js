// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Board v1.1 measures the 24 V supply: when it is missing (USB power only) or too low, every start of a
// pump is refused, as on the device
import { card, expect, get, open, test } from '../../../components/lgal_core/tests/e2e/fixtures.js';

const cases = [
  { name: 'no 24 V supply', volts: '8', banner: /^No 24 V supply – pumps, LAN and clock module are off/, err: 'No 24 V supply',
    code: 'supply_missing', res: 'no 24 V supply' },
  { name: '24 V supply too low', volts: '18', banner: /^The 24 V supply is too low \(18 V\)/, err: '24 V supply too low',
    code: 'supply_low', res: '24 V supply too low' },
];

for (const c of cases) {
  test.describe(c.name, () => {
    test.use({ state: { BOARD_REV: '1.1', SUPPLY: c.volts }, allowErrors: /status of 409 .*\/api\/v1\/pumps\// });

    test(`${c.name}: banner, starts are refused`, async ({ page }) => {
      await open(page, '#/pump/1');
      await expect(page.locator('.banner').filter({ hasText: c.banner })).toBeVisible();

      const dose = card(page, 'Dose now');
      await dose.getByRole('button', { name: 'Dose', exact: true }).click();
      await expect(dose.locator('.msg.err')).toHaveText(c.err);

      const cal = card(page, 'Calibration');
      await cal.getByRole('button', { name: 'Start calibration' }).click();
      await page.getByRole('dialog').getByRole('button', { name: 'Start', exact: true }).click();
      await expect(cal.locator('.msg.err')).toHaveText(c.err);

      expect((await get(page, 'pumps')).pumps.every(p => p.activity === 'idle')).toBe(true);
      await page.getByRole('banner').getByRole('link', { name: 'Overview' }).click();
      await expect(page.locator('.banner').filter({ hasText: c.banner })).toBeVisible();
    });

    test(`${c.name}: the last run names it when it ended a dose`, async ({ page }) => {
      await page.route('**/api/v1/pumps', async route => {
        const j = await (await route.fetch()).json();
        j.pumps[0].last = { result: c.code, activity: 'dosing', target_ml: 2, done_ml: 0.8, at: 1794000000 };
        await route.fulfill({ json: j });
      });
      await open(page, '#/pump/1');
      await expect(page.locator('section.usage').getByText(`Dose · 0.8 ml · ${c.res}`)).toBeVisible();
    });
  });
}
