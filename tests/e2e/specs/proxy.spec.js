// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The pages of the doser behind a proxy path, as Home Assistant shows them
// (/api/lg_aquatic_life/ui/<id>/). The mock answers only under /proxy/d1/ (MOCK_PREFIX), so a page that
// names an address from the root fails here.
import { expect, fillLogin, test } from '../../../components/lgal_core/tests/e2e/fixtures.js';

test.use({ signedIn: false, state: { PREFIX: '/proxy/d1/' } });

test('every page of the doser stays under the proxy path', async ({ page, device }) => {
  const outside = [];
  page.on('request', r => {
    if (r.url().startsWith(new URL('/', device).href) && !r.url().startsWith(device)) outside.push(r.url());
  });
  // a page of the web UI without a session: to the sign-in and back to the same page
  await page.goto('./#/pump/3');
  await expect(page).toHaveURL(url => url.href.startsWith(device + 'login?next='));
  await fillLogin(page);
  await expect(page).toHaveURL(device + '#/pump/3');
  await expect(page.locator('header .live')).toHaveClass(/on/);  // the WebSocket under the proxy path
  for (const hash of ['#/history', '#/settings', '#/']) {
    await page.goto('./' + hash);
    await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
  }
  expect(outside).toEqual([]);
});
