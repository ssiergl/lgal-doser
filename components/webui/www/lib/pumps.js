// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Shared pump helpers: names, colours, state, warnings, the container graphic.
import { html } from 'lgal/lib/html.js';
import { add, getLang, num, t } from 'lgal/lib/i18n.js';
import { hm as clock } from 'lgal/lib/prefs.js';
import { icons } from 'lgal/lib/ui.js';

add({
  en: {
    'pump': 'Pump {n}',
    'st.idle': 'Ready', 'st.dosing': 'Dosing', 'st.priming': 'Filling', 'st.calibrating': 'Calibrating', 'st.draining': 'Emptying',
    'st.disabled': 'Off', 'st.manual_only': 'Manual only', 'st.paused': 'Paused',
    'al.low': 'Container almost empty', 'al.empty': 'Container empty',
    'al.empty.pause': 'Container empty – the pump pauses until it is refilled', 'al.days': 'Lasts {d} more days', 'al.day1': 'Lasts 1 more day', 'al.lt1': 'Lasts less than 1 more day',
    'al.uncal': 'Not calibrated', 'al.recal1': 'Calibration older than 1 month', 'al.recal': 'Calibration older than {m} months', 'al.newtube': 'New pump tube – calibrate again', 'al.limit': 'Daily limit reached', 'al.tube': 'Replace the pump tube',
    'al.fault': 'Last run stopped: driver fault', 'al.motor_open': 'Last run stopped: motor not connected',
    'al.failed': 'Dose failed: {r} – alarm until a dose runs again',
    'al.driver': 'Pump driver did not answer – alarm until a dose runs again', 'al.driver.now': 'Pump driver does not answer',
    'al.delayed': 'Dose waiting (lock time)', 'al.waiting': 'Dose waiting', 'al.skipped1': '1 dose skipped today', 'al.skipped': '{n} doses skipped today', 'al.calib': 'Enter the measured amount',
    'day.tomorrow': 'tomorrow',
    'ct.untracked': 'not tracked',
    'ct.empty': 'Empty', 'ct.left': '{ml} ml left',
    'ct.since.continue': 'Empty · {ml} ml dosed since', 'ct.since.pause': 'Empty · {ml} ml skipped since',
    'ct.doses1': '1 dose', 'ct.doses': '{n} doses',
    'ov.today': 'Today', 'ov.range': 'Lasts', 'ov.next': 'Next', 'ov.none': '–',
    'ov.days': '{d} days', 'ov.day1': '1 day', 'ov.lt1': '< 1 day', 'ov.next.boost': 'incl. {ml} ml boost', 'ov.boost.note': 'incl. boost (+{ml} ml per dose)',
  },
});

// A text with a number: one is the text for exactly one, many the one with {n}
export const counted = (n, one, many, vars) => t(n === 1 ? one : many, { n, ...vars });

export const pumpName = p => p.name || t('pump', { n: p.pump });
export const pumpColor = n => `var(--p${n})`;

// Status chip: activity first, then mode, then a pause at an empty container
export function status(p) {
  if (p.activity !== 'idle') return { key: 'st.' + p.activity, cls: p.activity === 'dosing' ? 'acc' : 'svc' };
  if (p.mode === 'disabled') return { key: 'st.disabled', cls: '' };
  if (pausedEmpty(p.container)) return { key: 'st.paused', cls: 'err' };
  if (p.mode === 'manual_only') return { key: 'st.manual_only', cls: 'warn' };
  return { key: 'st.idle', cls: 'ok' };
}

// Days the container lasts with the schedule (null = unknown)
export const daysLeft = sp => (sp && sp.remaining_days !== null && sp.remaining_days !== undefined ? sp.remaining_days : null);

export const isEmpty = c => c.tracked && c.remaining_ml <= 0;
// Empty and set to pause then: no dose runs until it is refilled
export const pausedEmpty = c => isEmpty(c) && c.on_empty === 'pause';
// Dosed (or skipped while paused) since the container was empty
export const sinceEmpty = c => (isEmpty(c) && c.since_empty_ml > 0 ? c.since_empty_ml : 0);
// The device counts the doses since empty up to 255 and stops there: from then on "255+"
export const dosesText = n => (n === 1 ? t('ct.doses1') : t('ct.doses', { n: n >= 255 ? '255+' : n }));
// The range as text: whole days, rounded down. Less than a day is "< 1 day" while the container
// still has some, "0 days" only once it is empty; the warning says the same in words.
const daysText = (d, empty) => (empty ? t('ov.days', { d: num(0, 0) }) : d < 1 ? t('ov.lt1')
  : Math.floor(d) === 1 ? t('ov.day1') : t('ov.days', { d: num(Math.floor(d), 0) }));
const lastsText = d => (d < 1 ? t('al.lt1')
  : Math.floor(d) === 1 ? t('al.day1') : t('al.days', { d: num(Math.floor(d), 0) }));

// Colour class of a supply in days against the container thresholds in
// effect (device values, 0 = off; defaults for older firmware)
export const daysCls = (d, c) => d === null ? '' : d < (c.low_days ?? 4) ? 'err' : d < (c.warn_days ?? 7) ? 'warn' : '';

// Result of a run for its text: of the driver faults, a motor that is not connected has its own
export const resultOf = (result, fault) => (fault === 'motor_open' ? fault : result);

// Why a dose failed or was missed (texts of the history). With a plan that runs the alarm stays until
// a dose succeeds, without one as long as the driver does not answer.
function doseAlarm(p, sp) {
  const { reason } = sp.dose_alarm;
  if (reason !== 'driver_unavailable') return t('al.failed', { r: t('hc.' + reason) });
  return t(p.mode === 'auto' && sp.plan ? 'al.driver' : 'al.driver.now');
}

// Double chevron: dosing raised (chip on the dashboard)
icons.boost = 'M6 12.5l6-6 6 6M6 19l6-6 6 6';

// Warnings of a pump, most important first: [{cls: 'err'|'warn', text}]
export function alerts(p, sp) {
  const out = [];
  const c = p.container;
  const d = daysLeft(sp);
  const fault = p.last && p.last.result === 'fault';
  if (fault) out.push({ cls: 'err', text: t('al.' + resultOf('fault', p.last.fault)) });
  const da = sp && sp.dose_alarm;
  if (da && !(fault && da.reason === 'fault')) out.push({ cls: da.level === 'critical' ? 'err' : 'warn', text: doseAlarm(p, sp) });
  if (p.calibration.pending) out.push({ cls: 'warn', text: t('al.calib') });
  const dc = c.tracked ? daysCls(d, c) : '';
  // an empty container is an alarm even without a schedule (no range then)
  if (isEmpty(c)) out.push({ cls: 'err', text: t(c.on_empty === 'pause' ? 'al.empty.pause' : 'al.empty') });
  else if (dc === 'err') out.push({ cls: 'err', text: t('al.low') });
  else if (dc === 'warn') out.push({ cls: 'warn', text: lastsText(d) });
  if (sp && sp.delayed) out.push({ cls: 'warn', text: t(sp.delayed.reason === 'collision_lock' ? 'al.delayed' : 'al.waiting') });
  if (p.daily.limit_ml && p.daily.used_ml >= p.daily.limit_ml) out.push({ cls: 'warn', text: t('al.limit') });
  const told = da && sp.skipped === 1 && sp.last_skip && sp.last_skip.reason === da.reason;  // the only one of today
  if (sp && sp.skipped && !told) out.push({ cls: 'warn', text: counted(sp.skipped, 'al.skipped1', 'al.skipped') });
  if (!p.calibration.calibrated && p.mode !== 'disabled') out.push({ cls: 'warn', text: t('al.uncal') });
  else if (p.calibration.tube_changed && p.mode !== 'disabled') out.push({ cls: 'warn', text: t('al.newtube') });
  else if (p.calibration.due && p.mode !== 'disabled') {
    const m = p.calibration.remind_months;
    out.push({ cls: 'warn', text: counted(m, 'al.recal1', 'al.recal', { m }) });
  }
  if (p.tube && p.tube.percent >= 100) out.push({ cls: 'warn', text: t('al.tube') });
  return out;
}

// "2026-11-12 08:00" -> "08:00" today, "tomorrow 08:00", "Wed 08:00" within
// a week, otherwise "19.11. 08:00" (calendar dates, no time zone shift;
// times in the chosen clock)
export function whenLocal(local, nowLocal) {
  if (!local) return '–';
  const [d, time] = local.split(' ');
  const hm = clock(time);
  const today = nowLocal ? nowLocal.split(' ')[0] : '';
  if (d === today) return hm;
  if (today) {
    const days = Math.round((Date.parse(d + 'T12:00:00Z') - Date.parse(today + 'T12:00:00Z')) / 86400000);
    if (days === 1) return t('day.tomorrow') + ' ' + hm;
    if (days > 1 && days < 7) return new Date(d + 'T12:00:00Z').toLocaleDateString(getLang(), { weekday: 'short', timeZone: 'UTC' }) + ' ' + hm;
  }
  const [, m, day] = d.split('-');
  return `${+day}.${+m}. ${hm}`;
}

// Pumps that are fitted (channel population in the engineering menu); the
// others are hidden everywhere
export const fittedOf = pumps => (pumps || []).filter(p => p.fitted !== false);

// Pump switcher in the pump colours; base is the link prefix ('#/pump/')
export function PumpTabs({ current, pumps, base = '#/pump/' }) {
  return html`<nav class="pump-tabs">${pumps.map(p => html`
    <a href=${base + p.pump} class=${p.pump === current ? 'on' : ''} style=${{ '--pc': pumpColor(p.pump) }}>
      <span class="badge">${p.pump}</span><span class="nm">${pumpName(p)}</span></a>`)}</nav>`;
}

// Line under the stats of the overview: the content, or "Empty" with the amount since then
export function ContainerLeft({ c }) {
  if (!isEmpty(c)) return html`<div class="mut small num">${t('ct.left', { ml: num(c.remaining_ml, 2) })}</div>`;
  const s = sinceEmpty(c);
  return html`<div class="err small num">${s ? t('ct.since.' + (c.on_empty === 'pause' ? 'pause' : 'continue'), { ml: num(s, 2) })
    : t('ct.empty')}</div>`;
}

// ---------------------------------------------------------------------------
// Container graphic: canister with liquid level in the pump colour

let clipSeq = 0;

// Liquid surface: a wave with a period of 60 units, long enough to slide one
// full period (CSS .wave) without a gap at either side of the canister
const wavePath = (y, bottom) => `M-70 ${y} q15 -5 30 0 t30 0 t30 0 t30 0 t30 0 t30 0 t30 0 t30 0 V${bottom} H-70 Z`;

// Outline of the whole canister (cap, neck and body), so a warning or error
// colour runs around the cap as well
const outlinePath = 'M47 3H73A3 3 0 0 1 76 6V15H71V24H90A16 16 0 0 1 106 40V138A16 16 0 0 1 90 154'
  + 'H30A16 16 0 0 1 14 138V40A16 16 0 0 1 30 24H49V15H44V6A3 3 0 0 1 47 3Z';

// sp: schedule status of the pump (range in days for the outline colour).
// The waves follow the shown percentage: none at "0%" (a few drops left would
// otherwise show wave crests above the bottom) and none at "100%".
export function Container({ p, sp, size = 'm', style }) {
  const c = p.container;
  const id = 'ct' + (++clipSeq);
  const pct = c.tracked ? Math.max(0, Math.min(100, c.percent || 0)) : 0;
  const top = 24, bottom = 154, h = bottom - top;
  const y = bottom - (h * pct) / 100;
  const color = pumpColor(p.pump);
  const level = !c.tracked ? 'none' : isEmpty(c) ? 'err' : daysCls(daysLeft(sp), c);
  return html`<svg class=${'canister ' + size} style=${style} viewBox="0 0 120 160" role="img"
      aria-label=${c.tracked ? num(pct, 0) + ' %' : t('ct.untracked')}>
    <defs><clipPath id=${id}><rect x="14" y="24" width="92" height="130" rx="16"/></clipPath></defs>
    <rect x="44" y="3" width="32" height="12" rx="3" class="cap"/>
    <rect x="49" y="13" width="22" height="12" class="neck"/>
    <rect x="14" y="24" width="92" height="130" rx="16" class="body"/>
    ${c.tracked && html`<g clip-path=${`url(#${id})`}>
      <rect x="0" y=${y} width="120" height=${bottom - y + 2} fill=${color} opacity=".38"/>
      ${Math.round(pct) > 0 && Math.round(pct) < 100 && ['wave back', 'wave'].map(cls => html`<path class=${cls + (p.activity !== 'idle' ? ' run' : '')}
        d=${wavePath(y, bottom)} fill=${color} opacity=${cls === 'wave' ? '.55' : '.3'}/>`)}
    </g>`}
    ${[0.25, 0.5, 0.75].map(f => html`<line x1="94" x2="104" y1=${bottom - h * f} y2=${bottom - h * f} class="tick"/>`)}
    <path d=${outlinePath} class=${'outline ' + level}/>
    <text x="60" y="96" class="pct">${c.tracked ? num(pct, 0) + '%' : '–'}</text>
  </svg>`;
}

// Today's amount with bar, range and next dose (dashboard card, container card).
// With a boost today's plan and the next dose include it (turquoise);
// boostNote: say so in a line below (else only a tooltip)
export function PumpStats({ p, sp, nowLocal, boostNote }) {
  const b = sp && sp.boost && sp.boost.active ? sp.boost : null;
  const bt = b ? b.today_ml : 0;
  const used = p.daily.used_ml, plan = (sp ? sp.planned_today_ml : 0) + bt;
  const pct = plan > 0 ? Math.min(100, (used / plan) * 100) : used > 0 ? 100 : 0;
  const d = daysLeft(sp), nx = sp && sp.next;
  const none = html`<span class="mut">${t('ov.none')}</span>`;
  return html`<div class="today">
      <div class="kv"><span class="mut">${t('ov.today')}</span>
        <b class="num">${num(used, 2)}<span class=${bt > 0 ? 'acc' : 'mut'}
          title=${bt > 0 ? t('ov.next.boost', { ml: num(bt, 2) }) : null}> / ${num(plan, 2)}</span> ml</b></div>
      <div class="bar"><i style=${{ width: pct + '%', background: pumpColor(p.pump) }}></i></div>
    </div>
    <div class="kv"><span class="mut">${t('ov.range')}</span><b class="num">${d === null ? none
      : html`<span class=${isEmpty(p.container) ? 'err' : daysCls(d, p.container)}>${daysText(d, isEmpty(p.container))}</span>`}</b></div>
    <div class="kv"><span class="mut">${t('ov.next')}</span>
      <b class="num">${nx ? html`${whenLocal(nx.local, nowLocal)} <span class="mut">·</span> <span class=${nx.boost_ml ? 'acc' : null}
        title=${nx.boost_ml ? t('ov.next.boost', { ml: num(nx.boost_ml, 2) }) : null}>${num(nx.ml, 2)} ml</span>` : none}</b></div>
    ${boostNote && b && html`<div class="small acc num nx-boost">${t('ov.boost.note', { ml: num(b.per_dose_ml, 2) })}</div>`}`;
}
