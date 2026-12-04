// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Small shared UI pieces: messages, decimal input, segmented control, switch,
// save bar, hold button, confirmation dialog.
import { useEffect, useLayoutEffect, useRef, useState } from 'preact/hooks';
import { html } from './html.js';
import { hub } from './hub.js';
import { add, errText, t } from './i18n.js';
import { Ic } from './pumps.js';

add({
  en: { 'ui.save': 'Save', 'ui.discard': 'Discard', 'ui.unsaved': 'Unsaved changes', 'ui.ok': 'Confirm', 'ui.cancel': 'Cancel' },
});

// Decimal text ("2,5" or "2.5") -> number, NaN if invalid
export function parseNum(s) {
  const v = String(s ?? '').trim().replace(',', '.');
  return /^\d+(\.\d+)?$/.test(v) ? Number(v) : NaN;
}

// Fills a form's draft again when the data behind it changes (loaded, saved). It runs right after
// the render, before the browser handles the next key press; a plain effect runs only after the
// page is drawn, on a slow phone after the first key press, and would throw that input away. Not on
// the first render: the form fills its draft in useState already.
export function useChange(fn, deps) {
  const first = useRef(true);
  useLayoutEffect(() => {
    if (first.current) { first.current = false; return; }
    fn();
  }, deps);
}

// Draft of a form whose data other forms reload as well (one card saves, the shared data comes
// again): a field takes the new value unless the user changed it and the device did not, so typing
// in one card survives saving another one, while a card's own save takes the stored values.
export function useDraft(base, deps) {
  const [d, setD] = useState(base);
  const prev = useRef(base);
  useChange(() => {
    const old = prev.current;
    prev.current = base;
    setD(o => {
      const n = { ...base };
      for (const k in n) if (k in o && o[k] !== old[k] && base[k] === old[k]) n[k] = o[k];
      return n;
    });
  }, deps);
  return [d, setD];
}

// Message line under a form: {ok, text} or an error
export function useMsg() {
  const [m, set] = useState(null);
  return {
    node: m ? html`<div class=${'msg ' + (m.ok ? 'ok' : 'err')} role="status">${m.text}</div>` : null,
    ok: text => set({ ok: true, text }),
    err: e => set({ ok: false, text: typeof e === 'string' ? e : errText(e) }),
    clear: () => set(null),
  };
}

export function Seg({ value, options, onChange, disabled }) {
  return html`<div class="seg" role="radiogroup">${options.map(([v, label]) => html`
    <button type="button" role="radio" aria-checked=${value === v} class=${value === v ? 'on' : ''}
      disabled=${disabled} onClick=${() => onChange(v)}>${label}</button>`)}</div>`;
}

// Language picker: a pill with the flag that opens a list of all languages.
// Flags and styles come from /flags.js (shared with the device pages);
// without it the picker shows the names only. options = [[code, name], …]
const flagOf = l => (window.lgalFlags && window.lgalFlags[l]
  ? html`<span class="flag" dangerouslySetInnerHTML=${{ __html: window.lgalFlags[l] }}/>` : null);
export function LangPicker({ value, options, onChange, left = false }) {
  const [open, setOpen] = useState(false);
  const box = useRef(null);
  useEffect(() => {
    if (window.lgalLangCss && !document.getElementById('lgp-css')) {
      const st = document.createElement('style');
      st.id = 'lgp-css';
      st.textContent = window.lgalLangCss;
      document.head.appendChild(st);
    }
  }, []);
  useEffect(() => {
    if (!open) return undefined;
    const sel = box.current.querySelector('[aria-selected=true]');
    if (sel) sel.focus();
    const away = e => { if (!box.current.contains(e.target)) setOpen(false); };
    document.addEventListener('click', away);
    return () => document.removeEventListener('click', away);
  }, [open]);
  const key = e => {
    if (e.key === 'Escape' && open) { setOpen(false); box.current.firstElementChild.focus(); }
    if ((e.key === 'ArrowDown' || e.key === 'ArrowUp') && open) {
      e.preventDefault();
      const items = [...box.current.querySelectorAll('.lgp-list button')], i = items.indexOf(document.activeElement);
      items[(i + (e.key === 'ArrowDown' ? 1 : items.length - 1)) % items.length].focus();
    }
  };
  const pick = l => { setOpen(false); box.current.firstElementChild.focus(); if (l !== value) onChange(l); };
  const name = (options.find(([c]) => c === value) || [value, value])[1];
  return html`<div class=${'lgp' + (left ? ' left' : '')} ref=${box} onKeyDown=${key}>
    <button type="button" class="lgp-btn" aria-haspopup="listbox" aria-expanded=${open} onClick=${() => setOpen(!open)}>
      ${flagOf(value)}<span>${name}</span>
      <svg class="chev" viewBox="0 0 12 8" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M1 1.5l5 5 5-5"/></svg>
    </button>
    <div class="lgp-list" role="listbox" hidden=${!open}>
      ${options.map(([c, n]) => html`<button type="button" role="option" lang=${c} aria-selected=${c === value} onClick=${() => pick(c)}>${flagOf(c)}<span>${n}</span></button>`)}
    </div>
  </div>`;
}

// On/off switch with its label on the left (a checkbox with role=switch)
export function Toggle({ checked, onChange, disabled, children }) {
  return html`<label class=${'switch' + (disabled ? ' off' : '')}><span class="sw-l">${children}</span>
    <input type="checkbox" role="switch" checked=${checked} disabled=${disabled} onChange=${e => onChange(e.target.checked)}/></label>`;
}

// Decimal input with unit; value is the text. Without a <label for=id> give it a label.
export function Amount({ value, onInput, unit = 'ml', id, placeholder, label }) {
  return html`<div class="amount"><input id=${id} type="text" inputmode="decimal" autocomplete="off"
    aria-label=${label} value=${value} placeholder=${placeholder} onInput=${e => onInput(e.target.value)}/><span>${unit}</span></div>`;
}

// Save / discard row at the end of a settings form (type=submit saves)
export function SaveBar({ busy, dirty, onDiscard }) {
  return html`<div class="row savebar">
    <button type="submit" disabled=${busy || !dirty}>${t('ui.save')}</button>
    <button type="button" class="sec" disabled=${busy || !dirty} onClick=${onDiscard}>${t('ui.discard')}</button>
    ${dirty && html`<span class="chip warn">${t('ui.unsaved')}</span>`}
  </div>`;
}

// Hold-to-run button: onStart once on press, onBeat every `every` ms while
// held, onStop on release / cancel / unmount. onStart may return a promise;
// a rejection ends the hold.
export function HoldButton({ label, activeLabel, onStart, onBeat, onStop, every = 150, disabled, cls = '' }) {
  const [held, setHeld] = useState(false);
  const st = useRef({ held: false, timer: null, started: false });
  const stop = () => {
    const s = st.current;
    if (!s.held) return;
    s.held = false;
    clearInterval(s.timer);
    s.timer = null;
    setHeld(false);
    if (s.started) onStop();
    s.started = false;
  };
  const start = e => {
    e.preventDefault();
    const s = st.current;
    if (s.held || disabled) return;
    try { e.currentTarget.setPointerCapture(e.pointerId); } catch (x) { /* synthetic event */ }
    s.held = true;
    setHeld(true);
    Promise.resolve(onStart()).then(() => {
      if (!s.held) { onStop(); return; }  // released before the start was confirmed
      s.started = true;
      s.timer = setInterval(() => Promise.resolve(onBeat()).catch(stop), every);
    }).catch(() => { s.held = false; setHeld(false); });
  };
  useEffect(() => stop, []);
  const key = e => { if ((e.key === ' ' || e.key === 'Enter') && !e.repeat) start(e); };
  const keyUp = e => { if (e.key === ' ' || e.key === 'Enter') stop(); };
  return html`<button type="button" class=${'hold ' + cls + (held ? ' held' : '')} disabled=${disabled}
    onPointerDown=${start} onPointerUp=${stop} onPointerCancel=${stop} onLostPointerCapture=${stop}
    onKeyDown=${key} onKeyUp=${keyUp} onBlur=${stop} onContextMenu=${e => e.preventDefault()}>
    ${held ? activeLabel : label}</button>`;
}

// Confirmation dialog in place of window.confirm(): ask(text, {ok, danger,
// title, warn, points}) resolves true or false. Optional: a title, the text
// as a highlighted warning, and a list of points below it. <DialogHost/>
// renders it once for the whole app.
const dialogs = hub();
let asking = null;   // {text, ok, danger, title, warn, points, alt, cancel, resolve}

// alt: label of a third choice between "cancel" and ok; the promise then gives 'alt'.
// cancel: own label of the "cancel" button (it still answers false)
export function ask(text, { ok, danger = false, title = '', warn = false, points = null, alt = '', cancel = '' } = {}) {
  if (asking) asking.resolve(false);
  return new Promise(resolve => { asking = { text, ok, danger, title, warn, points, alt, cancel, resolve }; dialogs.emit(); });
}

function answer(v) {
  if (!asking) return;
  const r = asking.resolve;
  asking = null;
  dialogs.emit();
  r(v);
}

export function DialogHost() {
  dialogs.use();
  const first = useRef(null);
  const a = asking;
  // A layout effect: the focus is back on the opener when the answer's handlers run. A
  // plain effect gives it back after the next paint, or on the next render of the page,
  // after what the handlers focused (the boost card after "Adjust…").
  useLayoutEffect(() => {
    if (!a) return undefined;
    const back = document.activeElement;
    if (first.current) first.current.focus();
    const esc = e => { if (e.key === 'Escape') answer(false); };
    addEventListener('keydown', esc);
    return () => { removeEventListener('keydown', esc); if (back && back.focus) back.focus(); };
  }, [a]);
  if (!a) return null;
  // a dangerous action starts focused on "cancel", so Enter cannot trigger it by accident
  return html`<div class="overlay" onClick=${e => { if (e.target === e.currentTarget) answer(false); }}>
    <section class=${'card dialog ask' + (a.alt ? ' ask3' : '')} role="alertdialog" aria-modal="true" aria-describedby="ask-text"
      aria-labelledby=${a.title ? 'ask-title' : null}>
      ${a.title && html`<h2 id="ask-title">${a.title}</h2>`}
      <p id="ask-text" class=${a.warn ? 'ask-warn' : ''}>${a.warn && html`<${Ic} n="warn"/>`}<span>${a.text}</span></p>
      ${a.points && html`<ul class="ask-points">${a.points.map(x => html`<li>${x}</li>`)}</ul>`}
      <div class="row end">
        <button type="button" class="sec" ref=${a.danger ? first : null} onClick=${() => answer(false)}>${a.cancel || t('ui.cancel')}</button>
        ${a.alt && html`<button type="button" class="sec" onClick=${() => answer('alt')}>${a.alt}</button>`}
        <button type="button" class=${a.danger ? 'danger' : ''} ref=${a.danger ? null : first} onClick=${() => answer(true)}>${a.ok || t('ui.ok')}</button>
      </div>
    </section>
  </div>`;
}
