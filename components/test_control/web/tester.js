/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings extension in the "EBC tester" card: tester model selection.
 * The bridge mode and averaging are generated engine settings above it.
 */
Engine.onPage('tester-settings', (root) => {
  const t = Engine.t;
  const select = root.querySelector('select[name="model"]');
  const save = root.querySelector('[data-action="save-model"]');
  const error = root.querySelector('[data-field="error"]');
  const result = root.querySelector('[data-field="result"]');
  let loaded = false;
  let busy = false;
  let latest = null;

  function controls() {
    const locked = busy || !latest || latest.controlsBusy || latest.recorder?.active;
    select.disabled = Boolean(locked);
    save.disabled = Boolean(locked);
  }

  async function refresh() {
    if (root.closest('[hidden]')) return;
    try {
      latest = await Engine.api('GET', '/api/tester/status');
      if (!loaded) {
        select.value = latest.link?.hasModel ? String(latest.link.model) : '';
        loaded = true;
      }
      error.textContent = latest.link?.error ? t(latest.link.error) : '';
    } catch (_) {
      latest = null;
    }
    controls();
  }

  save.addEventListener('click', async () => {
    if (!select.value) {
      result.textContent = t('Select a tester');
      return;
    }
    busy = true;
    controls();
    try {
      result.textContent = t((await Engine.api('POST', '/api/tester/model', { model: Number(select.value) })).message);
      loaded = false;
    } catch (err) {
      if (err.status) Engine.toast(err.message, 'error');
    } finally {
      busy = false;
      refresh();
    }
  });

  refresh();
  setInterval(refresh, 3000);
});
