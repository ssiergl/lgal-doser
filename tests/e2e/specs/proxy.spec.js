// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The pages behind a proxy path, as Home Assistant shows them (/api/lg_aquatic_life/ui/<id>/). The
// mock on 8775 answers only under /proxy/d1/ (MOCK_PREFIX) and signs in per browser like the
// firmware (MOCK_STRICT_AUTH), so a page that names an address from the root fails here.
import { adminPassword, expect, test } from './fixtures.js';

const ORIGIN = 'http://127.0.0.1:8775';
const BASE = '/proxy/d1/';

test.use({ signedIn: false, baseURL: ORIGIN });

const signIn = async page => {
  await page.locator('#l_pw').fill(adminPassword);
  await page.locator('#f_login button').click();
};

test('sign-in, live status and every page stay under the proxy path', async ({ page }) => {
  const outside = [];
  page.on('request', r => {
    const u = new URL(r.url());
    if (u.origin === ORIGIN && !u.pathname.startsWith(BASE)) outside.push(u.pathname);
  });
  // a page of the web UI without a session: to the sign-in and back to the same page
  await page.goto(BASE + '#/pump/3');
  await expect(page).toHaveURL(new RegExp(`^${ORIGIN}${BASE}login\\?next=`));
  await signIn(page);
  await expect(page).toHaveURL(`${ORIGIN}${BASE}#/pump/3`);
  await expect(page.locator('header .live')).toHaveClass(/on/);  // the WebSocket under the proxy path
  for (const route of ['#/history', '#/settings', '#/maintenance', '#/']) {
    await page.goto(BASE + route);
    await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
  }
  expect(outside).toEqual([]);
});

test('the way back after the sign-in stays on this device', async ({ page }) => {
  await page.goto(BASE + 'login');
  await signIn(page);
  await expect(page).toHaveURL(`${ORIGIN}${BASE}`);
  // signed in, the sign-in goes straight on: foreign hosts and paths above the device lead to its start page
  for (const next of ['https://evil.example/', '/\\evil.example/', '../../', 'javascript:alert(1)']) {
    await page.goto(BASE + 'login?next=' + encodeURIComponent(next));
    await expect(page).toHaveURL(`${ORIGIN}${BASE}`);
  }
  await page.goto(BASE + 'login?next=' + encodeURIComponent('#/history'));
  await expect(page).toHaveURL(`${ORIGIN}${BASE}#/history`);
});
