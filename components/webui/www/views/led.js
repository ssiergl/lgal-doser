// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Status LED (settings page): what the LED shows right now, what the colours
// mean, and the night mode that dims the idle light in a time window.
import { useEffect, useState } from 'preact/hooks';
import { api } from '../lib/api.js';
import { html } from '../lib/html.js';
import { add, errText, t } from '../lib/i18n.js';
import { SaveBar, Seg, useMsg } from '../lib/ui.js';

add({
  en: {
    'led.title': 'Status LED', 'led.now': 'Now', 'led.legend': 'What the colours mean',
    'led.s.critical': 'Red, fast blinking – alarm: container empty, daily limit reached, driver or clock module fault, no 24 V supply',
    'led.s.ota': 'White, fast blinking – firmware update running, pumps locked',
    'led.s.service': 'Magenta pulsing – calibration, filling or emptying the tube',
    'led.s.dosing': 'Blue pulsing – a pump is dosing',
    'led.s.setup_ap': 'White, slow pulsing – setup Wi-Fi is on',
    'led.s.warning': 'Yellow, slow blinking – warning: container almost empty (lasts fewer days than the alarm threshold, standard 4), pump tube worn, no network, no valid time or 24 V supply too low',
    'led.s.idle': 'Green – ready, connected by LAN or Wi-Fi',
    'led.s.boot': 'White fading in – starting', 'led.s.button_ap': 'White – button held 3 s', 'led.s.button_reset': 'Red – button held 10 s',
    'led.s.off': 'Off',
    'led.n.critical': 'Red blinking – alarm', 'led.n.ota': 'White blinking – update', 'led.n.service': 'Magenta – calibration / filling / emptying',
    'led.n.dosing': 'Blue – dosing', 'led.n.setup_ap': 'White pulsing – setup Wi-Fi', 'led.n.warning': 'Yellow blinking – warning',
    'led.n.idle_lan': 'Green – ready (LAN)', 'led.n.idle_wlan': 'Green – ready (Wi-Fi)', 'led.n.boot': 'White – starting',
    'led.n.button_ap': 'White – button held', 'led.n.button_reset': 'Red – button held', 'led.n.off': 'Off',
    'led.why': 'The overview shows which pump it is about.',
    'led.dimmed': 'dimmed by the night mode', 'led.dark': 'switched off by the night mode',
    'led.night': 'Night mode', 'led.night.hint': 'Dims or switches off the green ready light at night. Alarms, warnings and dosing stay fully visible.',
    'led.night.on': 'On', 'led.night.off': 'Off', 'led.from': 'From', 'led.to': 'To', 'led.bright': 'Ready light at night',
    'led.b.0': 'Off', 'led.saved': 'Status LED saved.', 'led.same': 'Start and end must differ.',
    'led.field': 'Please check: {f}',
  },
});

// LAN and Wi-Fi share the green ready light: one line in the legend
const kLegend = ['critical', 'ota', 'service', 'dosing', 'setup_ap', 'warning', 'idle'];
const kColor = {
  critical: '#ff3b30', ota: '#ffffff', service: '#e040fb', dosing: '#2f6bff', setup_ap: '#ffffff', warning: '#ffcc00',
  idle: '#22c55e', idle_lan: '#22c55e', idle_wlan: '#22c55e', boot: '#ffffff', button_ap: '#ffffff', button_reset: '#ff3b30',
  off: 'transparent',
};
const kLevels = [0, 10, 25, 50];
const fieldKey = { 'night.start': 'led.from', 'night.end': 'led.to', 'night.brightness': 'led.bright' };

const draftOf = l => ({ ...l.night });
const bodyOf = d => ({ night: { enabled: d.enabled, start: d.start, end: d.end, brightness: d.brightness } });

function Dot({ s }) {
  return html`<i class=${'led-dot' + (s === 'off' ? ' off' : '')} style=${{ '--c': kColor[s] || 'transparent' }}></i>`;
}

export function LedCard() {
  const [L, setL] = useState(null);
  const [d, setDraft] = useState(null);
  const [busy, setBusy] = useState(false);
  const msg = useMsg();
  const take = (j, reset) => { setL(j); if (reset) setDraft(draftOf(j)); };
  useEffect(() => {
    let first = true;
    const get = () => api('GET', 'api/v1/system/led').then(j => { take(j, first); first = false; })
      .catch(e => { if (first) setL({ error: e }); });
    get();
    const id = setInterval(get, 5000);
    return () => clearInterval(id);
  }, []);

  const head = html`<h2>${t('led.title')}</h2>`;
  if (!L) return html`<section class="card">${head}<p class="mut">…</p></section>`;
  if (L.error) return html`<section class="card">${head}<p class="msg err">${errText(L.error)}</p></section>`;

  const set = patch => setDraft(prev => ({ ...prev, ...patch }));
  const dirty = JSON.stringify(bodyOf(d)) !== JSON.stringify(bodyOf(draftOf(L)));
  const idle = L.shown === 'idle_lan' || L.shown === 'idle_wlan';
  const dim = idle && L.idle_brightness < 100 ? (L.idle_brightness === 0 ? t('led.dark') : t('led.dimmed')) : '';
  const levels = kLevels.includes(d.brightness) ? kLevels : [...kLevels, d.brightness].sort((a, b) => a - b);
  const submit = e => {
    e.preventDefault();
    if (d.enabled && d.start === d.end) { msg.err(t('led.same')); return; }
    setBusy(true);
    api('PUT', 'api/v1/system/led', bodyOf(d))
      .then(j => { take(j, true); msg.ok(t('led.saved')); })
      .catch(e => {
        const f = e.code === 'invalid_param' && e.body && e.body.error && e.body.error.field;
        msg.err(f && fieldKey[f] ? t('led.field', { f: t(fieldKey[f]) }) : errText(e));
      })
      .finally(() => setBusy(false));
  };

  return html`<form class="card" novalidate onSubmit=${submit}>
    ${head}
    <p class="led-now"><${Dot} s=${L.shown}/><span><span class="mut">${t('led.now')}:</span> ${t('led.n.' + L.shown)}${dim && html` <span class="mut">(${dim})</span>`}
      ${(L.shown === 'critical' || L.shown === 'warning') && html`<br/><span class="small mut">${t('led.why')}</span>`}</span></p>
    <details class="led-legend"><summary class="small">${t('led.legend')}</summary>
      <ul>${kLegend.map(s => html`<li><${Dot} s=${s}/><span class="small">${t('led.s.' + s)}</span></li>`)}</ul>
    </details>
    <div class="field"><span class="lbl">${t('led.night')}</span>
      <${Seg} value=${d.enabled} onChange=${v => set({ enabled: v })} options=${[[false, t('led.night.off')], [true, t('led.night.on')]]}/>
      <p class="small mut">${t('led.night.hint')}</p></div>
    ${d.enabled && html`<div class="row led-times">
        <label class="field">${t('led.from')}<input type="time" step="60" value=${d.start} onInput=${e => set({ start: e.target.value })}/></label>
        <label class="field">${t('led.to')}<input type="time" step="60" value=${d.end} onInput=${e => set({ end: e.target.value })}/></label>
      </div>
      <div class="field"><span class="lbl">${t('led.bright')}</span>
        <${Seg} value=${d.brightness} onChange=${v => set({ brightness: v })}
          options=${levels.map(b => [b, b === 0 ? t('led.b.0') : b + ' %'])}/></div>`}
    <${SaveBar} busy=${busy} dirty=${dirty} onDiscard=${() => { setDraft(draftOf(L)); msg.clear(); }}/>
    ${msg.node}
  </form>`;
}
