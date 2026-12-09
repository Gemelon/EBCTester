/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings card "SD database": starts the SQLite integrity check and shows
 * its progress in a modal dialog. The dialog opens in every browser that has
 * the settings page open while a check runs, and stays open until the check
 * has finished and the user closes it.
 */
Engine.onPage('db-check', (root) => {
  const t = Engine.t;
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const dialog = $('dialog');
  const STATES = {
    none: ['Not checked yet', ''],
    running: ['Running', 'ebct-badge-info'],
    ok: ['OK', 'ebct-badge-ok'],
    damaged: ['Problems found', 'ebct-badge-danger'],
    cancelled: ['Cancelled', 'ebct-badge-warn'],
    failed: ['Failed', 'ebct-badge-danger'],
  };
  let timer = 0;
  let starting = false;
  let cancelling = false;
  let running = false;

  const duration = (seconds) => {
    const s = Math.max(0, Math.round(seconds));
    const h = Math.floor(s / 3600);
    const m = Math.floor((s % 3600) / 60);
    const rest = String(s % 60).padStart(2, '0');
    return h > 0 ? `${h}:${String(m).padStart(2, '0')}:${rest}` : `${m}:${rest}`;
  };
  const formatTime = (epoch) => (epoch > 0 ? new Date(epoch * 1000).toLocaleString() : '–');
  const formatSize = (bytes) => (bytes >= 1048576
    ? `${(bytes / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(bytes / 1024))} KB`);

  function resultText(s) {
    if (s.state === 'damaged') return t('{p0} problems found: {p1}', { p0: s.problems, p1: s.message });
    return s.message ? t(s.message) : '';
  }

  /* Escape must not close the dialog while the check runs. */
  dialog.addEventListener('cancel', (event) => {
    if (running) event.preventDefault();
  });

  function render(s) {
    const [label, cls] = STATES[s.state] || STATES.none;
    const nowRunning = s.state === 'running';
    $('badge').className = `badge ${cls}`;
    $('badge').textContent = t(label);
    $('result').textContent = nowRunning ? '' : resultText(s);
    $('last').textContent = s.finishedAt > 0
      ? t('{p0} (duration {p1})', { p0: formatTime(s.finishedAt), p1: duration(s.elapsedS) }) : '–';
    $('size').textContent = s.databaseSize > 0 ? formatSize(s.databaseSize) : '–';
    button('start').disabled = nowRunning || starting || !s.canStart;
    $('reason').textContent = !nowRunning && !s.canStart && s.blockedReason ? t(s.blockedReason) : '';

    if (nowRunning) {
      if (!dialog.open) dialog.showModal();
      $('progress').value = s.percent;
      let text = t('{p0} % · {p1} elapsed', { p0: s.percent, p1: duration(s.elapsedS) });
      if (s.percent >= 3 && s.percent < 99) {
        text += ` · ${t('about {p0} remaining', { p0: duration((s.elapsedS * (100 - s.percent)) / s.percent) })}`;
      }
      $('progress-text').textContent = cancelling ? t('Cancelling …') : text;
      $('dialog-result').textContent = '';
      $('dialog-hint').hidden = false;
    } else if (running && dialog.open) {
      /* Just finished: keep the dialog open with the result. */
      cancelling = false;
      if (s.state === 'ok' || s.state === 'damaged') $('progress').value = 100;
      $('progress-text').textContent = t('Finished after {p0}', { p0: duration(s.elapsedS) });
      $('dialog-result').textContent = resultText(s);
      $('dialog-result').className = s.state === 'ok' ? '' : 'message';
      $('dialog-hint').hidden = true;
    }
    running = nowRunning;
    button('cancel').hidden = !nowRunning;
    button('cancel').disabled = cancelling;
    button('close').hidden = nowRunning;
    clearTimeout(timer);
    timer = setTimeout(refresh, nowRunning || dialog.open ? 1000 : 5000);
  }

  async function refresh() {
    clearTimeout(timer);
    if (root.closest('[hidden]') && !dialog.open) {
      timer = setTimeout(refresh, 5000);
      return;
    }
    try {
      render(await Engine.api('GET', '/api/tester/db-check'));
    } catch (_) {
      timer = setTimeout(refresh, running ? 2000 : 5000);
    }
  }

  button('start').addEventListener('click', async () => {
    if (!confirm(t('Check the SD database now? Depending on its size this takes several minutes. Tests, recording, updates, file transfers and MariaDB backups are blocked during the check.'))) return;
    starting = true;
    button('start').disabled = true;
    try {
      await Engine.api('POST', '/api/tester/db-check', { action: 'start' });
      $('progress').value = 0;
      $('progress-text').textContent = t('Starting …');
      $('dialog-result').textContent = '';
      running = true;
      if (!dialog.open) dialog.showModal();
    } catch (error) {
      if (error.status) Engine.toast(error.message, 'error');
    } finally {
      starting = false;
      refresh();
    }
  });

  button('cancel').addEventListener('click', async () => {
    if (!confirm(t('Cancel the database check?'))) return;
    cancelling = true;
    button('cancel').disabled = true;
    try {
      await Engine.api('POST', '/api/tester/db-check', { action: 'cancel' });
    } catch (error) {
      cancelling = false;
      if (error.status) Engine.toast(error.message, 'error');
    }
    refresh();
  });

  button('close').addEventListener('click', () => {
    dialog.close();
    refresh();
  });

  refresh();
});
