// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Screenshots of the web UI for the README and the user guides (docs/images/<language>/), taken
// from the mock in its demo state (MOCK_DEMO=1: five pumps set up, no faults). Not part of the tests:
// run it by hand after a visible change of the UI and check the pictures before committing them.
// From the repository root (set-up as in playwright.config.js):
//   npx --prefix components/lgal_core/tests/e2e playwright test -c tests/e2e/screenshots.config.js
import { e2e } from '../../components/lgal_core/tests/e2e/config.js';

const { projects, ...base } = e2e(new URL('../../tools/mock/doser.py', import.meta.url));
// Desktop Chrome and Pixel 7
export const [desktop, phone] = projects.map(p => p.use);

export default {
  ...base,
  testDir: './screenshots',
  testMatch: '*.shots.js',
  workers: 2,  // one per language
  timeout: 240_000,
  outputDir: 'results-screenshots',
  use: { ...base.use, ...desktop, reducedMotion: 'reduce' },
};
