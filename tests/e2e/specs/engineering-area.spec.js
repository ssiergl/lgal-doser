// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// The unlocked engineering area: every form checks its values, saves them and fills itself again
// from the device
import { card, expect, fillLogin, get, open, test, unlockEngineering, unlockForTab } from '../../../components/lgal_core/tests/e2e/fixtures.js';

// What the device refuses on purpose: values that do not fit together, a driver that does not answer
test.use({ allowErrors: /status of 409 .*\/api\/v1\/(engineering|hw)\// });

const dosing = page => get(page, 'engineering/dosing');
const hw = page => get(page, 'hw/status');

// Saves a card and waits for its message
async function save(c, text = 'Saved.') {
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText(text);
}

test('dosing physics: values are checked, speeds must rise, saved values stay', async ({ page }) => {
  await unlockEngineering(page);
  const before = await dosing(page);
  const c = card(page, 'Dosing physics (all pumps)');
  const save_ = c.getByRole('button', { name: 'Save', exact: true });
  await expect(save_).toBeDisabled();

  const retract = c.getByRole('textbox', { name: /^Anti-drip retraction/ });
  await retract.fill('3');
  await save_.click();
  await expect(c.getByRole('status')).toHaveText(/^Please check: Anti-drip retraction \("default"\) \(0 … 2\)$/);
  await retract.fill('0.5');
  await expect(c.getByText('≈ 0.14 ml')).toBeVisible();  // 0.5 revolutions × 0.27 ml

  const fast = c.getByRole('textbox', { name: /^Speed fast/ });
  await fast.fill('150');  // slower than "normal" (200)
  await save_.click();
  await expect(c.getByRole('status')).toHaveText('The speeds must not decrease from slow to fast.');
  await fast.fill('320');
  await save(c);
  await expect(save_).toBeDisabled();  // the form holds the saved values again
  const after = await dosing(page);
  expect(after.retract_rev).toBe(0.5);
  expect(after.tier_rpm).toEqual([before.tier_rpm[0], before.tier_rpm[1], 320]);
  await page.reload();
  await expect(card(page, 'Dosing physics (all pumps)').getByRole('textbox', { name: /^Speed fast/ })).toHaveValue('320');
});

test('stepper driver: limits, hold not above run, a driver that does not answer', async ({ page }) => {
  await unlockEngineering(page);
  const before = (await hw(page)).pumps[1].config;
  const c = card(page, 'Stepper driver');
  await c.getByRole('radio', { name: '2 Calcium' }).click();
  await expect(c.getByText('driver OK')).toBeVisible();
  const run = c.getByRole('textbox', { name: /^Run current/ });
  const hold = c.getByRole('textbox', { name: /^Hold current/ });
  await run.fill('2000');
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Please check: Run current (50 … 1,500)');
  await run.fill('700');
  await hold.fill('800');
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Please check: Hold current (0 … 700)');
  await hold.fill('100');
  const full = c.getByRole('textbox', { name: 'Full steps per revolution' });
  await full.fill('1001');
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Please check: Full steps per revolution (1 … 1,000)');
  await full.fill(String(before.full_steps));
  await save(c);
  expect((await hw(page)).pumps[1].config).toMatchObject({ run_ma: 700, hold_ma: 100 });

  // pump 4: the driver does not answer; the value is kept, the device says so
  await c.getByRole('radio', { name: /^4 / }).click();
  await expect(c.getByText('driver not answering')).toBeVisible();
  await expect(c.getByText(/^No answer on the UART bus/)).toBeVisible();
});

test('speeds and microsteps must fit: refused either way, with the highest speed', async ({ page }) => {
  await unlockEngineering(page);
  const before = await dosing(page);
  const micro = (await hw(page)).pumps[1].config.microsteps;
  const c = card(page, 'Stepper driver');
  await c.getByRole('radio', { name: '2 Calcium' }).click();
  const steps = c.getByRole('combobox', { name: 'Microsteps' });
  await steps.selectOption('128');  // too many for the speeds in use
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText(
    'With these microsteps pump 2 reaches at most 234 rpm – lower the speeds or the microsteps');
  expect((await hw(page)).pumps[1].config.microsteps).toBe(micro);
  await steps.selectOption('64');
  await save(c);
  await expect(c.getByText('12,800 steps/rev · max. 100,000 steps/s')).toBeVisible();

  const phys = card(page, 'Dosing physics (all pumps)');
  const fast = phys.getByRole('textbox', { name: /^Speed fast/ });
  await fast.fill('469');
  await phys.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(phys.getByRole('status')).toHaveText(/^With these microsteps pump 2 reaches at most 468 rpm/);
  expect((await dosing(page)).tier_rpm).toEqual(before.tier_rpm);
  await fast.fill('468');
  await save(phys);
  expect((await dosing(page)).tier_rpm[2]).toBe(468);
});

test('channel population: at least one pump, asks before the restart', async ({ page }) => {
  await unlockEngineering(page);
  const c = card(page, 'Channel population');
  const apply = c.getByRole('button', { name: 'Save and restart' });
  await expect(apply).toBeDisabled();
  for (const sw of await c.getByRole('switch').all()) await sw.uncheck();
  await apply.click();
  await expect(c.getByRole('status')).toHaveText('At least one pump must be fitted');

  await c.getByRole('switch').first().check();
  await apply.click();
  const ask = page.getByRole('alertdialog');
  await expect(ask).toContainText('Save the channel population and restart the device?');
  await ask.getByRole('button', { name: 'Cancel' }).click();
  await expect(ask).toBeHidden();
  expect((await hw(page)).fitted_next).toEqual([1, 2, 3, 4, 5]);  // nothing saved
});

test.describe('with a restart', () => {
  // While the device restarts, requests fail and the live connection drops; then the session is gone
  test.use({ allowErrors: /ERR_|WebSocket|establish a connection|network connection was lost|Connection terminated unexpectedly|Could not connect|Load failed|NetworkError when attempting|access control checks|status of 401/ });

  test('channel population: saved, the device restarts, the pump is gone everywhere', async ({ page }) => {
    test.slow();
    await unlockEngineering(page);
    const c = card(page, 'Channel population');
    await c.getByRole('switch').nth(4).uncheck();
    await c.getByRole('button', { name: 'Save and restart' }).click();
    const ask = page.getByRole('alertdialog');
    await expect(ask).toContainText('Save the channel population and restart the device?');
    await ask.getByRole('button', { name: 'Save and restart' }).click();
    await expect(c.getByRole('status')).toHaveText(/^Waiting for the device/, { timeout: 15_000 });
    // the page comes back; the restart ended the session and locked the engineering area
    await expect(page).toHaveURL(/\/login\?next=/, { timeout: 30_000 });
    await fillLogin(page);
    await expect(page.getByText('The engineering area is locked.')).toBeVisible();

    await open(page, '#/');
    await expect(page.locator('a.pump-card')).toHaveCount(4);
    await page.goto('./#/pump/5');  // no heading on this page
    await expect(page.getByText('Pump 5 is not fitted.')).toBeVisible();
    await page.goto('./#/pump/9');
    await expect(page.getByText('There is no pump 9.')).toBeVisible();
  });
});

test('clock module without a time server: the aging offset is set by hand', async ({ page }) => {
  expect((await page.request.put('api/v1/system/time', { data: { ntp_server: '' } })).ok()).toBe(true);
  await unlockEngineering(page);
  const c = card(page, 'Clock module (DS3231)');
  await expect(c.getByText('No time server: the aging offset is set by hand here.')).toBeVisible();
  const aging = c.getByRole('textbox', { name: /^Aging offset/ });
  await expect(c.getByRole('button', { name: 'Save', exact: true })).toBeDisabled();
  await aging.fill('200');
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText(/^Please check: Aging offset \(−?-?128 … 127\)$/);
  await aging.fill('-12');
  await save(c);
  expect((await hw(page)).rtc.aging).toBe(-12);
  await expect(c.locator('dd').filter({ hasText: /^-12$/ })).toBeVisible();
});

test('how long the history is kept; EEPROM self test', async ({ page }) => {
  await unlockEngineering(page);
  const hist = card(page, 'History');
  await hist.getByRole('textbox', { name: /^Keep events for/ }).fill('60');
  await save(hist);
  expect((await get(page, 'history/settings')).keep_days).toBe(60);

  const tel = card(page, 'System telemetry');
  await expect(tel.getByText('Stack reserve per task')).toBeVisible();
  await tel.getByRole('button', { name: /^Show all \d+$/ }).click();
  await expect(tel.getByRole('button', { name: 'Show fewer' })).toBeVisible();
  await tel.getByRole('button', { name: 'Run test' }).click();
  await expect(tel.getByRole('status')).toHaveText('EEPROM self test passed.');
});

// The counters grow with the uptime, and these languages have the longest names and words: each value
// stays in its row, each row in its card, in the narrowest window with two columns and in a wide one
for (const lang of ['de', 'es', 'nl']) {
  test.describe(lang, () => {
    test.use({ state: { LANGUAGE: lang } });
    test(`no value runs out of its card (${lang})`, async ({ page }) => {
      await page.route('**/api/v1/hw/status', async route => {
        const answer = await route.fetch(), json = await answer.json();
        for (const bus of json.uart) bus.transfers = 377_500_000;  // about a year
        await route.fulfill({ response: answer, json });
      });
      await open(page);
      await unlockForTab(page);
      await open(page, '#/engineering');
      await expect(page.locator('.eng-grid dd', { hasText: '377' })).toHaveCount(2);
      for (const width of [1000, 1280]) {
        await page.setViewportSize({ width, height: 900 });
        expect(await page.locator('.eng-grid dl').evaluateAll(lists => lists.flatMap(l => [...l.querySelectorAll('dt, dd')])
          .filter(e => e.getBoundingClientRect().right > e.closest('dl > div, .card').getBoundingClientRect().right + 0.5)
          .map(e => e.textContent)), `${width} px`).toEqual([]);
      }
    });
  });
}

test('limits, container thresholds and history: checked and saved', async ({ page }) => {
  await unlockEngineering(page);
  const before = await dosing(page);
  const lim = card(page, 'Timeouts, minimum dose and grid');
  await lim.getByRole('textbox', { name: /^Smallest single dose/ }).fill('0');
  await lim.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(lim.getByRole('status')).toHaveText('Please check: Smallest single dose (0.01 … 10)');
  await lim.getByRole('textbox', { name: /^Smallest single dose/ }).fill(String(before.min_dose_ml));
  await lim.getByRole('textbox', { name: /^Filling and emptying: max\. duration/ }).fill('120');
  await lim.getByRole('textbox', { name: /^Max\. delay of a scheduled dose/ }).fill('90');
  await lim.getByRole('radio', { name: 'Rolling 24 h' }).click();
  await save(lim);
  expect(await dosing(page)).toMatchObject({ prime_max_s: 120, limit_mode: 'rolling_24h' });
  expect((await get(page, 'engineering/scheduler')).max_delay_min).toBe(90);

  const thr = card(page, 'Container thresholds');
  await thr.getByRole('textbox', { name: /^Warning when/ }).fill('5');
  await thr.getByRole('textbox', { name: /^Alarm "almost empty"/ }).fill('6');
  await thr.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(thr.getByRole('status')).toHaveText('The alarm threshold must not be above the warning threshold.');
  await thr.getByRole('textbox', { name: /^Alarm "almost empty"/ }).fill('2');
  await save(thr);
  expect(await dosing(page)).toMatchObject({ warn_days: 5, low_days: 2 });

  const hist = card(page, 'History');
  await hist.getByRole('textbox', { name: /^Keep events for/ }).fill('29');
  await hist.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(hist.getByRole('status')).toHaveText('Please check: Keep events for (30 … 90)');
});

test.describe('time grid and minimum dose', () => {
  test('one that a saved schedule does not fit is refused with the pump and the grid', async ({ page }) => {
    await unlockEngineering(page);
    const plan = await get(page, 'pumps/schedule?pump=5');
    expect((await page.request.put('api/v1/pumps/schedule?pump=5', {
      data: { ...plan, times: [{ time: '12:00', ml: 1 }, { time: '12:05', ml: 1 }] },
    })).ok()).toBe(true);
    const lim = card(page, 'Timeouts, minimum dose and grid');
    const grid = lim.getByRole('combobox');
    await grid.selectOption('15');
    await lim.getByRole('button', { name: 'Save', exact: true }).click();
    await expect(lim.getByRole('status')).toHaveText('Pump 5: Times must be on the 15-minute grid');
    expect((await get(page, 'engineering/scheduler')).grid_min).toBe(5);
    await grid.selectOption('1');
    await save(lim);
    expect((await get(page, 'engineering/scheduler')).grid_min).toBe(1);
  });

  test('a minimum dose above one of a saved schedule is refused with the pump', async ({ page }) => {
    await unlockEngineering(page);
    const plan = await get(page, 'pumps/schedule?pump=5');
    const before = await dosing(page);
    expect((await page.request.put('api/v1/pumps/schedule?pump=5', {
      data: { ...plan, times: [{ time: '12:00', ml: 0.2 }] },
    })).ok()).toBe(true);
    const lim = card(page, 'Timeouts, minimum dose and grid');
    const least = lim.getByRole('textbox', { name: /^Smallest single dose/ });
    await least.fill('0.3');
    await lim.getByRole('button', { name: 'Save', exact: true }).click();
    await expect(lim.getByRole('status')).toHaveText('Pump 5: Amount below the minimum dose');
    expect((await dosing(page)).min_dose_ml).toBe(before.min_dose_ml);
    await least.fill('0.2');
    await save(lim);
    expect((await dosing(page)).min_dose_ml).toBe(0.2);
  });
});

test('saving one card keeps what is typed in another', async ({ page }) => {
  await unlockEngineering(page);
  const before = await dosing(page);
  const thr = card(page, 'Container thresholds');
  const warn = thr.getByRole('textbox', { name: /^Warning when/ });
  const typed = String(before.warn_days + 3);
  await warn.fill(typed);
  const lim = card(page, 'Timeouts, minimum dose and grid');
  await lim.getByRole('textbox', { name: /^Filling and emptying: max\. duration/ }).fill(String(before.prime_max_s + 10));
  await save(lim);
  // the shared values came again: the typed threshold is still there and still to be saved
  await expect(warn).toHaveValue(typed);
  await expect(thr.getByRole('button', { name: 'Save', exact: true })).toBeEnabled();
  await save(thr);
  expect(await dosing(page)).toMatchObject({ prime_max_s: before.prime_max_s + 10, warn_days: before.warn_days + 3 });
  await expect(thr.getByRole('button', { name: 'Save', exact: true })).toBeDisabled();
});

test('tubes: set and reset a counter, lifetime', async ({ page }) => {
  await unlockEngineering(page);
  const c = card(page, 'Pump tubes');
  const row = c.getByRole('row').filter({ hasText: 'KH' });
  const set = row.getByRole('button', { name: 'Set', exact: true });
  await expect(set).toBeDisabled();
  await row.getByRole('textbox', { name: 'Set counter' }).fill('100001');
  await set.click();
  await expect(c.getByRole('status')).toHaveText('Please check: Set counter (0 … 100,000)');
  await row.getByRole('textbox', { name: 'Set counter' }).fill('100');
  await set.click();
  await expect(c.getByRole('status')).toHaveText('Pump 1: counter set to 100 h.');
  await expect(row.getByRole('cell', { name: '100 h' })).toBeVisible();
  await row.getByRole('button', { name: 'Reset', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Pump 1: counter set to 0 h.');
  await expect(row.getByRole('cell', { name: '0 h' })).toBeVisible();

  const lt = c.getByRole('textbox', { name: /^Pump tube lifetime/ });
  await lt.fill('5');
  await c.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(c.getByRole('status')).toHaveText('Please check: Pump tube lifetime (maintenance warning) (10 … 65,535)');
  await lt.fill('1500');
  await save(c);
  expect((await dosing(page)).tube_life_h).toBe(1500);
});

test('raw stepper test, driver diagnosis, clock module', async ({ page }) => {
  await unlockEngineering(page);
  // the ramp is the driver configuration's, as in the card
  expect((await page.request.post('api/v1/hw/pump/run?pump=1&steps=100&sps=100&accel=500')).status()).toBe(400);
  const raw = card(page, 'Raw stepper test');
  await expect(raw.getByText('= 1 rev ≈ 0.27 ml (nominal) · 2 s')).toBeVisible();  // 3200 steps at 1600/s
  await raw.getByRole('textbox', { name: /^Frequency/ }).fill('0');
  await raw.getByRole('button', { name: 'Start' }).click();
  await expect(raw.getByRole('status')).toHaveText(/^Please check: Frequency \(1 … 32,000\)$/);
  await raw.getByRole('textbox', { name: /^Steps/ }).fill('960001');  // one step more than 300 revolutions
  await raw.getByRole('button', { name: 'Start' }).click();
  await expect(raw.getByRole('status')).toHaveText('Please check: Steps (1 … 960,000)');
  await raw.getByRole('textbox', { name: /^Steps/ }).fill('320000');
  await raw.getByRole('textbox', { name: /^Frequency/ }).fill('1600');
  await raw.getByRole('button', { name: 'Start' }).click();
  await expect(raw.getByText(/^running · /)).toBeVisible();
  await expect(raw.getByRole('button', { name: 'Start' })).toBeDisabled();
  await raw.getByRole('button', { name: 'Stop', exact: true }).click();
  await expect(raw.getByText(/^idle · last move /)).toBeVisible();

  // pump 4 does not answer: refused unless forced
  await raw.getByRole('radio', { name: /^4 / }).click();
  await raw.getByRole('textbox', { name: /^Steps/ }).fill('100');
  await raw.getByRole('button', { name: 'Start' }).click();
  await expect(raw.getByRole('status')).toHaveText('Driver not reachable');

  const diag = card(page, 'Driver diagnosis');
  await diag.getByRole('radio', { name: /^4 / }).click();
  await diag.getByRole('button', { name: 'Read registers' }).click();
  await expect(diag.getByText('no answer').first()).toBeVisible();
  await diag.getByRole('radio', { name: '1 KH' }).click();
  await diag.getByRole('button', { name: 'Read registers' }).click();
  await expect(diag.getByText('0x80000000').first()).toBeVisible();

  // with a time server the aging offset is trimmed automatically, there is no field
  const rtc = card(page, 'Clock module (DS3231)');
  await expect(rtc.getByText(/^Trimmed automatically/)).toBeVisible();
  await expect(rtc.getByRole('textbox')).toHaveCount(0);
});

test('danger zone asks first; lock now', async ({ page }) => {
  await unlockEngineering(page);
  const dz = card(page, 'Danger zone');
  await dz.getByRole('button', { name: 'Delete history' }).click();
  await expect(dz.getByText('Really?')).toBeVisible();
  await dz.getByRole('button', { name: 'Cancel' }).click();
  await expect(dz.getByText('Really?')).toBeHidden();
  await dz.getByRole('button', { name: 'Reset network settings' }).click();
  await dz.getByRole('button', { name: 'Yes, do it' }).click();
  await expect(dz.getByRole('status')).toHaveText('Network settings reset – the device applies them in a moment.');

  await page.getByRole('button', { name: 'Lock now' }).click();
  await expect(page.getByText('The engineering area is locked.')).toBeVisible();
  expect((await page.request.get('api/v1/engineering/dosing')).status()).toBe(403);
});
