// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Data of the pumps for all views, in the store of the core (lgal/lib/store.js). Full data by REST,
// live values merged in from the WebSocket status push.
//   pumps  GET /api/v1/pumps            every 10 s (1 s without WebSocket), array of 5
//   sched  GET /api/v1/schedule/status  every 30 s and after a run ends
import { liveOpen, onLive } from 'lgal/lib/api.js';
import { addData, emit, state } from 'lgal/lib/store.js';

export const reloadPumps = addData('pumps', 'api/v1/pumps', () => (liveOpen() ? 10000 : 1000), j => j.pumps);
export const reloadSched = addData('sched', 'api/v1/schedule/status', 30000);

// Live values of the status push into the full pump objects
onLive('status', m => {
  if (!state.pumps || !m.pumps) return;
  let ended = false;
  for (const l of m.pumps) {
    const p = state.pumps[l.pump - 1];
    if (!p) continue;
    if (p.activity !== 'idle' && l.activity === 'idle') ended = true;
    Object.assign(p, {
      activity: l.activity, phase: l.phase, trigger: l.trigger, target_ml: l.target_ml,
      done_ml: l.done_ml, rpm: l.rpm, prime_s: l.prime_s,
    });
    p.container.remaining_ml = l.remaining_ml;
    if (l.percent !== undefined) p.container.percent = l.percent;
    p.daily.used_ml = l.used_today_ml;
    if (l.last) p.last = { ...p.last, fault: undefined, ...l.last };  // the cause of an older fault does not stay
  }
  emit();
  if (ended) { reloadPumps(); reloadSched(); }
});
