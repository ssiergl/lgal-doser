// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Web UI of the doser: its pages in the frame of the core (lgal/app.js).
//   #/, #/pump/3 (#/schedule/3 opens the pump too), #/history[/3]
import { startApp } from 'lgal/app.js';
import { html } from 'lgal/lib/html.js';
import { add } from 'lgal/lib/i18n.js';
import './lib/data.js';
import './lib/texts.js';
import { Dashboard } from './views/dashboard.js';
import { HistoryView } from './views/history.js';
import { LocksCard } from './views/locks.js';
import { PumpView } from './views/pump.js';
import { ServiceView } from './views/service.js';

add({ en: { 'nav.history': 'History' } });

startApp({
  name: 'LGAL Doser',
  pages: {
    home: { icon: 'M4 4h7v7H4zM13 4h7v4h-7zM13 10h7v10h-7zM4 13h7v7H4z', view: () => html`<${Dashboard}/>` },
    history: { icon: 'M4 20h16M7 20v-6M12 20V6M17 20v-9', view: arg => html`<${HistoryView} pump=${+arg || 0}/>` },
    pump: { nav: 'home', view: arg => html`<${PumpView} pump=${+arg}/>` },
    schedule: { nav: 'home', view: arg => html`<${PumpView} pump=${+arg || 1}/>` },  // old links
  },
  settings: ({ pro }) => pro && html`<${LocksCard}/>`,
  topics: {
    state: ['state', 'pump/1…5/state', 'event', 'update'],
    control: ['pump/1…5/dose/set', 'pump/1…5/amount/set', 'pump/1…5/schedule/set', 'pump/1…5/stop/set', 'update/set'],
  },
  busy: s => !!(s.pumps && s.pumps.some(p => p.activity !== 'idle')),
  engineering: ServiceView,
});
