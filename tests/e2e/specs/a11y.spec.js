// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The pages and dialogs of the doser are accessible, in the light and the dark theme (checks.js of the core)
import { accessibility } from '../../../components/lgal_core/tests/e2e/checks.js';
import { card, expect, open, proMode, test, unlockForTab } from '../../../components/lgal_core/tests/e2e/fixtures.js';

// a switched-off pump is shown greyed out on purpose (inactive, WCAG 1.4.3 exception)
const off = ['.pump-card.dim', '.card.off'];

for (const theme of ['light', 'dark']) {
  test(`@axe pages are accessible (${theme})`, async ({ page }) => {
    await page.emulateMedia({ colorScheme: theme });
    await open(page);
    await proMode(page);
    const found = [];
    const check = async what => found.push(...await accessibility(page, what, off));
    for (const hash of ['#/', '#/pump/1', '#/pump/2', '#/pump/3', '#/pump/4', '#/history', '#/settings']) {
      await open(page, hash);
      await check(hash);
    }
    // the unlocked engineering area: the longest page with the most fields
    await unlockForTab(page);
    await open(page, '#/engineering');
    await expect(card(page, 'Backup')).toBeVisible();
    await check('#/engineering (unlocked)');
    await open(page, '#/pump/1');
    await page.getByRole('button', { name: 'Start calibration' }).click();
    await expect(page.getByRole('dialog').getByRole('button', { name: 'Start', exact: true })).toBeFocused();
    await check('calibration dialog');
    await page.keyboard.press('Escape');
    await page.locator('main').getByRole('button', { name: 'Pump tube replaced' }).click();
    await expect(page.getByRole('alertdialog')).toBeVisible();
    await check('confirmation');
    expect(found.join('\n')).toBe('');
  });
}
