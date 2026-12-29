// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Accessibility (axe-core, WCAG 2.1 A/AA): contrast, names of buttons and fields, roles, in the
// light and the dark theme, on every page and in the dialogs. axe compares the colours of texts
// only, so the borders of the fields are checked here.
import AxeBuilder from '@axe-core/playwright';
import { expect, open, proMode, test, unlockForTab } from './fixtures.js';

// The border shows where an empty field or a switch that is off is: at least 3:1 to the field itself
// and to the card around it (WCAG 1.4.11). An amount has its border around the field and the unit.
const faintBorders = page => page.evaluate(() => {
  const channel = v => (v /= 255) <= .03928 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4;
  const light = c => {
    const [r, g, b] = c.match(/[\d.]+/g).map(v => channel(Number(v)));
    return .2126 * r + .7152 * g + .0722 * b + .05;
  };
  const ratio = (a, b) => Math.max(light(a), light(b)) / Math.min(light(a), light(b));
  const probe = document.body.appendChild(document.createElement('i'));
  probe.style.background = 'var(--card)';
  const card = getComputedStyle(probe).backgroundColor;
  probe.remove();
  let fields = 0;
  const faint = new Set();
  for (const el of document.querySelectorAll('input, select')) {
    const toggle = el.matches('.switch input');
    if (el.disabled || !el.checkVisibility() || (toggle ? el.checked : /radio|checkbox/.test(el.type))) continue;
    const box = el.closest('.amount') || el, s = getComputedStyle(box);
    const r = s.borderTopStyle === 'solid' ? Math.min(ratio(s.borderTopColor, s.backgroundColor), ratio(s.borderTopColor, card)) : 1;
    ++fields;
    if (r < 3) faint.add(`border of ${toggle ? 'a switch' : box === el ? el.localName : 'an amount'} only ${r.toFixed(2)}:1`);
  }
  return { fields, faint: [...faint] };
});

let fields = 0;  // looked at in the running test

async function check(page, what) {
  // a switched-off pump is shown greyed out on purpose (inactive, WCAG 1.4.3 exception)
  const r = await new AxeBuilder({ page }).withTags(['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa'])
    .exclude('.pump-card.dim').exclude('.card.off').analyze();
  const found = r.violations.map(v => `${what}: ${v.id} (${v.impact}) ${v.help}\n` +
    v.nodes.slice(0, 5).map(n => `    ${n.target.join(' ')}  ${n.failureSummary.split('\n').slice(1).join(' ').trim()}`).join('\n'));
  const b = await faintBorders(page);
  fields += b.fields;
  return [...found, ...b.faint.map(f => `${what}: ${f}`)];
}

for (const theme of ['light', 'dark']) {
  test(`@axe pages are accessible (${theme})`, async ({ page, cleanup }) => {
    await page.emulateMedia({ colorScheme: theme });
    await open(page);
    await proMode(page);
    const found = [];
    fields = 0;
    for (const hash of ['#/', '#/pump/1', '#/pump/2', '#/pump/3', '#/pump/4', '#/history', '#/settings', '#/maintenance', '#/engineering']) {
      await page.goto('/' + hash);
      await expect(page.locator('main h1').first()).toBeVisible();
      found.push(...await check(page, hash));
    }
    // the unlocked engineering area: the longest page with the most fields
    await unlockForTab(page, cleanup);
    await page.reload();  // the page is on #/engineering already
    await expect(page.getByRole('heading', { name: 'Backup', level: 2, exact: true })).toBeVisible();
    found.push(...await check(page, '#/engineering (unlocked)'));
    await page.goto('/#/pump/1');
    await page.getByRole('button', { name: 'Start calibration' }).click();
    await expect(page.getByRole('dialog').getByRole('button', { name: 'Start', exact: true })).toBeFocused();
    found.push(...await check(page, 'calibration dialog'));
    await page.keyboard.press('Escape');
    await page.locator('main').getByRole('button', { name: 'Pump tube replaced' }).click();
    await expect(page.getByRole('alertdialog')).toBeVisible();
    found.push(...await check(page, 'confirmation'));
    await page.keyboard.press('Escape');
    expect(found.join('\n')).toBe('');
    expect(fields).toBeGreaterThan(50);
  });
}

// The pages outside the app: sign-in, and the setup wizard of the factory mock (first step only,
// the setup test runs through it later)
for (const theme of ['light', 'dark']) {
  test(`@axe @factory sign-in and setup are accessible (${theme})`, async ({ page }) => {
    await page.emulateMedia({ colorScheme: theme });
    await page.request.post('/api/v1/auth/logout');
    await page.goto('/login');
    await expect(page.locator('#l_pw')).toBeVisible();
    const found = await check(page, '/login');
    await page.goto('http://127.0.0.1:8772/setup');
    await expect(page.locator('#langs button').first()).toBeVisible();
    found.push(...await check(page, '/setup'));
    expect(found.join('\n')).toBe('');
  });
}
