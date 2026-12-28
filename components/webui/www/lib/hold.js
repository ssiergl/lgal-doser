// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

import { useEffect, useRef, useState } from 'preact/hooks';
import { html } from 'lgal/lib/html.js';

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
