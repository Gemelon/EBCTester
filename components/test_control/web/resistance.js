/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal resistance page: DCIR load-pulse measurement and its history.
 */
Engine.onPage('resistance', (root) => {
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
  const el = Engine.el;
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const form = root.querySelector('[data-form="config"]');
  const groups = [
    ['Automatic preparation', true, [
      ['capacityAh', 'Usable capacity (Ah)', 0.001, 10000, 0.001],
      ['chargeCurrent', 'Charge current (A)', 0.01, 20, 0.01],
      ['chargeVoltage', 'Charge voltage (V)', 0.01, 30, 0.01],
      ['chargeCutoff', 'Charge cutoff current (A)', 0.01, 20, 0.01],
      ['prepCurrent', 'Preparation discharge current (A)', 0.01, 20, 0.01],
      ['maxChargeSeconds', 'Maximum charging time (s)', 10, 172800, 1],
      ['maxPrepSeconds', 'Maximum preparation discharge time (s)', 10, 172800, 1],
    ]],
    ['Rest period and load pulse', false, [
      ['targetSoc', 'Prepared / target state of charge (%)', 0, 100, 0.1],
      ['restSeconds', 'Rest duration (s)', 1, 86400, 1],
      ['baselineSeconds', 'U1 window at end of rest (s)', 1, 60, 0.1],
      ['idleCurrent', 'Maximum idle current (A)', 0, 0.5, 0.01],
      ['pulseCurrent', 'Load-pulse current (A)', 0.01, 20, 0.01],
      ['pulseSeconds', 'Load-pulse duration (s)', 1, 120, 0.1],
      ['time1', 'R1 sample time (s)', 0.1, 120, 0.1],
      ['time2', 'R2 sample time (s)', 0.1, 120, 0.1],
      ['time3', 'R3 sample time (s)', 0.1, 120, 0.1],
    ]],
    ['Protection limits and measurement quality', false, [
      ['cutoffVoltage', 'Minimum / cutoff voltage (V)', 0.01, 30, 0.01],
      ['maxVoltage', 'Maximum battery voltage (V)', 0.01, 30, 0.01],
      ['maxPower', 'Maximum power (W)', 0.01, 2000, 0.01],
      ['maxGap', 'Maximum UART sampling gap (s)', 0.1, 5, 0.1],
      ['timingTolerance', 'Maximum sample delay (s)', 0.1, 5, 0.1],
      ['minVoltageDrop', 'Minimum voltage drop (V)', 0.0001, 1, 0.0001],
    ]],
  ];
  const PHASES = {
    idle: 'Ready', charge_start: 'Starting charge', charging: 'Full charge',
    discharge_start: 'Starting preparation discharge', discharging: 'Discharging to target SOC',
    prep_stop: 'Waiting for preparation stop', rest: 'Rest period / capturing U1',
    pulse_start: 'Starting load pulse', pulse: 'Measuring load pulse', stopping: 'Waiting for stop confirmation',
    complete: 'Completed', failed: 'Error', interrupted: 'Aborted / interrupted',
  };
  const RUN_STATUS = { RUNNING: 'Running', COMPLETED: 'Completed', STOPPED: 'Stopped', INTERRUPTED: 'Interrupted', ERROR: 'Error' };
  const fields = groups.flatMap((group) => group[2]);
  const input = (name) => form.elements[name];
  const fmt = (value, digits = 3) => (Number.isFinite(value) ? value.toFixed(digits) : '–');
  let loaded = false;
  let sending = false;
  let tester = null;
  let status = null;
  let historyLoaded = false;

  function message(text, kind = 'danger') {
    const box = $('message');
    box.hidden = !text;
    box.className = `ebct-alert ${kind}`;
    box.textContent = text ? msg(text) : '';
  }

  for (const [title, automatic, list] of groups) {
    const group = el('div', { 'data-auto': automatic ? '1' : null },
      el('h3', { text: t(title), style: 'margin: 12px 0 8px; font-size: 15px;' }),
      el('div', { class: 'ebct-form' }, list.map(([name, label, min, max, step]) =>
        el('label', { class: 'field' }, el('span', { text: t(label) }),
          el('input', { type: 'number', name, min, max, step, required: true })))));
    $('groups').append(group);
  }

  function updateLimits() {
    const limits = tester?.link?.limits || { chargeVoltage: 5, dischargeVoltage: 5, chargeCurrent: 5, dischargeCurrent: 20, power: 85 };
    for (const field of fields) {
      const [name] = field;
      let maximum;
      if (name === 'chargeCurrent' || name === 'prepCurrent') maximum = limits.chargeCurrent;
      else if (name === 'chargeVoltage') maximum = limits.chargeVoltage;
      else if (name === 'chargeCutoff') maximum = Math.min(limits.chargeCurrent, Number(input('chargeCurrent').value) || limits.chargeCurrent);
      else if (name === 'cutoffVoltage' || name === 'maxVoltage') maximum = limits.dischargeVoltage;
      else if (name === 'maxPower') maximum = limits.power;
      else if (name === 'pulseCurrent') maximum = limits.dischargeCurrent;
      else continue;
      field[3] = maximum;
      input(name).max = String(maximum);
    }
  }

  function controls() {
    const busy = sending || Boolean(status?.busy);
    button('start').disabled = busy || !loaded || !status || !tester || tester.controlsBusy ||
      !tester.link?.connected || !tester.link?.hasFrame || tester.link?.controlEnabled === false ||
      !tester.databaseReady || !input('confirm').checked;
    button('save').disabled = busy || !loaded;
    button('abort').disabled = !status?.busy;
    let reason = '';
    if (loaded && status && tester && !sending && !status.busy) {
      const link = tester.link;
      if (!link?.connected) reason = 'EBC tester not connected. Press Connect on the Manual control tab to enable starting.';
      else if (!link.hasFrame) reason = 'Connected, waiting for the first data frame from the EBC.';
      else if (tester.controlsBusy) reason = 'Another operation is in progress.';
      else if (!tester.databaseReady) reason = 'The SD database is not ready.';
      else if (!input('confirm').checked) reason = 'Confirm that the charging parameters and current/voltage/power limits have been checked.';
    } else if (status?.busy) {
      reason = 'A measurement is running.';
    }
    $('start-hint').hidden = !reason;
    $('start-hint').textContent = reason ? t(reason) : '';
    input('method').disabled = busy;
    for (const [name] of fields) input(name).disabled = busy;
  }

  function applyMethod() {
    for (const group of root.querySelectorAll('[data-auto]')) group.hidden = input('method').value !== 'automatic';
    controls();
  }

  function collect() {
    const config = { automatic: input('method').value === 'automatic' };
    for (const [name, label, min, max] of fields) {
      const value = Number(input(name).value);
      if (!input(name).value || !Number.isFinite(value) || value < min || value > max) {
        throw new Error(t('{p0}: enter a value between {p1} and {p2}.', { p0: t(label), p1: min, p2: max }));
      }
      config[name] = value;
    }
    return config;
  }

  function render(data) {
    const wasBusy = status?.busy;
    status = data;
    if (!loaded) {
      for (const [name] of fields) input(name).value = data.config[name];
      input('method').value = data.config.automatic ? 'automatic' : 'prepared';
      loaded = true;
      applyMethod();
    }
    const cls = data.phase === 'complete' ? 'ebct-badge-ok' : data.phase === 'failed' ? 'ebct-badge-danger'
      : data.busy ? 'ebct-badge-info' : data.phase === 'interrupted' ? 'ebct-badge-warn' : '';
    const phase = t(PHASES[data.phase] || data.phase);
    $('state').className = `badge ${cls}`;
    $('state').textContent = phase;
    $('phase').textContent = phase;
    $('elapsed').textContent = `${fmt(data.elapsed, 1)} s`;
    $('ah').textContent = `${fmt(data.removedAh, 4)} / ${fmt(data.targetAh, 4)} Ah`;
    $('baseline').textContent = `${fmt(data.baselineVoltage, 4)} V / ${fmt(data.baselineCurrent)} A`;
    $('onset').textContent = `${fmt(data.onsetUncertainty)} s`;
    $('detail').textContent = data.message ? msg(data.message) : '–';
    $('run').textContent = data.runId || '–';
    $('results').replaceChildren(...data.results.map((r) => el('tr', null,
      el('td', { text: `${fmt(r.requested, 1)} / ${r.captured ? fmt(r.actual) : '–'}` }),
      el('td', { class: 'num', text: r.captured ? fmt(r.voltage, 4) : '–' }),
      el('td', { class: 'num', text: r.captured ? fmt(r.current) : '–' }),
      el('td', { class: 'num', text: r.valid ? fmt(r.milliohms) : msg(r.error || '–') }),
      el('td', { text: r.epochMs ? new Date(r.epochMs).toLocaleString() : r.captured ? t('Clock not synchronized') : '–' }))));
    controls();
    if (wasBusy && !data.busy) history();
  }

  async function history() {
    try {
      const rows = await Engine.api('GET', '/api/tester/resistance/history');
      const holder = $('history');
      holder.replaceChildren();
      if (!rows.length) holder.textContent = t('No completed measurements saved yet.');
      for (const row of rows) {
        const detail = el('details', { class: 'card', style: 'padding: 8px 12px; margin-bottom: 8px;' },
          el('summary', { text: `${row.battery} | ${row.started} | ${t(RUN_STATUS[row.status] || row.status)}` }));
        for (const r of row.results || []) {
          const result = r.valid ? `${fmt(r.milliohms)} mΩ` : t('invalid: {p0}', { p0: t(r.error || 'not recorded') });
          const when = r.capturedUtc ? `${r.capturedUtc} UTC` : t('Time unknown / sample missing');
          detail.append(el('p', { class: 'muted', text: `${t('{p0} s (actual: {p1} s):', { p0: fmt(r.requested, 1), p1: fmt(r.actual) })} ${result} | ${when}` }));
        }
        detail.append(el('p', { class: 'mono', style: 'font-size: 12px; overflow-wrap: anywhere;', text: `${row.runId}: ${row.notes}` }));
        holder.append(detail);
      }
      historyLoaded = true;
    } catch (error) {
      if (error.status) message(t('SD history: {p0}', { p0: error.message }));
    }
  }

  async function refresh() {
    if (root.hidden || document.hidden) return;
    try {
      tester = await Engine.api('GET', '/api/tester/status');
      updateLimits();
      $('battery').textContent = tester.battery || t('(no battery)');
      $('live').textContent = tester.link?.connected
        ? `${fmt(tester.link.voltage)} V / ${fmt(tester.link.current)} A` : t('Disconnected');
      render(await Engine.api('GET', '/api/tester/resistance'));
      if (!historyLoaded) await history();
    } catch (error) {
      status = null;
      tester = null;
      controls();
      if (error.status) message(error.message);
    }
  }

  async function action(name) {
    if (sending && name !== 'abort') return;
    let body;
    try {
      body = name === 'abort' ? { action: name } : { action: name, config: collect() };
    } catch (error) {
      message(error.message);
      return;
    }
    sending = true;
    controls();
    try {
      message((await Engine.api('POST', '/api/tester/resistance', body)).message, 'success');
    } catch (error) {
      if (error.status) message(error.message);
    } finally {
      sending = false;
      controls();
      refresh();
    }
  }

  form.addEventListener('submit', (event) => {
    event.preventDefault();
    action('start');
  });
  button('save').addEventListener('click', () => action('save'));
  button('abort').addEventListener('click', () => action('abort'));
  button('history').addEventListener('click', history);
  input('method').addEventListener('change', () => {
    input('confirm').checked = false;
    applyMethod();
  });
  input('confirm').addEventListener('change', controls);
  for (const [name] of fields) {
    input(name).addEventListener('input', () => {
      updateLimits();
      input('confirm').checked = false;
      controls();
    });
  }
  updateLimits();
  applyMethod();
  refresh();
  setInterval(refresh, 1000);
});
