/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings extension in the "MariaDB backup" card: state, manual transfer
 * and the one-time schema setup. Server settings are the engine settings above.
 */
Engine.onPage('mariadb-state', (root) => {
  const t = Engine.t;
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const migration = root.querySelector('[data-form="migration"]');
  const STATES = {
    idle: ['Ready', ''], testing: ['Testing', 'ebct-badge-info'], syncing: ['Synchronizing', 'ebct-badge-info'],
    ok: ['OK', 'ebct-badge-ok'], error: ['Error', 'ebct-badge-danger'],
  };
  let timer = 0;

  const formatTime = (epoch) => (epoch > 0 ? new Date(epoch * 1000).toLocaleString() : '–');

  function render(status) {
    const [label, cls] = STATES[status.state] || STATES.idle;
    $('state').className = `badge ${cls}`;
    $('state').textContent = t(label);
    let note = status.message ? t(status.message) : '';
    if (!status.networkConnected) note = note ? t('{p0} (no Wi-Fi)', { p0: note }) : t('Wi-Fi not connected');
    if (!status.databaseReady) note = t('{p0} (SD database not ready)', { p0: note });
    $('status-text').textContent = note;
    $('schema').hidden = !['needsMigration', 'incompatible'].includes(status.schemaState);
    $('schema-message').textContent = status.schemaMessage ? t(status.schemaMessage) : '';
    $('last-success').textContent = formatTime(status.lastSuccess);
    $('last-result').textContent = status.lastAttempt > 0 || status.lastSuccess > 0
      ? t('{p0} test runs, {p1} measurements', { p0: status.lastRuns, p1: status.lastMeasurements }) +
        (status.pendingRuns ? t(', {p0} pending', { p0: status.pendingRuns }) : '')
      : '–';
    $('server').textContent = status.serverVersion ? `MariaDB ${status.serverVersion}` : '–';
    button('migrate-open').disabled = status.busy;
    button('decline').disabled = status.busy;
    const automatic = Boolean(status.settings?.enabled);
    const blocked = status.busy || status.schemaState === 'disabled' || automatic;
    for (const action of ['test', 'sync', 'full-sync']) button(action).disabled = blocked;
    $('manual-hint').hidden = !automatic;
    clearTimeout(timer);
    timer = setTimeout(refresh, status.busy ? 1500 : 5000);
  }

  async function refresh() {
    if (root.closest('[hidden]')) {
      timer = setTimeout(refresh, 5000);
      return;
    }
    try {
      render(await Engine.api('GET', '/api/mariadb/status'));
    } catch (_) {
      timer = setTimeout(refresh, 5000);
    }
  }

  async function post(url, body, confirmText) {
    if (confirmText && !confirm(t(confirmText))) return;
    try {
      Engine.toast(t((await Engine.api('POST', url, body)).message));
    } catch (error) {
      if (error.status) Engine.toast(error.message, 'error');
    }
    refresh();
  }

  button('test').addEventListener('click', () => post('/api/mariadb/test'));
  button('sync').addEventListener('click', () => post('/api/mariadb/sync'));
  button('full-sync').addEventListener('click', () => post('/api/mariadb/full-sync', undefined,
    'Send all local test runs to MariaDB again? Existing measurements will not be duplicated.'));
  button('decline').addEventListener('click', () => post('/api/mariadb/decline-migration', undefined,
    'Disable MariaDB backups because the database migration was declined?'));
  button('migrate-open').addEventListener('click', () => $('dialog').showModal());
  button('migrate-cancel').addEventListener('click', () => $('dialog').close());
  migration.addEventListener('submit', async (event) => {
    event.preventDefault();
    const body = { user: migration.elements.user.value.trim(), password: migration.elements.password.value };
    migration.elements.password.value = '';
    $('dialog').close();
    await post('/api/mariadb/migrate', body);
  });
  refresh();
});
