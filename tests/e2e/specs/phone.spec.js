// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The pages of the doser at phone size (projects "phone" and "iphone"), in every language, because
// German, French or Polish texts are much longer than English ones
import { overflow } from '../../../components/lgal_core/tests/e2e/checks.js';
import { expect, open, proMode, test, unlockForTab } from '../../../components/lgal_core/tests/e2e/fixtures.js';

for (const lang of ['en', 'de', 'fr', 'es', 'it', 'nl', 'pl', 'tr', 'zh']) {
  test.describe(lang, () => {
    test.use({ state: { LANGUAGE: lang } });

    test(`@phone layout fits (${lang})`, async ({ page }) => {
      await open(page);
      await expect(page.locator('html')).toHaveAttribute('lang', lang);
      await proMode(page);
      const found = [];
      for (const hash of ['#/', '#/pump/1', '#/pump/3', '#/history', '#/settings', '#/engineering']) {
        if (hash === '#/engineering') await unlockForTab(page);  // locked, it has none of its cards
        await open(page, hash);
        if (hash === '#/engineering') await expect(page.locator('main .eng-grid').first()).toBeVisible();
        found.push(...(await overflow(page)).map(o => `${hash}: ${o}`));
      }
      expect(found.join('\n')).toBe('');
      await expect(page.locator('nav.bottom')).toBeVisible();
    });
  });
}

test('@phone bottom navigation', async ({ page }) => {
  await open(page);
  await page.locator('nav.bottom').getByRole('link', { name: 'History' }).click();
  await expect(page.getByRole('heading', { name: 'History', level: 1 })).toBeVisible();
});
