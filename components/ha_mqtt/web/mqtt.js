/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings extension in the "Home Assistant MQTT" card: connection state and test.
 */
Engine.onPage('mqtt-state', (root) => {
  const t = Engine.t;
  const state = root.querySelector('[data-field="state"]');
  const text = root.querySelector('[data-field="text"]');
  const test = root.querySelector('[data-action="test"]');
  const NAMES = {
    disabled: ['Disabled', ''], not_configured: ['Not configured', 'ebct-badge-warn'],
    connecting: ['Connecting', 'ebct-badge-info'], connected: ['Connected', 'ebct-badge-ok'],
    disconnected: ['Disconnected', 'ebct-badge-warn'], error: ['Error', 'ebct-badge-danger'],
  };

  async function refresh() {
    if (root.closest('[hidden]')) return;
    try {
      const data = await Engine.api('GET', '/api/mqtt/status');
      const [label, cls] = NAMES[data.state] || [data.state, ''];
      state.className = `badge ${cls}`;
      state.textContent = t(label);
      text.textContent = data.message ? t(data.message) : '–';
    } catch (_) {
      /* module disabled or device not reachable */
    }
  }

  test.addEventListener('click', async () => {
    test.disabled = true;
    try {
      Engine.toast(t((await Engine.api('POST', '/api/mqtt/test')).message));
    } catch (error) {
      if (error.status) Engine.toast(error.message, 'error');
    } finally {
      test.disabled = false;
      refresh();
    }
  });
  refresh();
  setInterval(refresh, 3000);
});
