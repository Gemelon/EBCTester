/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Test run management: filter, rename and delete recorded runs on the SD card.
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
  let selectedId = '';
  let busy = false;
  let renameRun = null;

  const stateLabel = (run) => t(STATUS[run.status] || run.status);
  const dateLabel = (text) => {
    const ms = Date.parse(`${String(text).replace(' ', 'T')}Z`);
    return Number.isFinite(ms) ? new Date(ms).toLocaleString() : '–';
  };
  const nameLabel = (run) => run.name ||
    `${dateLabel(run.started)} · ${run.battery || '?'} · ${run.plan || t('no plan')} · ${stateLabel(run)}`;
  const selected = () => catalog.runs.find((run) => run.id === selectedId);

  function message(text, error = false) {
    const box = $('message');
    box.hidden = !text;
    box.className = `ebct-alert ${error ? 'danger' : 'info'}`;
    box.textContent = text ? t(text) : '';
  }

  function buttons() {
    const run = selected();
    const locked = busy || !run || run.status === 'RUNNING' || run.protected === true;
    button('rename').disabled = locked;
    button('delete').disabled = locked;
    $('selection').textContent = run ? (run.status === 'RUNNING' || run.protected
      ? t('Running test runs cannot be renamed or deleted.') : nameLabel(run)) : '';
    button('previous').disabled = busy || page === 0;
    button('next').disabled = busy || (page + 1) * catalog.pageSize >= catalog.total;
    for (const action of ['apply', 'refresh', 'reset']) button(action).disabled = busy;
  }

  function render() {
    const batterySelect = filter.elements.battery;
    const battery = batterySelect.value;
    batterySelect.replaceChildren(new Option(t('All'), ''),
      ...catalog.batteries.map((item) => new Option(item.label, String(item.id))));
    batterySelect.value = battery;
    if (!selected()) selectedId = '';
    const rows = catalog.runs.map((run) => {
      const radio = el('input', { type: 'radio', name: 'run', 'aria-label': nameLabel(run) });
      radio.checked = run.id === selectedId;
      const row = el('tr', { class: run.id === selectedId ? 'selected' : '' }, el('td', null, radio),
        el('td', { text: nameLabel(run) }), el('td', { text: run.battery || '–' }),
        el('td', { text: dateLabel(run.started) }), el('td', { text: run.plan || t('no plan') }),
        el('td', { text: stateLabel(run) }));
      row.style.cursor = 'pointer';
      row.addEventListener('click', () => {
        if (busy) return;
        selectedId = run.id;
        render();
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
      selectedId = '';
      $('rows').replaceChildren();
      message(error.message, true);
    } finally {
      busy = false;
      buttons();
    }
  }

  async function change(action, run, name) {
    if (busy || run.status === 'RUNNING' || run.protected) return;
    busy = true;
    buttons();
    let changed = false;
    try {
      const result = await Engine.api('POST', `/api/test-runs/${action}`,
        { id: run.id, ...(action === 'rename' ? { name } : {}) });
      message(result.message);
      changed = true;
      window.dispatchEvent(new CustomEvent('ebct-runs-changed', { detail: { id: run.id, action } }));
    } catch (error) {
      message(error.message, true);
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
    selectedId = '';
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
    selectedId = '';
    message('');
    load();
  });
  for (const [action, delta] of [['previous', -1], ['next', 1]]) {
    button(action).addEventListener('click', () => {
      page += delta;
      selectedId = '';
      message('');
      load();
    });
  }
  button('delete').addEventListener('click', () => {
    const run = selected();
    if (!run) return;
    const text = t('Delete test run "{p0}" ({p1}) and all its measurements and results from the SD card? This cannot be undone. Existing MariaDB backups remain unchanged.',
      { p0: nameLabel(run), p1: dateLabel(run.started) });
    if (confirm(text)) change('delete', run);
  });
  button('rename').addEventListener('click', () => {
    const run = selected();
    if (!run) return;
    renameRun = run;
    nameForm.elements.name.value = nameLabel(run);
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
    if (renameRun) change('rename', renameRun, name);
  });
  nameForm.elements.name.addEventListener('input', () => nameForm.elements.name.setCustomValidity(''));
  load();
});
