// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Browser tests of the web UI (Chromium, WebKit, Firefox) against the mock of the doser: its own pages
// and what it adds to those of the core, which has tests of its own for them. Set-up, helpers and
// Playwright itself are those of the core (components/lgal_core/tests/e2e/config.js). From the
// repository root:
//   npm ci --prefix components/lgal_core/tests/e2e
//   npx --prefix components/lgal_core/tests/e2e playwright install chromium webkit firefox     (once)
//   npx --prefix components/lgal_core/tests/e2e playwright test -c tests/e2e
import { e2e } from '../../components/lgal_core/tests/e2e/config.js';

export default e2e(new URL('../../tools/mock/doser.py', import.meta.url));
