// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Detail view of one pump: container, schedule, boost, manual dose,
// priming, calibration, consumption and settings (fine-tuning only in the pro view).
import { useEffect, useRef, useState } from 'preact/hooks';
import { api, liveCall, liveOpen, qs } from 'lgal/lib/api.js';
import { html } from 'lgal/lib/html.js';
import { add, decimalSep, getLang, num, t } from 'lgal/lib/i18n.js';
import { usePrefs } from 'lgal/lib/prefs.js';
import { hub } from 'lgal/lib/hub.js';
import { useStore } from 'lgal/lib/store.js';
import { Amount, Ic, Seg, ask, parseNum, useDraft, useMsg } from 'lgal/lib/ui.js';
import { reloadPumps, reloadSched } from '../lib/data.js';
import { HoldButton } from '../lib/hold.js';
import { Container, PumpStats, PumpTabs, alerts, counted, dosesText, fittedOf, pumpColor, pumpName, resultOf, sinceEmpty,
  status, whenLocal } from '../lib/pumps.js';
import { ScheduleCard } from './schedule.js';

add({
  en: {
    'pump.none': 'There is no pump {n}.', 'pump.unfitted': 'Pump {n} is not fitted.',
    'ct.title': 'Container', 'ct.err': 'Alarm', 'ct.errs': 'Alarms', 'ct.warn': 'Warning', 'ct.warns': 'Warnings', 'ct.of': 'of {cap} ml', 'ct.refill': 'Refilled',
    'ct.edit': 'Change', 'ct.cap': 'Container size', 'ct.rem': 'Content now', 'ct.save': 'Save',
    'ct.off': 'No container tracking', 'ct.off.hint': 'Enter a container size to see the fill level and the range.',
    'ct.ok': 'Container saved', 'ct.refilled': 'Container set to full',
    'ct.cancel': 'Cancel',
    'ct.sl.continue': 'Empty · {ml} ml dosed since ({doses})', 'ct.sl.pause': 'Empty · {ml} ml skipped since ({doses})',
    'cu.title': 'Make up the missing amount?',
    'cu.text.continue': 'Since the container was empty, the pump has dosed {ml} ml ({doses}). If it really was empty, this amount is missing in the aquarium.',
    'cu.text.pause': 'While the container was empty, the pump skipped {doses} with {ml} ml. This amount is missing in the aquarium.',
    'cu.plan': 'As a boost: {total} ml over {d} days, ≈ {ml} ml per day on top of the scheduled doses.',
    'cu.plan1': 'As a boost: {total} ml within the next 24 hours, on top of the scheduled doses.',
    'cu.doses': 'As a boost: {total} ml over the next {n} scheduled doses, ≈ {ml} ml on top of each.',
    'cu.dose1': 'As a boost: {total} ml on top of the next scheduled dose.',
    'cu.boost': 'The running boost is replaced, its remaining {ml} ml are included.',
    'cu.ok': 'Make up', 'cu.adjust': 'Adjust…', 'cu.no': 'Do not make up', 'cu.started': 'Container set to full · the missing amount is made up as a boost',
    'cu.noplan': 'Since it was empty: {ml} ml ({doses}). Without a running schedule there is no boost – dose by hand if needed.',
    'dose.title': 'Dose now', 'dose.btn': 'Dose', 'dose.stop': 'Stop', 'dose.ok': '{ml} ml started',
    'dose.queued': 'Lock time running – the dose starts afterwards', 'dose.lock': 'Lock time to another pump until {at}',
    'dose.lock2': 'Lock time – another pump is still running', 'dose.amount': 'Amount',
    'dose.ask.title': 'Lock time running', 'dose.ask.until': 'The lock time to {p} runs until {at}.',
    'dose.ask.running': '{p} is still dosing; the lock time starts when it ends.',
    'dose.ask.wait': 'Dose at {at}', 'dose.ask.after': 'Dose afterwards', 'dose.ask.over': 'Dose anyway',
    'dose.run': '{done} of {target} ml', 'tier.title': 'Speed',
    'tier.0': 'Slow', 'tier.1': 'Normal', 'tier.2': 'Fast',
    'prime.btn': 'Hold to fill', 'prime.held': 'Filling … release to stop', 'prime.run': '{s} s · {ml} ml',
    'prime.rest': 'No live connection – stops 0.5 s after releasing.',
    'drain.btn': 'Hold to empty', 'drain.held': 'Emptying … release to stop',
    'cal.title': 'Calibration', 'cal.ok': 'Calibrated: {v} ml per revolution', 'cal.none': 'Not calibrated yet – amounts use the nominal value.',
    'cal.when': 'on {d}', 'cal.s0': 'Fill the tube up to its end.', 'cal.s1': 'Put the tube end into a measuring cup.', 'cal.s2': 'Start: the pump delivers about {ml} ml.',
    'cal.dlg.title': 'Calibrate pump {n}', 'cal.dlg.q1': '1 · Is the tube filled?',
    'cal.dlg.fill': 'The tube must be filled with liquid up to its end, air falsifies the measurement. If not: hold the button until liquid comes out (into a glass or back into the container).',
    'cal.dlg.q2': '2 · Tube end into the measuring cup', 'cal.dlg.cup': 'Empty the measuring cup and hold the tube end into it. The pump then delivers about {ml} ml.',
    'cal.dlg.ok': 'Start', 'cal.target': 'Target amount',
    'cal.start': 'Start calibration', 'cal.running': 'Calibration running … {done} ml',
    'cal.measured': 'Measured amount', 'cal.ask': 'The pump should have delivered {ml} ml. How much is in the cup?',
    'cal.apply': 'Apply', 'cal.discard': 'Discard', 'cal.done': 'New calibration saved',
    'use.title': 'Consumption', 'use.limit': 'Daily limit',
    'use.last': 'Last run', 'use.total': 'Total dosed', 'use.tube': 'Pump tube', 'use.tube.v': '{h} of {lim} h',
    'use.tube.reset': 'Pump tube replaced', 'use.tube.ask': 'Reset the pump tube counter of pump {n}? A new pump tube conveys a little differently: fill the tube and calibrate the pump again afterwards.',
    'use.tube.ok': 'Pump tube counter reset – please fill and calibrate again',
    'use.none': '–', 'use.off': 'off',
    'res.success': 'done', 'res.aborted': 'stopped', 'res.heartbeat_lost': 'stopped (connection)',
    'res.max_duration': 'stopped (max. time)', 'res.fault': 'driver fault', 'res.locked': 'locked (update)',
    'res.motor_open': 'motor not connected', 'res.supply_missing': 'no 24 V supply', 'res.supply_low': '24 V supply too low',
    'res.interrupted': 'interrupted (device off), counted in full',
    'act.dosing': 'Dose', 'act.priming': 'Filling', 'act.calibrating': 'Calibration', 'act.draining': 'Emptying',
    'pset.title': 'Settings', 'pset.name': 'Name', 'pset.name.ph': 'e.g. KH or Calcium', 'pset.mode': 'Operation',
    'pset.name.long': 'Name: at most 23 bytes (umlauts count twice)',
    'pset.recal': 'Calibration reminder', 'pset.recal.off': 'Off', 'pset.recal.m': '{m} mon.',
    'pset.recal.hint': 'Warns when the last calibration is older. The pump tube wears and the amount per turn drifts.',
    'mode.auto': 'Automatic', 'mode.manual_only': 'Manual only', 'mode.disabled': 'Off',
    'mode.hint.auto': 'Schedule and manual doses.', 'mode.hint.manual_only': 'Only manual doses, the schedule is paused.',
    'mode.hint.disabled': 'The pump does not run.',
    'pset.pro': 'Fine-tuning', 'pset.tier': 'Speed', 'pset.retract': 'Anti-drip retraction', 'pset.retract.def': 'Standard ({r} rev.)', 'pset.retract.off': 'Off',
    'pset.retract.hint': 'Pulls the liquid back a little after each dose so the tube end does not drip.',
    'pset.retract.own': 'Own value', 'pset.rev': 'revolutions', 'pset.limit': 'Daily limit', 'pset.limit.hint': '0 = no limit',
    'pset.limit.sug': 'Suggestion: twice the {ml} ml planned for a day. Change it if you like, then save.',
    'pset.dir': 'Direction of rotation', 'pset.dir.cw': 'Clockwise (CW)', 'pset.dir.ccw': 'Counter-clockwise (CCW)', 'pset.dir.hint': 'Changes only while the pump stands still. Check the flow direction afterwards by filling the tube briefly.', 'pset.save': 'Save', 'pset.ok': 'Settings saved',
    'pset.thr': 'Container lasts fewer than', 'pset.warn': 'Warning', 'pset.low': 'Alarm', 'pset.thr.def': 'standard', 'pset.days': 'days',
    'pset.thr.hint': 'Days of supply from the schedule. Empty = standard. The alarm ("almost empty", yellow LED, MQTT) must not be above the warning.',
    'pset.prohint': 'Pro settings active: {list}',
    'pset.empty': 'When the container is empty', 'pset.empty.continue': 'Keep dosing', 'pset.empty.pause': 'Pause',
    'pset.empty.hint.continue': 'The content is only calculated, there may be some left. What is dosed from then on is counted and can be made up after refilling.',
    'pset.empty.hint.pause': 'No dose runs until the container is refilled, neither scheduled nor manual. The skipped amount is counted and can be made up after refilling.',
    'ph.retract': 'anti-drip', 'ph.unretract': 'preparing', 'ph.main': 'delivering', 'ph.none': '',
    'bo.title': 'Boost', 'bo.hint': 'An extra amount, e.g. to raise a value. It is spread evenly over all scheduled doses from now for the chosen days (days × 24 h) and ends by itself.',
    'bo.ml': 'Extra amount', 'bo.days': 'Spread over', 'bo.dunit': 'days', 'bo.start': 'Start boost',
    'bo.per.n': '{n} doses until {end} · ≈ {ml} ml extra per dose', 'bo.started': 'Boost started',
    'bo.one': 'Only one dose until {end} – it gets all {ml} ml extra.',
    'bo.by.days': 'Days', 'bo.by.doses': 'Doses', 'bo.nunit': 'doses',
    'bo.hint.doses': 'An extra amount, e.g. to raise a value. It is spread evenly over the next scheduled doses and ends with the last of them.',
    'bo.per.dose': '≈ {ml} ml extra per dose', 'bo.per.until': '≈ {ml} ml extra per dose · until {end}',
    'err.doses': 'Spread over 1 to {max} doses',
    'bo.active': '{rest} of {total} ml still to dose', 'bo.until1': 'Until {end} · 1 dose left with {ml} ml', 'bo.until': 'Until {end} · {n} doses left at {ml} ml',
    'bo.wait': 'Starts with the next scheduled dose.', 'bo.stop': 'End boost',
    'bo.stop.ask': 'End the boost of pump {n}? The remaining {ml} ml are dropped.', 'bo.stopped': 'Boost ended',
    'bo.noplan': 'A boost needs a schedule – it is added to its doses.',
    'bo.mode.manual_only': 'The pump is set to “manual only” – no boost possible.',
    'bo.mode.disabled': 'The pump is off – no boost possible.',
    'bo.paused.manual_only': 'The pump is set to “manual only” – the boost is paused.',
    'bo.paused.disabled': 'The pump is off – the boost is paused.',
    'bo.limit': 'The daily limit of {l} ml has room for only about {f} ml of it: the scheduled doses go first, and the rest is not dosed.',
    'bo.limit0': 'The daily limit of {l} ml has no room for a boost: the schedule uses it up.',
    'bo.limited': 'The daily limit has no room for all of it: the scheduled doses go first.',
    'err.no_slots': 'No scheduled doses in this period',
    'chip.boost': 'Boost',
  },
});

const refresh = () => { reloadPumps(); reloadSched(); };
const dec = v => String(v).replace(',', '.');
// Number for an input field: at most `digits` decimals, no zeros at the end, no thousands
// separator, the decimal separator of the UI language
const numText = (v, digits) => String(Number(Number(v).toFixed(digits))).replace('.', decimalSep());
// Amount for an input field: at most 2 decimals
const mlText = v => numText(v, 2);

// ---------------------------------------------------------------------------

// Notices of the pump below the container card (which keeps its size for
// every pump): one card for alarms, one for warnings, only when there are any
function PumpAlerts({ p, sp }) {
  const al = alerts(p, sp);
  return ['err', 'warn'].map(cls => {
    const list = al.filter(a => a.cls === cls);
    return list.length > 0 && html`<section class=${'card notice ' + cls}>
      <h2><${Ic} n=${cls}/>${t(list.length > 1 ? 'ct.' + cls + 's' : 'ct.' + cls)}</h2>
      <ul>${list.map(a => html`<li>${a.text}</li>`)}</ul></section>`;
  });
}

const kMaxBoostDoses = 100;  // sched::kMaxBoostDoses

// Unit of a boost window: days for a plan that runs every day, otherwise
// doses (over days a boost would land on the few dose days in between)
const boostUnit = sp => (sp && sp.plan && !sp.plan.every_day ? 'doses' : 'days');

// About the most one day gets with a boost of v ml over n doses: a dose day of
// the plan plus the share of at most its doses (for the daily limit warning)
const boostDay = (plan, v, n) => plan.day_ml + (Math.min(plan.day_doses, n) * v) / n;
// Hint for a boost over n doses that the daily limit has no room for: the device lets the scheduled
// doses go first, so about how much of it fits beside them
const limitHint = (plan, lim, n) => {
  const free = (lim - plan.day_ml) * Math.max(1, n / (plan.day_doses || 1));
  return free > 0.005 ? t('bo.limit', { l: num(lim, 2), f: num(free, 2) }) : t('bo.limit0', { l: num(lim, 2) });
};

// What another card fills into a form of the page: the boost card takes an amount and its window from
// the catch-up question ("Adjust…"), the settings take a daily limit from the hint of the schedule
let boostPrefill = null;  // {pump, ml, by: 'days' or 'doses', n}
let limitPrefill = null;  // {pump, day_ml}
const prefillHub = hub();
const kMaxLimitMl = 10000;  // of the settings (dosing_api.cpp)
const suggestLimit = (pump, day_ml) => { limitPrefill = { pump, day_ml }; prefillHub.emit(); };

// After a refill: make up what the aquarium missed while the container was
// empty, as a boost over the scheduled doses (a running boost is replaced and
// its rest included), in the unit of the boost card. Days: as many as it takes
// that each gets at most the plan's daily amount on top, at least up to the
// next dose (a boost needs a dose in its window). Doses: as many as it takes
// that each gets at most a normal dose on top.
function offerCatchUp(p, sp, since, doses, paused, ok, msg, nowLocal) {
  const r = Math.round;
  const plan = sp && sp.plan;
  if (p.mode !== 'auto' || !plan || !sp.next) {
    msg.ok(ok + ' · ' + t('cu.noplan', { ml: num(since, 2), doses: dosesText(doses) }));
    return null;
  }
  const b = sp.boost;
  const total = r((since + (b ? b.remaining_ml : 0)) * 100) / 100;
  const by = boostUnit(sp);
  let n, point, top, cnt;
  if (by === 'days') {
    const ms = l => Date.parse(l.slice(0, 16).replace(' ', 'T') + ':00Z');
    const toNext = sp.next.local && nowLocal ? Math.ceil((ms(sp.next.local) - ms(nowLocal)) / 86400000) : 1;
    n = Math.min(30, Math.max(1, toNext, Math.ceil(total / (plan.day_ml > 0 ? plan.day_ml : total) - 1e-9)));
    point = n === 1 ? t('cu.plan1', { total: num(total, 2) })
      : t('cu.plan', { total: num(total, 2), d: n, ml: num(total / n, 2) });
    top = plan.day_ml + total / n;
    cnt = n * plan.day_doses;
  } else {
    const dose = plan.day_doses > 0 && plan.day_ml > 0 ? plan.day_ml / plan.day_doses : total;
    n = Math.min(kMaxBoostDoses, Math.max(1, Math.ceil(total / dose - 1e-9)));
    point = n === 1 ? t('cu.dose1', { total: num(total, 2) })
      : t('cu.doses', { total: num(total, 2), n, ml: num(total / n, 2) });
    top = boostDay(plan, total, n);
    cnt = n;
  }
  const points = [point];
  if (b) points.push(t('cu.boost', { ml: num(b.remaining_ml, 2) }));
  const lim = p.daily.limit_ml;
  if (lim > 0 && top > lim) points.push(limitHint(plan, lim, cnt));
  msg.ok(ok);
  return ask(t('cu.text.' + (paused ? 'pause' : 'continue'), { ml: num(since, 2), doses: dosesText(doses) }),
    // "Adjust…" fills the boost form, which a running boost hides
    { title: t('cu.title'), ok: t('cu.ok'), alt: b ? '' : t('cu.adjust'), cancel: t('cu.no'), points })
    .then(a => {
      // after the dialog has closed and given the focus back
      if (a === 'alt') { boostPrefill = { pump: p.pump, ml: total, by, n }; setTimeout(prefillHub.emit, 0); return null; }
      if (a !== true) return null;
      return api('POST', 'api/v1/pumps/boost?' + qs({ pump: p.pump, ml: dec(total), [by]: n }))
        .then(() => { msg.ok(t('cu.started')); refresh(); });
    }).catch(msg.err);
}

// Container card, the same size for every pump
function ContainerCard({ p, sp, nowLocal }) {
  const c = p.container;
  const [edit, setEdit] = useState(false);
  const [cap, setCap] = useState('');
  const [rem, setRem] = useState('');
  const msg = useMsg();
  const open = () => {
    setCap(c.tracked ? mlText(c.capacity_ml) : '');
    setRem(c.tracked ? mlText(c.remaining_ml) : '');
    msg.clear();
    setEdit(true);
  };
  // A new amount ends the count since empty: offer to make up what the aquarium missed
  const since = sinceEmpty(c), doses = c.since_empty_doses || 0;
  const done = (ok, remV) => {
    refresh();
    if (since > 0 && remV > 0) return offerCatchUp(p, sp, since, doses, c.on_empty === 'pause', ok, msg, nowLocal);
    msg.ok(ok);
    return null;
  };
  const refill = () => api('POST', 'api/v1/pumps/container?' + qs({ pump: p.pump, remaining_ml: c.capacity_ml }))
    .then(() => done(t('ct.refilled'), c.capacity_ml)).catch(msg.err);
  const save = e => {
    e.preventDefault();
    const capV = cap.trim() === '' ? 0 : parseNum(cap);
    const remV = rem.trim() === '' ? capV : parseNum(rem);
    if (Number.isNaN(capV) || Number.isNaN(remV) || remV > capV) { msg.err({ code: 'invalid_param' }); return; }
    api('POST', 'api/v1/pumps/container?' + qs({ pump: p.pump, capacity_ml: dec(capV), remaining_ml: dec(remV) }))
      .then(() => { setEdit(false); return done(t('ct.ok'), capV > 0 ? remV : 0); }).catch(msg.err);
  };
  return html`<section class="card hero" style=${{ '--pc': pumpColor(p.pump) }}>
    <div class="hero-in">
      <${Container} p=${p} sp=${sp} size="l"/>
      <div class="hero-text">
        <div class="hero-info">
          <h2>${t('ct.title')}</h2>
          <div class="hero-amt">${c.tracked ? html`
            <div class="big num">${num(c.remaining_ml, 2)} ml</div>
            <div class="mut">${t('ct.of', { cap: num(c.capacity_ml, 2) })}</div>
            ${since > 0 && html`<div class="err small num">${t('ct.sl.' + (c.on_empty === 'pause' ? 'pause' : 'continue'),
              { ml: num(since, 2), doses: dosesText(doses) })}</div>`}`
          : html`<div class="mut">${t('ct.off')}</div><p class="mut small">${t('ct.off.hint')}</p>`}</div>
          <div class="pc-stats hero-stats"><${PumpStats} p=${p} sp=${sp} nowLocal=${nowLocal} boostNote/></div>
        </div>
        <div class="row">
          ${c.tracked && html`<button onClick=${refill}>${t('ct.refill')}</button>`}
          <button class="sec" onClick=${open}>${t('ct.edit')}</button>
        </div>
      </div>
    </div>
    ${edit && html`<form class="sub" onSubmit=${save}>
      <div class="form-row">
        <label>${t('ct.cap')}<${Amount} value=${cap} onInput=${setCap} unit="ml"/></label>
        <label>${t('ct.rem')}<${Amount} value=${rem} onInput=${setRem} unit="ml"/></label>
      </div>
      <div class="row"><button type="submit">${t('ct.save')}</button>
        <button type="button" class="sec" onClick=${() => setEdit(false)}>${t('ct.cancel')}</button></div>
    </form>`}
    ${msg.node}
  </section>`;
}

function Progress({ p }) {
  const pct = p.target_ml ? Math.min(100, (p.done_ml / p.target_ml) * 100) : null;
  const text = p.activity === 'priming' || p.activity === 'draining'
    ? t('prime.run', { s: num(p.prime_s, 0), ml: num(p.done_ml, 2) })
    : t('dose.run', { done: num(p.done_ml, 2), target: num(p.target_ml, 2) });
  return html`<div class="running">
    <div class="row small"><b>${t('act.' + p.activity)}</b><span class="num">${text}</span>
      <span class="mut">${t('ph.' + p.phase)}</span></div>
    <div class=${'bar' + (pct === null ? ' indet' : '')}><i style=${{ width: (pct ?? 100) + '%' }}></i></div>
  </div>`;
}

// With the lock-time policy "ask" a dose during a lock time asks what to do: cancel, wait
// for the end (lock=queue) or dose anyway (lock=override)
function askLock(e, pumps, nowLocal) {
  const holder = (pumps || []).find(x => x.pump === e.pump);
  const name = holder ? pumpName(holder) : t('pump', { n: e.pump });
  const at = e.retry_local && whenLocal(e.retry_local, nowLocal);
  return ask(at ? t('dose.ask.until', { p: name, at }) : t('dose.ask.running', { p: name }), {
    title: t('dose.ask.title'), ok: t('dose.ask.over'), danger: true,
    alt: at ? t('dose.ask.wait', { at }) : t('dose.ask.after'),
  }).then(c => (c === 'alt' ? 'queue' : c ? 'override' : null));
}

function DoseCard({ p, pro, nowLocal }) {
  const st = useStore();
  const [ml, setMl] = useState('1');
  const [tier, setTier] = useState(null);  // picked for this dose; null: the speed of the pump
  const msg = useMsg();
  const busy = p.activity !== 'idle';
  const dose = e => {
    e.preventDefault();
    const v = parseNum(ml);
    if (!(v > 0)) { msg.err({ code: 'invalid_param' }); return; }
    const send = lock => api('POST', 'api/v1/pumps/dose?' + qs({ pump: p.pump, ml: dec(v), tier: pro ? tier : undefined, lock }))
      .then(j => { (j && j.status === 'queued') ? msg.ok(t('dose.queued')) : msg.ok(t('dose.ok', { ml: num(v, 2) })); refresh(); });
    send().catch(err => {
      const info = (err.body && err.body.error) || {};
      if (err.code === 'collision_lock' && info.ask) {
        askLock(info, st.pumps, nowLocal).then(lock => lock && send(lock)).catch(msg.err);
      } else if (err.code === 'collision_lock') {
        msg.err(info.retry_local ? t('dose.lock', { at: whenLocal(info.retry_local, nowLocal) }) : t('dose.lock2'));
      } else msg.err(err);
    });
  };
  const stop = () => api('POST', 'api/v1/pumps/stop?pump=' + p.pump).then(refresh).catch(msg.err);
  return html`<section class=${'card' + (p.mode === 'disabled' ? ' off' : '')}><h2>${t('dose.title')}</h2>
    <form onSubmit=${dose}>
      <div class="form-row">
        <label>${t('dose.amount')}<${Amount} value=${ml} onInput=${setMl} unit="ml"/></label>
        ${pro && html`<div class="field"><span class="lbl">${t('tier.title')}</span>
          <${Seg} value=${tier ?? p.speed.tier} onChange=${setTier} options=${p.speed.tiers.map((x, i) => [i, t('tier.' + i)])}/></div>`}
      </div>
      <div class="row">
        <button type="submit" disabled=${busy || p.mode === 'disabled'}>${t('dose.btn')}</button>
        ${p.activity === 'dosing' && html`<button type="button" class="danger" onClick=${stop}>■ ${t('dose.stop')}</button>`}
      </div>
    </form>
    ${p.activity === 'dosing' && html`<${Progress} p=${p}/>`}
    ${msg.node}
  </section>`;
}

// Fill button (hold) with progress, or with drain the button that empties the
// tube backwards: over the live connection with a dead man's beat, otherwise REST.
// bare: the button only (the caller shows progress and the note)
function PrimeHold({ p, msg, drain, bare }) {
  const ws = liveOpen();
  const type = drain ? 'drain' : 'prime';
  const act = drain ? 'draining' : 'priming';
  // both calls written out, so that the contract test checks them against the firmware routes
  const rest = q => (drain ? api('POST', 'api/v1/pumps/drain?' + q) : api('POST', 'api/v1/pumps/prime?' + q));
  const call = action => (ws
    ? liveCall({ type, pump: p.pump, action })
    : rest(qs({ pump: p.pump, action })));
  const start = () => { msg.clear(); return call('start').catch(e => { msg.err(e); throw e; }); };
  const beat = () => call('beat').catch(e => { msg.err(e); throw e; });
  const stop = () => call('stop').catch(() => {});
  const other = p.activity !== 'idle' && p.activity !== act;
  const button = html`<${HoldButton} cls="svc" label=${t(type + '.btn')} activeLabel=${t(type + '.held')}
      disabled=${other || p.mode === 'disabled'} onStart=${start} onBeat=${beat} onStop=${stop}/>`;
  if (bare) return button;
  return html`${button}
    ${p.activity === act && html`<${Progress} p=${p}/>`}
    ${!ws && html`<p class="mut small">${t('prime.rest')}</p>`}`;
}

// Start of a calibration: is the tube filled (fill it right here), then the
// measuring cup
function CalibDialog({ p, ml, onStart, onClose }) {
  const msg = useMsg();
  const ok = useRef(null);
  useEffect(() => {
    const back = document.activeElement;
    if (ok.current) ok.current.focus();
    const esc = e => { if (e.key === 'Escape') onClose(); };
    addEventListener('keydown', esc);
    return () => { removeEventListener('keydown', esc); if (back && back.focus) back.focus(); };
  }, []);
  const priming = p.activity === 'priming';
  return html`<div class="overlay" onClick=${e => { if (e.target === e.currentTarget && !priming) onClose(); }}>
    <section class="card dialog" role="dialog" aria-modal="true" aria-labelledby="cal-dlg">
      <div class="row"><h2 id="cal-dlg">${t('cal.dlg.title', { n: p.pump })}</h2></div>
      <h3>${t('cal.dlg.q1')}</h3>
      <p class="mut small">${t('cal.dlg.fill')}</p>
      <${PrimeHold} p=${p} msg=${msg}/>
      <h3>${t('cal.dlg.q2')}</h3>
      <p class="mut small">${t('cal.dlg.cup', { ml: num(ml, 2) })}</p>
      ${msg.node}
      <div class="row end">
        <button type="button" class="sec" onClick=${onClose}>${t('ui.cancel')}</button>
        <button type="button" ref=${ok} disabled=${p.activity !== 'idle'} onClick=${onStart}>${t('cal.dlg.ok')}</button>
      </div>
    </section>
  </div>`;
}

function CalibCard({ p, pro }) {
  const cal = p.calibration;
  const [target, setTarget] = useState('');
  const [measured, setMeasured] = useState('');
  const [dlg, setDlg] = useState(null);  // target amount while the start dialog is open
  const msg = useMsg();
  const running = p.activity === 'calibrating';
  const open = () => {
    const v = target.trim() === '' ? undefined : parseNum(target);
    if (Number.isNaN(v) || v === 0) { msg.err({ code: 'invalid_param' }); return; }
    msg.clear();
    setDlg({ v });
  };
  const start = () => {
    const { v } = dlg;
    setDlg(null);
    api('POST', 'api/v1/pumps/calibrate?' + qs({ pump: p.pump, action: 'start', ml: v === undefined ? undefined : dec(v) }))
      .then(refresh).catch(msg.err);
  };
  const apply = e => {
    e.preventDefault();
    const v = parseNum(measured);
    if (!(v > 0)) { msg.err({ code: 'invalid_param' }); return; }
    api('POST', 'api/v1/pumps/calibrate?' + qs({ pump: p.pump, action: 'apply', measured_ml: dec(v) }))
      .then(() => { setMeasured(''); msg.ok(t('cal.done')); refresh(); }).catch(msg.err);
  };
  const discard = () => api('POST', 'api/v1/pumps/calibrate?' + qs({ pump: p.pump, action: 'cancel' }))
    .then(() => { msg.clear(); refresh(); }).catch(msg.err);
  const when = cal.calibrated_at > 0 ? new Date(cal.calibrated_at * 1000).toLocaleDateString(getLang()) : '';
  let body;
  if (running) {
    body = html`<div class="running"><div class="small">${t('cal.running', { done: num(p.done_ml, 2) })}</div>
      <div class="bar"><i style=${{ width: Math.min(100, (p.done_ml / (p.target_ml || 1)) * 100) + '%' }}></i></div></div>`;
  } else if (cal.pending) {
    body = html`<form onSubmit=${apply}>
      <p>${t('cal.ask', { ml: num(cal.pending_target_ml, 2) })}</p>
      <div class="form-row"><label>${t('cal.measured')}<${Amount} value=${measured} onInput=${setMeasured} unit="ml"/></label></div>
      <div class="row"><button type="submit">${t('cal.apply')}</button>
        <button type="button" class="sec" onClick=${discard}>${t('cal.discard')}</button></div>
    </form>`;
  } else {
    body = html`<ol class="steps small">
        <li>${t('cal.s0')}</li>
        <li>${t('cal.s1')}</li>
        <li>${t('cal.s2', { ml: target.trim() || num(cal.target_ml, 2) })}</li>
      </ol>
      ${pro && html`<div class="form-row"><label>${t('cal.target')}<${Amount} value=${target} onInput=${setTarget} unit="ml" placeholder=${num(cal.target_ml, 2)}/></label></div>`}
      <button class="sec" onClick=${open} disabled=${p.activity !== 'idle' || p.mode === 'disabled'}>${t('cal.start')}</button>`;
  }
  // the dialog sits next to the card, not in it: the card's backdrop-filter would make it the
  // containing block of the fixed overlay and let later cards paint over it
  return html`<section class=${'card' + (p.mode === 'disabled' ? ' off' : '')}><h2>${t('cal.title')}</h2>
    <p class=${cal.calibrated ? 'small' : 'small warn'}>${cal.calibrated
      ? t('cal.ok', { v: num(cal.ml_per_rev, 4) }) + (when ? ' ' + t('cal.when', { d: when }) : '') : t('cal.none')}</p>
    ${body}
    ${msg.node}
  </section>
  ${dlg && html`<${CalibDialog} p=${p} ml=${dlg.v ?? cal.target_ml} onStart=${start} onClose=${() => setDlg(null)}/>`}`;
}

function UsageCard({ p, pro }) {
  const msg = useMsg();
  const d = p.daily, tb = p.tube, last = p.last || {};
  const resetTube = async () => {
    if (!(await ask(t('use.tube.ask', { n: p.pump }), { ok: t('use.tube.reset') }))) return;
    api('POST', 'api/v1/pumps/tube?' + qs({ pump: p.pump, hours: 0 })).then(() => { msg.ok(t('use.tube.ok')); refresh(); }).catch(msg.err);
  };
  const none = html`<span class="mut">${t('use.none')}</span>`;
  const lastText = last.result
    ? `${t('act.' + last.activity)} · ${num(last.done_ml, 2)} ml · ${t('res.' + resultOf(last.result, last.fault))}` : none;
  return html`<section class="card usage"><h2>${t('use.title')}</h2>
    <dl class="stats">
      <dt>${t('use.limit')}</dt><dd class="num">${d.limit_ml ? num(d.limit_ml, 2) + ' ml' : t('use.off')}</dd>
      <dt>${t('use.last')}</dt><dd>${lastText}</dd>
      <dt>${t('use.total')}</dt><dd class="num">${num(p.total_ml, 2)} ml</dd>
      <dt>${t('use.tube')}</dt><dd class="num">${t('use.tube.v', { h: num(tb.hours, 1), lim: tb.limit_h })}
        <div class="bar"><i style=${{ width: Math.min(100, tb.percent) + '%', background: tb.percent >= 100 ? 'var(--err)' : undefined }}></i></div></dd>
    </dl>
    ${pro && html`<div class="holds"><${PrimeHold} p=${p} msg=${msg} bare/><${PrimeHold} p=${p} msg=${msg} drain bare/></div>
      ${(p.activity === 'priming' || p.activity === 'draining') && html`<${Progress} p=${p}/>`}
      ${!liveOpen() && html`<p class="mut small">${t('prime.rest')}</p>`}
      <div class="row"><button class="sec wide" onClick=${resetTube}>${t('use.tube.reset')}</button></div>`}
    ${msg.node}
  </section>`;
}

// Window in days or in doses: by the plan (boostUnit), the pro view can
// switch. Before the start the device says how many scheduled doses the window
// holds and when it ends; the card names the share per dose from that.
function BoostCard({ p, sp, nowLocal, pro }) {
  const [ml, setMl] = useState('');
  const [days, setDays] = useState('3');
  const [doses, setDoses] = useState('5');
  const unit = boostUnit(sp);
  const [by, setBy] = useState(unit);
  const [preview, setPreview] = useState(null);  // GET /api/v1/pumps/boost and what it was asked for (key)
  const [busy, setBusy] = useState(false);
  const msg = useMsg();
  const card = useRef(null);
  useEffect(() => setBy(unit), [p.pump, unit]);  // another pump or plan: its unit again
  // "Adjust…" in the catch-up question: its amount and window in the form
  prefillHub.use();
  useEffect(() => {
    const f = boostPrefill;
    if (!f || f.pump !== p.pump) return;
    boostPrefill = null;
    setMl(mlText(f.ml));
    if (f.by === 'doses') setDoses(String(f.n));
    else setDays(String(f.n));
    setBy(f.by);
    msg.clear();
    if (card.current) {
      card.current.scrollIntoView({ behavior: 'smooth', block: 'center' });
      const input = card.current.querySelector('input');
      if (input) input.focus({ preventScroll: true });
    }
  });
  const b = sp && sp.boost;
  const auto = p.mode === 'auto';
  const plan = sp && sp.plan;
  const byDoses = (pro ? by : unit) === 'doses';
  const v = parseNum(ml), n = parseInt(byDoses ? doses : days, 10);
  const nOk = byDoses ? n >= 1 && n <= kMaxBoostDoses : n >= 1 && n <= 30;
  const ok = v > 0 && nOk;
  // asked again with every status (a dose passed, the plan changed)
  const key = !b && auto && plan && ok ? `${p.pump} ${byDoses ? 'doses' : 'days'} ${n}` : '';
  useEffect(() => {
    if (!key) return undefined;
    let live = true;
    const wait = setTimeout(() => api('GET', 'api/v1/pumps/boost?' + qs({ pump: p.pump, [byDoses ? 'doses' : 'days']: n }))
      .then(r => live && setPreview({ ...r, key }), () => live && setPreview(null)), 250);
    return () => { live = false; clearTimeout(wait); };
  }, [key, sp]);
  const pv = preview && preview.key === key ? preview : null;
  const run = (q, note) => {
    setBusy(true);
    return api('POST', 'api/v1/pumps/boost?' + qs({ pump: p.pump, ...q }))
      .then(() => { msg.ok(note); refresh(); }).catch(msg.err).finally(() => setBusy(false));
  };
  let body;
  if (b) {
    const done = Math.max(0, b.total_ml - b.remaining_ml);
    const stop = () => ask(t('bo.stop.ask', { n: p.pump, ml: num(b.remaining_ml, 2) }), { ok: t('bo.stop') })
      .then(yes => yes && run({ action: 'stop' }, t('bo.stopped')));
    body = html`<p><b class="num">${t('bo.active', { rest: num(b.remaining_ml, 2), total: num(b.total_ml, 2) })}</b></p>
      <div class="bar"><i style=${{ width: Math.min(100, (done / (b.total_ml || 1)) * 100) + '%' }}></i></div>
      ${b.end_local && html`<p class="small mut">${counted(b.doses_left, 'bo.until1', 'bo.until',
        { end: whenLocal(b.end_local, nowLocal), ml: num(b.per_dose_ml, 2) })}</p>`}
      ${!b.active && auto && html`<p class="small mut">${t('bo.wait')}</p>`}
      ${b.limited && html`<p class="small warn">${t('bo.limited')}</p>`}
      <div class="row"><button type="button" class="sec" onClick=${stop} disabled=${busy}>${t('bo.stop')}</button></div>`;
  } else if (!auto) {
    body = null;  // the plan does not run, so the device takes no boost (no_slots)
  } else {
    const none = pv && !pv.doses;  // the device would answer no_slots
    const lim = p.daily.limit_ml;
    const cnt = byDoses ? n : pv ? pv.doses : 0;
    const top = ok && plan && cnt > 0 ? boostDay(plan, v, cnt) : 0;
    const end = pv && pv.end_local ? whenLocal(pv.end_local, nowLocal) : '';
    let share = null;
    if (ok && byDoses) share = html`<p class="small">${end ? t('bo.per.until', { ml: num(v / n, 2), end }) : t('bo.per.dose', { ml: num(v / n, 2) })}</p>`;
    else if (ok && pv && pv.doses === 1) share = html`<p class="small warn">${t('bo.one', { ml: num(v, 2), end })}</p>`;
    else if (ok && pv && pv.doses > 1) share = html`<p class="small">${t('bo.per.n', { n: pv.doses, ml: num(v / pv.doses, 2), end })}</p>`;
    const submit = e => {
      e.preventDefault();
      if (!ok) { msg.err(v > 0 && byDoses ? t('err.doses', { max: kMaxBoostDoses }) : { code: 'invalid_param' }); return; }
      if (none) { msg.err({ code: 'no_slots' }); return; }
      run({ ml: dec(v), ...(byDoses ? { doses: n } : { days: n }) }, t('bo.started')).then(() => setMl(''));
    };
    body = html`<p class="small mut">${t(byDoses ? 'bo.hint.doses' : 'bo.hint')}</p>
      <form novalidate onSubmit=${submit}>
        ${pro && html`<${Seg} value=${by} onChange=${setBy} options=${[['days', t('bo.by.days')], ['doses', t('bo.by.doses')]]}/>`}
        <div class="form-row">
          <label>${t('bo.ml')}<${Amount} value=${ml} onInput=${setMl} unit="ml"/></label>
          ${byDoses
            ? html`<label>${t('bo.days')}<${Amount} value=${doses} onInput=${setDoses} unit=${t('bo.nunit')}/></label>`
            : html`<label>${t('bo.days')}<${Amount} value=${days} onInput=${setDays} unit=${t('bo.dunit')}/></label>`}
        </div>
        ${share}
        ${ok && none && html`<p class="small warn">${t('err.no_slots')}</p>`}
        ${lim > 0 && top > lim && html`<p class="small warn">${limitHint(plan, lim, cnt)}</p>`}
        ${sp && !plan && html`<p class="small warn">${t('bo.noplan')}</p>`}
        <div class="row"><button type="submit" disabled=${busy || !ok || none}>${t('bo.start')}</button></div>
      </form>`;
  }
  return html`<section ref=${card} class=${'card boost' + (p.mode === 'disabled' ? ' off' : '')}><h2>${t('bo.title')}</h2>
    ${!auto && html`<p class="small warn keep">${t((b ? 'bo.paused.' : 'bo.mode.') + p.mode)}</p>`}
    ${body}
    ${msg.node}
  </section>`;
}

// Pro values that differ from the defaults (shown as a hint in the simple view)
function proActive(p) {
  const out = [];
  if (p.speed.tier !== 1) out.push(t('pset.tier') + ': ' + t('tier.' + p.speed.tier));
  if (p.retract.setting !== 'off') out.push(t('pset.retract') + ': ' + num(p.retract.rev, 3) + ' ' + t('pset.rev'));
  if (p.daily.limit_ml) out.push(t('pset.limit') + ': ' + num(p.daily.limit_ml, 2) + ' ml');
  const c = p.container;
  if (c.own_warn_days || c.own_low_days) out.push(t('pset.thr') + ': ' + c.warn_days + ' / ' + c.low_days + ' ' + t('pset.days'));
  if (p.direction === 'ccw') out.push(t('pset.dir') + ': ' + t('pset.dir.ccw'));
  return out;
}

// Off, 3, 6, 9, 12 months (and a value set elsewhere, up to 24)
function recalOptions(cur) {
  const ms = [0, 3, 6, 9, 12];
  if (!ms.includes(cur)) ms.push(cur);
  return ms.map(m => [m, m ? t('pset.recal.m', { m }) : t('pset.recal.off')]);
}

// The device takes names of up to 23 bytes; maxlength counts characters
const kMaxName = 23;
const nameTooLong = s => new TextEncoder().encode(s.trim()).length > kMaxName;

// Form values of the settings as the device has them
const settingsOf = p => ({
  name: p.name, mode: p.mode, tier: p.speed.tier, retract: p.retract.setting,
  retractRev: numText(p.retract.setting === 'own' ? p.retract.rev : p.retract.global_rev, 3),
  limit: p.daily.limit_ml ? mlText(p.daily.limit_ml) : '0',
  dir: p.direction, recal: p.calibration.remind_months, empty: p.container.on_empty || 'continue',
  warn: p.container.own_warn_days ? String(p.container.own_warn_days) : '',
  low: p.container.own_low_days ? String(p.container.own_low_days) : '',
});

// What the user changed in the form, as parameters of the request (null: a value is not valid).
// Nothing else is sent: what changed elsewhere meanwhile (another browser, Home Assistant) stays.
function settingsChanges(f, p, pro) {
  const base = settingsOf(p), edited = k => f[k] !== base[k];
  const amount = v => (v.trim() === '' ? 0 : parseNum(v));
  const q = {};
  if (edited('name')) q.name = f.name.trim();
  if (edited('mode')) q.mode = f.mode;
  if (edited('recal')) q.remind_months = f.recal;
  if (p.container.tracked && edited('empty')) q.on_empty = f.empty;
  if (!pro) return q;
  if (edited('tier')) q.tier = f.tier;
  if (edited('dir')) q.direction = f.dir;
  if (edited('limit')) {
    const v = amount(f.limit);
    if (Number.isNaN(v)) return null;
    q.daily_limit_ml = dec(v);
  }
  if (f.retract !== 'own') {
    if (edited('retract')) q.retract_rev = f.retract;
  } else if (edited('retract') || edited('retractRev')) {
    const v = parseNum(f.retractRev);
    if (!(v > 0 && v <= 2)) return null;
    q.retract_rev = dec(v);
  }
  for (const k of ['warn', 'low']) {
    if (!edited(k)) continue;
    const v = amount(f[k]);
    if (!(Number.isInteger(v) && v <= 60)) return null;
    q[k + '_days'] = v;
  }
  return q;
}

function SettingsCard({ p, pro }) {
  // Follows the device in the fields the user has not changed
  const [f, setF] = useDraft(settingsOf(p), [p]);
  const [suggested, setSuggested] = useState(null);  // the daily limit the hint of the schedule filled in
  const limit = useRef(null);
  const msg = useMsg();
  const set = patch => setF(prev => ({ ...prev, ...patch }));
  prefillHub.use();
  useEffect(() => {
    const s = limitPrefill;
    if (!s || s.pump !== p.pump || !limit.current) return;
    limitPrefill = null;
    const v = mlText(Math.min(2 * s.day_ml, kMaxLimitMl));
    set({ limit: v });
    setSuggested({ v, day_ml: s.day_ml });
    msg.clear();
    limit.current.scrollIntoView({ behavior: 'smooth', block: 'center' });
    limit.current.querySelector('input').focus({ preventScroll: true });
  });
  const save = e => {
    e.preventDefault();
    if (nameTooLong(f.name)) { msg.err(t('pset.name.long')); return; }
    const q = settingsChanges(f, p, pro);
    if (!q) { msg.err({ code: 'invalid_param' }); return; }
    api('POST', 'api/v1/pumps/settings?' + qs({ pump: p.pump, ...q }))
      .then(() => { msg.ok(t('pset.ok')); refresh(); }).catch(msg.err);
  };
  const hint = !pro && proActive(p);
  return html`<section class="card"><h2>${t('pset.title')}</h2>
    <form onSubmit=${save}>
      <label class="field">${t('pset.name')}
        <input type="text" maxlength=${kMaxName} class=${nameTooLong(f.name) ? 'bad' : ''} value=${f.name}
          placeholder=${t('pset.name.ph')} onInput=${e => set({ name: e.target.value })}/></label>
      <div class="field"><span class="lbl">${t('pset.mode')}</span>
        <${Seg} value=${f.mode} onChange=${v => set({ mode: v })} options=${['auto', 'manual_only', 'disabled'].map(m => [m, t('mode.' + m)])}/>
        <span class="mut small">${t('mode.hint.' + f.mode)}</span></div>
      <div class="field"><span class="lbl">${t('pset.recal')}</span>
        <${Seg} value=${f.recal} onChange=${v => set({ recal: v })} options=${recalOptions(f.recal)}/>
        <span class="mut small">${t('pset.recal.hint')}</span></div>
      ${p.container.tracked && html`<div class="field"><span class="lbl">${t('pset.empty')}</span>
        <${Seg} value=${f.empty} onChange=${v => set({ empty: v })} options=${['continue', 'pause'].map(m => [m, t('pset.empty.' + m)])}/>
        <span class="mut small">${t('pset.empty.hint.' + f.empty)}</span></div>`}
      ${pro && html`<fieldset class="pro"><legend>${t('pset.pro')}</legend>
        <div class="field"><span class="lbl">${t('pset.tier')}</span>
          <${Seg} value=${f.tier} onChange=${v => set({ tier: v })}
            options=${p.speed.tiers.map((x, i) => [i, `${t('tier.' + i)} · ${num(x.ml_min, 0)} ml/min`])}/></div>
        <div class="field"><span class="lbl">${t('pset.retract')}</span>
          <${Seg} value=${f.retract} onChange=${v => set({ retract: v })} options=${[['off', t('pset.retract.off')],
            ['global', t('pset.retract.def', { r: num(p.retract.global_rev, 3) })], ['own', t('pset.retract.own')]]}/>
          ${f.retract === 'own' && html`<${Amount} value=${f.retractRev} onInput=${v => set({ retractRev: v })} unit=${t('pset.rev')} label=${t('pset.retract')}/>`}
          <span class="mut small">${t('pset.retract.hint')}</span></div>
        <label ref=${limit} class="field">${t('pset.limit')}<${Amount} value=${f.limit} onInput=${v => set({ limit: v })} unit="ml"/>
          <span class="mut small">${suggested && f.limit === suggested.v && !p.daily.limit_ml
            ? t('pset.limit.sug', { ml: num(suggested.day_ml, 2) }) : t('pset.limit.hint')}</span></label>
        <div class="field"><span class="lbl">${t('pset.thr')}</span>
          <div class="form-row">
            <label>${t('pset.warn')}<${Amount} value=${f.warn} onInput=${v => set({ warn: v })} unit=${t('pset.days')}
              placeholder=${p.container.own_warn_days ? t('pset.thr.def') : String(p.container.warn_days)}/></label>
            <label>${t('pset.low')}<${Amount} value=${f.low} onInput=${v => set({ low: v })} unit=${t('pset.days')}
              placeholder=${p.container.own_low_days ? t('pset.thr.def') : String(p.container.low_days)}/></label>
          </div>
          <span class="mut small">${t('pset.thr.hint')}</span></div>
        <div class="field"><span class="lbl">${t('pset.dir')}</span>
          <${Seg} value=${f.dir} onChange=${v => set({ dir: v })} options=${[['cw', t('pset.dir.cw')], ['ccw', t('pset.dir.ccw')]]}/>
          <span class="mut small">${t('pset.dir.hint')}</span></div>
      </fieldset>`}
      <div class="row"><button type="submit">${t('pset.save')}</button></div>
    </form>
    ${hint && hint.length > 0 && html`<p class="prohint small">${t('pset.prohint', { list: hint.join(' · ') })}</p>`}
    ${msg.node}
  </section>`;
}

export function PumpView({ pump }) {
  const s = useStore();
  const prefs = usePrefs();
  if (!s.pumps) return html`<div class="empty">…</div>`;
  const p = s.pumps[pump - 1];
  if (!p) return html`<div class="empty">${t('pump.none', { n: pump })}</div>`;
  if (p.fitted === false) return html`<div class="empty">${t('pump.unfitted', { n: pump })}</div>`;
  const sp = s.sched ? s.sched.pumps[pump - 1] : null;
  const nowLocal = s.sched && s.sched.now_local;
  const pro = prefs.mode === 'pro';
  const st = status(p);
  return html`<${PumpTabs} current=${pump} pumps=${fittedOf(s.pumps)}/>
    <div class="page-head" style=${{ '--pc': pumpColor(p.pump) }}>
      <span class="badge big-badge">${p.pump}</span><h1>${pumpName(p)}</h1><span class="spacer"></span>
      <span class=${'chip ' + st.cls}>${t(st.key)}</span>
      ${sp && sp.boost && html`<span class="chip acc">${t('chip.boost')} +${num(sp.boost.remaining_ml, 2)} ml</span>`}
    </div>
    <div class="detail" key=${pump} style=${{ '--pc': pumpColor(p.pump) }}>
      <div class="col">
        <${ContainerCard} p=${p} sp=${sp} nowLocal=${nowLocal}/>
        <${PumpAlerts} p=${p} sp=${sp}/>
        <${ScheduleCard} p=${p} sp=${sp} pro=${pro} nowLocal=${nowLocal} onSuggestLimit=${suggestLimit}/>
        <${BoostCard} p=${p} sp=${sp} nowLocal=${nowLocal} pro=${pro}/>
        <${UsageCard} p=${p} pro=${pro}/>
      </div>
      <div class="col">
        <${DoseCard} p=${p} pro=${pro} nowLocal=${nowLocal}/>
        <${CalibCard} p=${p} pro=${pro}/>
        <${SettingsCard} p=${p} pro=${pro}/>
      </div>
    </div>`;
}
