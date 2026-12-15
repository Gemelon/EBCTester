/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Test run management: filter, rename and delete recorded runs on the SD card.
 * Several runs of the current page can be selected and deleted in one go.
 */
Engine.onPage('test-runs', (root) => {
  const t = Engine.t;
  const el = Engine.el;
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const filter = root.querySelector('[data-form="filter"]');
  const nameForm = root.querySelector('[data-form="name"]');
  const STATUS = { RUNNING: 'Running', COMPLETED: 'Completed', STOPPED: 'Stopped', INTERRUPTED: 'Interrupted', ERROR: 'Error' };
  let page = 0;
  let catalog = { runs: [], batteries: [], total: 0, pageSize: 50 };
  const selectedIds = new Set();
  let note = '';
  let busy = false;
  let renameRun = null;

  /* Select-all checkbox in the first header cell. */
  const allBox = el('input', { type: 'checkbox', 'aria-label': t('Select all test runs on this page') });
  allBox.title = t('Select all test runs on this page');
  root.querySelector('thead th').replaceChildren(allBox);

  const stateLabel = (run) => t(STATUS[run.status] || run.status);
  const dateLabel = (text) => {
    const ms = Date.parse(`${String(text).replace(' ', 'T')}Z`);
    return Number.isFinite(ms) ? new Date(ms).toLocaleString() : '–';
  };
  const nameLabel = (run) => run.name ||
    `${dateLabel(run.started)} · ${run.battery || '?'} · ${run.plan || t('no plan')} · ${stateLabel(run)}`;
  const deletable = (run) => run.status !== 'RUNNING' && run.protected !== true;
  const selectedRuns = () => catalog.runs.filter((run) => selectedIds.has(run.id));

  function show(text, error = false) {
    const box = $('message');
    box.hidden = !text;
    box.className = `ebct-alert ${error ? 'danger' : 'info'}`;
    box.textContent = text || '';
  }
  const message = (text, error = false) => show(text ? t(text) : '', error);

  function clearSelection() {
    selectedIds.clear();
    note = '';
  }

  function buttons() {
    const runs = selectedRuns();
    const candidates = catalog.runs.filter(deletable);
    button('rename').disabled = busy || runs.length !== 1;
    button('delete').disabled = busy || runs.length === 0;
    $('selection').textContent = note ||
      (runs.length === 1 ? nameLabel(runs[0]) : runs.length > 1 ? t('{p0} test runs selected', { p0: runs.length }) : '');
    allBox.disabled = busy || candidates.length === 0;
    allBox.checked = candidates.length > 0 && runs.length === candidates.length;
    allBox.indeterminate = runs.length > 0 && runs.length < candidates.length;
    button('previous').disabled = busy || page === 0;
    button('next').disabled = busy || (page + 1) * catalog.pageSize >= catalog.total;
    for (const action of ['apply', 'refresh', 'reset']) button(action).disabled = busy;
    for (const box of root.querySelectorAll('tbody input[type="checkbox"]')) {
      box.disabled = busy || box.dataset.locked === '1';
    }
  }

  function toggle(run, on) {
    note = '';
    if (on) selectedIds.add(run.id); else selectedIds.delete(run.id);
    render();
  }

  function render() {
    const batterySelect = filter.elements.battery;
    const battery = batterySelect.value;
    batterySelect.replaceChildren(new Option(t('All'), ''),
      ...catalog.batteries.map((item) => new Option(item.label, String(item.id))));
    batterySelect.value = battery;
    /* Keep only selections that are still on this page and still deletable. */
    for (const id of [...selectedIds]) {
      const run = catalog.runs.find((item) => item.id === id);
      if (!run || !deletable(run)) selectedIds.delete(id);
    }
    const rows = catalog.runs.map((run) => {
      const box = el('input', { type: 'checkbox', name: 'run', 'aria-label': nameLabel(run) });
      box.checked = selectedIds.has(run.id);
      if (!deletable(run)) {
        box.dataset.locked = '1';
        box.title = t('Running test runs cannot be renamed or deleted.');
      }
      const row = el('tr', { class: selectedIds.has(run.id) ? 'selected' : '' }, el('td', null, box),
        el('td', { text: nameLabel(run) }), el('td', { text: run.battery || '–' }),
        el('td', { text: dateLabel(run.started) }), el('td', { text: run.plan || t('no plan') }),
        el('td', { text: stateLabel(run) }));
      row.style.cursor = 'pointer';
      row.addEventListener('click', (event) => {
        if (busy) return;
        if (!deletable(run)) {
          event.preventDefault();
          note = t('Running test runs cannot be renamed or deleted.');
          buttons();
          return;
        }
        toggle(run, event.target === box ? box.checked : !selectedIds.has(run.id));
      });
      return row;
    });
    if (!rows.length) rows.push(el('tr', null, el('td', { colspan: 6, class: 'muted', text: t('No test runs match these filters.') })));
    $('rows').replaceChildren(...rows);
    $('page').textContent = t('Page {p0} of {p1} ({p2} runs)', {
      p0: page + 1, p1: Math.max(1, Math.ceil(catalog.total / catalog.pageSize)), p2: catalog.total,
    });
    buttons();
  }

  allBox.addEventListener('change', () => {
    if (busy) return;
    note = '';
    const all = allBox.checked;
    selectedIds.clear();
    if (all) for (const run of catalog.runs.filter(deletable)) selectedIds.add(run.id);
    render();
  });

  function boundary(value, after) {
    if (!value) return '';
    const date = new Date(`${value}T00:00:00`);
    if (after) date.setDate(date.getDate() + 1);
    return date.toISOString().slice(0, 19).replace('T', ' ');
  }

  async function load() {
    if (busy) return;
    const from = filter.elements.from.value;
    const to = filter.elements.to.value;
    if (from && to && from > to) {
      message('The start date must not be after the end date.', true);
      return;
    }
    const search = filter.elements.search.value.trim();
    if (new TextEncoder().encode(search).length > 100) {
      message('Search text must contain at most 100 UTF-8 bytes.', true);
      return;
    }
    busy = true;
    buttons();
    try {
      const query = new URLSearchParams({
        page: String(page), battery: filter.elements.battery.value, status: filter.elements.status.value,
        from: boundary(from, false), until: boundary(to, true), search,
      });
      catalog = await Engine.api('GET', `/api/test-runs?${query}`);
      if (page > 0 && page * catalog.pageSize >= catalog.total) {
        page = Math.max(0, Math.ceil(catalog.total / catalog.pageSize) - 1);
        query.set('page', String(page));
        catalog = await Engine.api('GET', `/api/test-runs?${query}`);
      }
      render();
    } catch (error) {
      catalog = { runs: [], batteries: [], total: 0, pageSize: 50 };
      clearSelection();
      $('rows').replaceChildren();
      show(error.message, true);
    } finally {
      busy = false;
      buttons();
    }
  }

  const pause = (ms) => new Promise((resolve) => { setTimeout(resolve, ms); });

  /* The device deletes in the background, in small chunks, so the web UI
   * stays usable. The page starts the job and polls its progress. */
  async function deleteRuns(runs) {
    if (busy || !runs.length) return;
    busy = true;
    buttons();
    try {
      await Engine.api('POST', '/api/test-runs/delete', { ids: runs.map((run) => run.id) });
    } catch (error) {
      if (error.status !== 409) { /* 409: a deletion is already running – follow it */
        busy = false;
        show(error.message, true);
        buttons();
        return;
      }
    }
    clearSelection();
    await watch();
  }

  function report(status) {
    const deleted = status.deleted || [];
    if (status.error) {
      show(t('{p0} of {p1} test runs deleted. Stopped: {p2}', { p0: deleted.length, p1: status.total, p2: t(status.error) }), true);
    } else if (status.skipped) {
      show(t('{p0} test runs deleted. {p1} running test runs were skipped.', { p0: deleted.length, p1: status.skipped }));
    } else if (deleted.length === 1) {
      message('Test run deleted from the SD card. Existing MariaDB backups are unchanged.');
    } else {
      show(t('{p0} test runs deleted from the SD card. Existing MariaDB backups are unchanged.', { p0: deleted.length }));
    }
    if (deleted.length) {
      window.dispatchEvent(new CustomEvent('ebct-runs-changed', { detail: { id: deleted[0], ids: deleted, action: 'delete' } }));
    }
  }

  async function watch() {
    busy = true;
    buttons();
    let status = null;
    while (root.isConnected) {
      try {
        status = await Engine.api('GET', '/api/test-runs/delete-status');
      } catch (error) {
        status = null;
        show(error.message, true);
        await pause(2000);
        continue;
      }
      if (!status.active) break;
      const percent = status.runRows > 0 ? Math.min(99, Math.floor(status.runDone * 100 / status.runRows)) : 0;
      show(t('Deleting test run {p0} of {p1} ({p2} %) … Large test runs take a while. Other pages stay usable.', {
        p0: Math.min(status.index + 1, status.total), p1: status.total, p2: percent,
      }));
      await pause(1000);
    }
    busy = false;
    if (status && !status.active) report(status);
    await load();
  }

  async function rename(run, name) {
    if (busy || !deletable(run)) return;
    busy = true;
    buttons();
    let changed = false;
    try {
      const result = await Engine.api('POST', '/api/test-runs/rename', { id: run.id, name });
      message(result.message);
      changed = true;
      window.dispatchEvent(new CustomEvent('ebct-runs-changed', { detail: { id: run.id, ids: [run.id], action: 'rename' } }));
    } catch (error) {
      show(error.message, true);
    } finally {
      busy = false;
      buttons();
    }
    if (changed) await load();
  }

  filter.addEventListener('submit', (event) => {
    event.preventDefault();
    if (busy) return;
    page = 0;
    clearSelection();
    message('');
    load();
  });
  button('refresh').addEventListener('click', () => {
    message('');
    load();
  });
  button('reset').addEventListener('click', () => {
    if (busy) return;
    for (const name of ['search', 'battery', 'status', 'from', 'to']) filter.elements[name].value = '';
    page = 0;
    clearSelection();
    message('');
    load();
  });
  for (const [action, delta] of [['previous', -1], ['next', 1]]) {
    button(action).addEventListener('click', () => {
      page += delta;
      clearSelection();
      message('');
      load();
    });
  }
  button('delete').addEventListener('click', () => {
    const runs = selectedRuns();
    if (!runs.length) return;
    const text = runs.length === 1
      ? t('Delete test run "{p0}" ({p1}) and all its measurements and results from the SD card? This cannot be undone. Existing MariaDB backups remain unchanged.',
        { p0: nameLabel(runs[0]), p1: dateLabel(runs[0].started) })
      : t('Delete {p0} test runs and all their measurements and results from the SD card? This cannot be undone. Existing MariaDB backups remain unchanged.',
        { p0: runs.length });
    if (confirm(text)) deleteRuns(runs);
  });
  button('rename').addEventListener('click', () => {
    const runs = selectedRuns();
    if (runs.length !== 1) return;
    renameRun = runs[0];
    nameForm.elements.name.value = nameLabel(renameRun);
    $('dialog').showModal();
    nameForm.elements.name.focus();
  });
  button('cancel').addEventListener('click', () => $('dialog').close());
  nameForm.addEventListener('submit', (event) => {
    event.preventDefault();
    const input = nameForm.elements.name;
    const name = input.value.trim();
    if ([...name].length > 100 || /[\u0000-\u001f\u007f-\u009f]/u.test(name)) {
      input.setCustomValidity(t('Name must contain at most 100 characters without control characters.'));
      input.reportValidity();
      return;
    }
    $('dialog').close();
    if (renameRun) rename(renameRun, name);
  });
  nameForm.elements.name.addEventListener('input', () => nameForm.elements.name.setCustomValidity(''));
  (async () => {
    await load();
    try { /* a deletion started earlier (or on another device) is still running */
      const status = await Engine.api('GET', '/api/test-runs/delete-status');
      if (status.active) await watch();
    } catch (_) { /* ignore: the list shows the error */ }
  })();
});
