// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Content Security Policy (tools/csp.py of the core): a script that did not come with the firmware
// does not run, however it got into the page. That the own ones run shows in every other test.
import { expect, test } from './fixtures.js';

test.use({ allowErrors: /Content.Security.Policy|status of 404 .*nothing\.svg/ });

for (const path of ['/', '/login', '/setup', '/recovery']) {
  test(`foreign scripts do not run: ${path}`, async ({ page }) => {
    if (path === '/login') await page.request.post('/api/v1/auth/logout');  // else it leads on to the overview
    await page.goto(path);
    await expect(page.locator('body')).toBeVisible();
    const seen = await page.evaluate(async () => {
      const blocked = [];
      document.addEventListener('securitypolicyviolation', e => blocked.push(e.effectiveDirective));
      const box = document.body.appendChild(document.createElement('div'));
      box.innerHTML = '<img src="ui/nothing.svg" onerror="window.foreign = 1">';
      await new Promise(r => { box.firstChild.addEventListener('error', r); });
      const s = document.createElement('script');
      s.textContent = 'window.foreign = 2';
      box.append(s);
      await new Promise(r => { setTimeout(r, 200); });
      return { ran: window.foreign ?? null, blocked: blocked.length };
    });
    expect(seen).toEqual({ ran: null, blocked: 2 });
    expect(new URL(page.url()).pathname).toBe(path);
  });
}
