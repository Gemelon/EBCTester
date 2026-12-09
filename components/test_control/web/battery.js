/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Battery page: the battery of the next test, saved batteries in the SD database.
 */
Engine.onPage('battery', (root) => {
  const t = Engine.t;

  /* Server messages with numbers or model names are translated by pattern. */
  const PATTERNS = [
    [/^Step (\d+): (.+)$/, (m) => `${t('Step {n}:', { n: m[1] })} ${msg(m[2])}`],
    [/^Step (\d+) \((.+)\) started\.$/, (m) => t('Step {n} ({mode}) started.', { n: m[1], mode: m[2] })],
    [/^Step (\d+) was stopped on the EBC\.$/, (m) => t('Step {n} was stopped on the EBC.', { n: m[1] })],
    [/^The EBC did not start step (\d+) within 10 seconds\.$/, (m) => t('The EBC did not start step {n} within 10 seconds.', { n: m[1] })],
    [/^Pause (\d+) min\.$/, (m) => t('Pause {n} min.', { n: m[1] })],
    [/^Cycle (\d+) of (\d+) started\.$/, (m) => t('Cycle {n} of {total} started.', { n: m[1], total: m[2] })],
    [/^(.+) the (\S+) limits\.$/, (m) => t(`${m[1]} the {model} limits.`, { model: m[2] })],
    [/^(.+) the (\S+) (limits; .+|power, current, or voltage limits.*)$/, (m) => t(`${m[1]} the {model} ${m[3]}`, { model: m[2] })],
    [/^Charge current\/cutoff must be 0\.01 A or more and no greater than the requested current or (\S+) limit; charge voltage must be 0\.01–([\d.]+) V\.$/,
      (m) => t('Charge current/cutoff must be 0.01 A or more and no greater than the requested current or {model} limit; charge voltage must be 0.01–{max} V.', { model: m[1], max: m[2] })],
    [/^Invalid value: (.+)$/, (m) => t('Invalid value: {name}', { name: m[1] })],
    [/^Sample not captured: (.+)$/, (m) => t('Sample not captured: {reason}', { reason: msg(m[1]) })],
    [/^Tester mismatch: selected (.+), received (.+) \(ident (0x[0-9A-F]+)\)\. (.+)$/,
      (m) => `${t('Tester mismatch: selected {selected}, received {received} (ident {ident}).',
        { selected: m[1], received: m[2], ident: m[3] })} ${msg(m[4])}`],
  ];
  function msg(text) {
    if (!text) return '';
    const direct = t(text);
    if (direct !== text) return direct;
    for (const [pattern, render] of PATTERNS) {
      const match = pattern.exec(text);
      if (match) return render(match);
    }
    return text;
  }
  const form = root.querySelector('[data-form="battery"]');
  const list = root.querySelector('select[name="list"]');
  const field = (name) => form.elements[name];
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const box = root.querySelector('[data-field="message"]');
  let displayedLabel = '';
  let savedLabels = [];
  let busy = false;

  function message(text, kind = 'info') {
    box.hidden = !text;
    box.className = `ebct-alert ${kind}`;
    box.textContent = text ? msg(text) : '';
  }

  function updateButtons() {
    for (const node of root.querySelectorAll('button, input, textarea, select')) node.disabled = busy;
    button('delete').disabled = busy || !displayedLabel || field('label').value.trim() !== displayedLabel ||
      !savedLabels.includes(displayedLabel);
  }

  function fill(battery) {
    displayedLabel = battery.label || '';
    field('label').value = battery.label || '';
    field('manufacturer').value = battery.manufacturer || '';
    field('serial').value = battery.serial || '';
    field('date').value = battery.date || '';
    field('capacity').value = battery.capacity > 0 ? battery.capacity : '';
    field('notes').value = battery.notes || '';
    root.querySelector('[data-field="notes-count"]').textContent = field('notes').value.length;
    updateButtons();
  }

  function collect() {
    const capacity = Number(field('capacity').value);
    return {
      label: field('label').value.trim(),
      manufacturer: field('manufacturer').value.trim(),
      serial: field('serial').value.trim(),
      date: field('date').value,
      notes: field('notes').value.trim(),
      capacity: Number.isFinite(capacity) && capacity > 0 ? capacity : 0,
    };
  }

  async function loadSettings() {
    try {
      fill((await Engine.api('GET', '/api/tester/settings')).battery || {});
    } catch (error) {
      message(t('Settings unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  async function loadCatalog() {
    try {
      const catalog = await Engine.api('GET', '/api/tester/catalog');
      savedLabels = catalog.databaseReady ? catalog.batteries || [] : [];
      const selected = list.value;
      list.replaceChildren(...(catalog.batteries || []).map((label) => new Option(label, label, false, label === selected)));
      if (!catalog.databaseReady) message('The SD database is not ready.', 'warning');
    } catch (error) {
      savedLabels = [];
      message(t('Battery list unavailable: {p0}', { p0: error.message }), 'danger');
    }
    updateButtons();
  }

  async function post(body, reload) {
    if (busy) return;
    message('');
    busy = true;
    updateButtons();
    try {
      const result = await Engine.api('POST', '/api/tester/battery', body);
      message(result.message, 'success');
      if (reload || body.action === 'save' || body.action === 'save_db' || body.action === 'delete_db') {
        await loadSettings();
      }
    } catch (error) {
      if (error.status) message(error.message, 'danger');
    } finally {
      busy = false;
      await loadCatalog();
    }
  }

  form.addEventListener('submit', (event) => {
    event.preventDefault();
    post({ action: 'save', battery: collect() }, false);
  });
  button('save-db').addEventListener('click', () => {
    const battery = collect();
    if (!battery.label) {
      message('A label is required for the database.', 'warning');
      return;
    }
    const body = { action: 'save_db', battery };
    if (displayedLabel && savedLabels.includes(displayedLabel) && displayedLabel !== battery.label) {
      body.previousLabel = displayedLabel;
    }
    post(body, false);
  });
  button('new').addEventListener('click', () => {
    fill({});
    message('Enter a new battery and then apply it.', 'info');
    field('label').focus();
  });
  button('delete').addEventListener('click', () => {
    const label = displayedLabel;
    const text = t('Delete the current battery "{p0}" from the SD database? Batteries with test runs cannot be deleted. Existing MariaDB backups remain unchanged.', { p0: label });
    if (confirm(text)) post({ action: 'delete_db', label }, true);
  });
  button('load').addEventListener('click', () => {
    if (!list.value) {
      message('Please select a battery.', 'warning');
      return;
    }
    post({ action: 'load_db', label: list.value }, true);
  });
  list.addEventListener('dblclick', () => button('load').click());
  button('refresh').addEventListener('click', loadCatalog);
  field('label').addEventListener('input', updateButtons);
  field('notes').addEventListener('input', () => {
    root.querySelector('[data-field="notes-count"]').textContent = field('notes').value.length;
  });

  loadSettings();
  loadCatalog();
});
