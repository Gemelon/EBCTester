/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Automatic page: test plan editor and plan execution.
 */
Engine.onPage('auto', (root) => {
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
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const editor = root.querySelector('[data-form="editor"]');
  const nameInput = root.querySelector('input[name="name"]');
  const savedList = root.querySelector('select[name="saved"]');
  const box = $('message');
  /* Field: [label, scale, min, max]. `scale` converts UI units to the integer
   * encoding stored in the plan. */
  const MODES = {
    1: { name: 'D-CC', fields: [['Current (A)', 100, 0.01, 20], ['Cutoff voltage (V)', 100, 0.01, 30], ['Max. time (min, 0 = off)', 1, 0, 239]],
      hint: 'Discharge at constant current until cutoff voltage.' },
    2: { name: 'D-CP', fields: [['Power (W)', 1, 1, 2000], ['Cutoff voltage (V)', 100, 0.01, 30], ['Max. time (min, 0 = off)', 1, 0, 239]],
      hint: 'Discharge at constant power until cutoff voltage.' },
    3: { name: 'C-CV', fields: [['Current (A)', 100, 0.01, 20], ['Charge voltage (V)', 100, 0.01, 30], ['Cutoff current (A)', 100, 0.01, 20]],
      hint: 'Charge at constant current/constant voltage until cutoff current.' },
    4: { name: 'Wait', fields: [null, null, ['Duration (min)', 1, 1, 239]],
      hint: 'Pause, e.g. to let the cell recover.' },
    5: { name: 'Cycle', fields: [null, null, ['Total passes', 1, 1, 239]],
      hint: 'Returns to step 1 until the requested number of passes is reached. Cannot be the first step; allowed only once.' },
  };
  const STATES = {
    idle: ['Ready', ''], running: ['Running', 'ebct-badge-ok'], complete: ['Completed', 'ebct-badge-info'],
    interrupted: ['Interrupted', 'ebct-badge-warn'], failed: ['Error', 'ebct-badge-danger'],
  };
  let plan = { name: '', steps: [] };
  let selected = -1;
  let running = false;
  let submitting = false;
  let latest = null;
  let limits = { chargeVoltage: 5, dischargeVoltage: 5, chargeCurrent: 5, dischargeCurrent: 20, power: 85 };

  function message(text, kind = 'info') {
    box.hidden = !text;
    box.className = `ebct-alert ${kind}`;
    box.textContent = text ? msg(text) : '';
  }

  function unit(label) {
    const match = /\(([^,)]*)/.exec(label);
    return match ? match[1] : '';
  }

  function describe(step, index) {
    const field = MODES[step[0]]?.fields[index];
    if (!field) return '';
    const value = step[index + 1] / field[1];
    return `${field[1] === 100 ? value.toFixed(2) : value} ${t(unit(field[0]))}`.trim();
  }

  function updateButtons() {
    const has = selected >= 0 && selected < plan.steps.length;
    for (const action of ['replace', 'up', 'down', 'delete', 'clear', 'db-load']) button(action).disabled = running;
    editor.querySelector('button[type="submit"]').disabled = running || plan.steps.length >= 10;
    nameInput.disabled = running;
    button('replace').disabled ||= !has;
    button('up').disabled ||= !has || selected === 0;
    button('down').disabled ||= !has || selected === plan.steps.length - 1;
    button('delete').disabled ||= !has;
  }

  function renderSteps() {
    const body = $('steps');
    body.replaceChildren(...plan.steps.map((step, index) => {
      const row = Engine.el('tr', { class: index === selected ? 'selected' : '', 'data-index': index },
        Engine.el('td', { text: index + 1 }), Engine.el('td', { text: t(MODES[step[0]]?.name || '?') }),
        Engine.el('td', { text: describe(step, 0) }), Engine.el('td', { text: describe(step, 1) }),
        Engine.el('td', { text: describe(step, 2) }));
      row.style.cursor = 'pointer';
      row.addEventListener('click', () => select(index));
      return row;
    }));
    $('steps-empty').hidden = plan.steps.length > 0;
    if (document.activeElement !== nameInput) nameInput.value = plan.name;
    updateButtons();
  }

  function applyMode() {
    const id = Number(editor.elements.mode.value);
    const mode = MODES[id];
    const v = (n) => Number(editor.elements[`v${n}`].value);
    if (id === 1) {
      mode.fields[0][3] = limits.dischargeCurrent;
      mode.fields[1][3] = limits.dischargeVoltage;
    } else if (id === 2) {
      mode.fields[0][3] = Math.min(limits.power, limits.dischargeCurrent * (v(2) || limits.dischargeVoltage));
      mode.fields[1][3] = limits.dischargeVoltage;
    } else if (id === 3) {
      mode.fields[0][3] = limits.chargeCurrent;
      mode.fields[1][3] = limits.chargeVoltage;
      mode.fields[2][3] = Math.min(limits.chargeCurrent, v(1) || limits.chargeCurrent);
    }
    mode.fields.forEach((field, index) => {
      const slot = editor.querySelector(`[data-slot="${index + 1}"]`);
      const input = slot.querySelector('input');
      slot.hidden = !field;
      input.disabled = !field;
      input.required = Boolean(field);
      if (!field) return;
      slot.querySelector('span').textContent = t(field[0]);
      input.min = String(field[2]);
      input.max = String(field[3]);
      input.step = field[1] === 100 ? '0.01' : '1';
    });
    $('hint').textContent = t(mode.hint);
  }

  function select(index) {
    selected = index === selected ? -1 : index;
    const step = plan.steps[selected];
    if (step) {
      editor.elements.mode.value = String(step[0]);
      applyMode();
      MODES[step[0]].fields.forEach((field, i) => {
        if (field) editor.elements[`v${i + 1}`].value = String(step[i + 1] / field[1]);
      });
    }
    renderSteps();
  }

  function readEditor() {
    const id = Number(editor.elements.mode.value);
    const step = [id, 0, 0, 0];
    for (const [index, field] of MODES[id].fields.entries()) {
      if (!field) continue;
      const input = editor.elements[`v${index + 1}`];
      const value = Number(input.value);
      if (input.value === '' || !Number.isFinite(value) || value < field[2] || value > field[3]) {
        throw new Error(t('{p0}: enter a value between {p1} and {p2}.', { p0: t(field[0]), p1: field[2], p2: field[3] }));
      }
      step[index + 1] = Math.round(value * field[1]);
    }
    return step;
  }

  async function savePlan(steps, nextSelection) {
    const name = nameInput.value.trim();
    try {
      await Engine.api('POST', '/api/tester/plan', { name, steps });
      plan = { name, steps };
      selected = nextSelection;
      message('');
    } catch (error) {
      if (error.status) message(error.message, 'danger');
    }
    renderSteps();
  }

  function edit(change) {
    try {
      const steps = plan.steps.map((step) => step.slice());
      const next = change(steps);
      savePlan(steps, next);
    } catch (error) {
      message(error.message, 'warning');
    }
  }

  async function loadSettings() {
    try {
      const settings = await Engine.api('GET', '/api/tester/settings');
      plan = { name: settings.plan?.name || '', steps: settings.plan?.steps || [] };
      selected = -1;
      renderSteps();
    } catch (error) {
      if (error.status) message(t('Plan unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  async function loadCatalog() {
    try {
      const catalog = await Engine.api('GET', '/api/tester/catalog');
      const current = savedList.value;
      savedList.replaceChildren(...(catalog.plans || []).map((name) => new Option(name, name, false, name === current)));
      if (!savedList.options.length) savedList.append(new Option(t('(no plans)'), ''));
    } catch (error) {
      if (error.status) message(t('Plan list unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  function startReason() {
    const link = latest?.link;
    if (!latest || submitting) return '';
    if (!link?.connected) return 'EBC tester not connected. Press Connect on the Manual control tab to enable starting.';
    if (!link.hasFrame) return 'Connected, waiting for the first data frame from the EBC.';
    if (link.pending) return 'A command to the EBC is still pending.';
    if (link.active) return 'The EBC is currently running a mode. Stop it first.';
    if (latest.plan?.state === 'running' || latest.plan?.state === 'interrupted') {
      return 'A test plan is running or interrupted. Abort or reset it first.';
    }
    if (latest.controlsBusy) return 'Another operation is in progress.';
    return '';
  }

  function updateStart() {
    const link = latest?.link;
    button('start').disabled = submitting || !latest || latest.controlsBusy || link?.active || link?.pending ||
      !link?.connected || !link?.hasFrame || link?.controlEnabled === false ||
      latest.plan?.state === 'running' || latest.plan?.state === 'interrupted';
    const reason = startReason();
    $('start-hint').hidden = !reason;
    $('start-hint').textContent = reason ? t(reason) : '';
  }

  function render(status) {
    latest = status;
    const run = status.plan || {};
    const link = status.link || {};
    limits = link.limits || limits;
    if (!editor.contains(document.activeElement)) applyMode();
    const [label, cls] = STATES[run.state] || STATES.idle;
    $('state').className = `badge ${cls}`;
    $('state').textContent = t(label);
    const wasRunning = running;
    running = run.state === 'running';
    $('run-name').textContent = run.name || '–';
    $('run-step').textContent = run.steps ? `${Math.min(run.step, run.steps)} / ${run.steps}` : '–';
    $('run-cycle').textContent = run.state === 'idle' ? '–' : t('Pass {p0}', { p0: Math.max(1, run.cycle) });
    const elapsed = Number(run.stepElapsed) || 0;
    $('run-elapsed').textContent = running
      ? `${Math.floor(elapsed / 3600)}:${String(Math.floor(elapsed / 60) % 60).padStart(2, '0')}:${String(elapsed % 60).padStart(2, '0')}` : '–';
    $('run-message').textContent = run.message ? msg(run.message) : '–';
    $('run-battery').textContent = status.battery || t('(no battery selected)');
    $('run-ebc').textContent = link.connected ? (link.hasFrame ? t(link.modeName) : t('connected')) : t('disconnected');
    $('run-values').textContent = link.connected && link.hasFrame
      ? `${link.voltage.toFixed(3)} V · ${link.current.toFixed(2)} A · ${link.power.toFixed(2)} W · ${link.capacity.toFixed(3)} Ah` : '–';
    const recorder = status.recorder || {};
    $('run-recorder').textContent = recorder.failed ? t('Error: {p0}', { p0: msg(recorder.error) })
      : recorder.active ? t('running, {p0} measurements', { p0: recorder.written }) : t('inactive');
    updateStart();
    button('abort').disabled = !running;
    button('reset').disabled = running || run.state === 'idle';
    for (const row of $('steps').children) {
      row.classList.toggle('selected', (running && Number(row.dataset.index) === run.step - 1) ||
        (!running && Number(row.dataset.index) === selected));
    }
    if (wasRunning !== running) updateButtons();
  }

  async function refresh() {
    if (root.hidden || document.hidden) return;
    try {
      render(await Engine.api('GET', '/api/tester/status'));
    } catch (error) {
      latest = null;
      updateStart();
      if (error.status) message(t('Status unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  async function action(body, reload) {
    if (submitting && body.action !== 'abort') return;
    submitting = true;
    updateStart();
    message('');
    try {
      message((await Engine.api('POST', '/api/tester/plan/action', body)).message, 'success');
      if (reload) await loadSettings();
      if (body.action === 'save_db') await loadCatalog();
    } catch (error) {
      if (error.status) message(error.message, 'danger');
    } finally {
      submitting = false;
      latest = null;
      updateStart();
      refresh();
    }
  }

  editor.elements.mode.addEventListener('change', applyMode);
  editor.elements.v1.addEventListener('input', applyMode);
  editor.elements.v2.addEventListener('input', applyMode);
  editor.addEventListener('submit', (event) => {
    event.preventDefault();
    edit((steps) => {
      const step = readEditor();
      const at = selected >= 0 ? selected + 1 : steps.length;
      steps.splice(at, 0, step);
      return at;
    });
  });
  button('replace').addEventListener('click', () => edit((steps) => {
    steps[selected] = readEditor();
    return selected;
  }));
  button('up').addEventListener('click', () => edit((steps) => {
    [steps[selected - 1], steps[selected]] = [steps[selected], steps[selected - 1]];
    return selected - 1;
  }));
  button('down').addEventListener('click', () => edit((steps) => {
    [steps[selected + 1], steps[selected]] = [steps[selected], steps[selected + 1]];
    return selected + 1;
  }));
  button('delete').addEventListener('click', () => edit((steps) => {
    steps.splice(selected, 1);
    return -1;
  }));
  button('clear').addEventListener('click', () => {
    if (confirm(t('Delete all steps in the plan?'))) edit((steps) => (steps.splice(0), -1));
  });
  nameInput.addEventListener('change', () => savePlan(plan.steps, selected));
  button('db-refresh').addEventListener('click', loadCatalog);
  button('db-load').addEventListener('click', () => {
    if (!savedList.value) {
      message('Please select a saved plan.', 'warning');
      return;
    }
    action({ action: 'load_db', name: savedList.value }, true);
  });
  button('db-save').addEventListener('click', () => action({ action: 'save_db' }, false));
  button('start').addEventListener('click', () => action({ action: 'start' }, false));
  button('abort').addEventListener('click', () => {
    if (confirm(t('Abort the running plan and stop the EBC?'))) action({ action: 'abort' }, false);
  });
  button('reset').addEventListener('click', () => action({ action: 'reset' }, false));

  applyMode();
  updateStart();
  loadSettings();
  loadCatalog();
  refresh();
  setInterval(refresh, 1000);
});
