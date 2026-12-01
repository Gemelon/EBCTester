/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Top bar on every page: EBCTester logo, tester model, and a flash of the
 * dot in the top bar for every valid frame from the tester.
 */
Engine.onPage('tester-header', (root) => {
  'use strict';
  const { api, t } = Engine;
  const model = root.querySelector('.ebct-header-model');
  let lastFrames = null;
  let busy = false;

  Engine.setLogo('/ui/ebct/icon.png', 'EBCTester');

  async function poll() {
    if (busy || document.hidden) return;
    busy = true;
    try {
      const s = await api('GET', '/api/tester/header');
      model.textContent = s.model;
      model.hidden = !s.model;
      model.classList.toggle('offline', !s.connected);
      model.title = s.connected ? t('Tester connected') : t('Tester not connected');
      if (lastFrames !== null && s.framesOk > lastFrames) Engine.activity();
      lastFrames = s.framesOk;
    } catch (_) {
      /* the engine shows the connection state */
    } finally {
      busy = false;
    }
  }

  poll();
  setInterval(poll, 1000);
});
