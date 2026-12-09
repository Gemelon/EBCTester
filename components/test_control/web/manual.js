/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Manual page: live values, connection and manual charge/discharge commands.
 */
Engine.onPage('manual', (root) => {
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
  const charge = root.querySelector('[data-form="charge"]');
  const discharge = root.querySelector('[data-form="discharge"]');
  const box = $('message');
  const fmt = (value, digits) => (Number.isFinite(value) ? value.toFixed(digits) : '–');
  let manual = {};
  let latest = null;
  let submitting = false;
  let lastError = '';
  let limits = { chargeVoltage: 5, dischargeVoltage: 5, chargeCurrent: 5, dischargeCurrent: 20, power: 85 };

  function message(text, kind = 'info') {
    box.hidden = !text;
    box.className = `ebct-alert ${kind}`;
    box.textContent = text ? msg(text) : '';
  }

  const dischargeMode = () => (discharge.elements.mode.value === 'cp' ? 'cp' : 'cc');

  function setBounds(input, bounds) {
    for (const [name, value] of Object.entries(bounds)) input[name] = String(value);
  }

  function modelName(link) {
    if (!link || (!link.hasDetectedModel && !link.hasModel)) return t('Unknown');
    const detected = Boolean(link.hasDetectedModel);
    const model = detected ? link.detectedModel : link.model;
    const ident = `0x${Number(model).toString(16).padStart(2, '0').toUpperCase()}`;
    if (!detected) return link.modelKnown ? link.modelName : t('Unknown ({ident})', { ident });
    if (link.detectedModelKnown) return link.detectedModelName;
    const version = link.detectedVersionKnown
      ? `V${Math.floor(link.detectedVersion / 100)}.${String(link.detectedVersion % 100).padStart(2, '0')}`
      : t('version unknown');
    return t('Unknown device (ident {ident}, {version})', { ident, version });
  }

  function updateLimits() {
    setBounds(charge.elements.current, { max: limits.chargeCurrent });
    setBounds(charge.elements.voltage, { max: limits.chargeVoltage });
    setBounds(charge.elements.cutoff, {
      max: Math.min(limits.chargeCurrent, Number(charge.elements.current.value) || limits.chargeCurrent),
    });
    setBounds(discharge.elements.cutoff, { max: limits.dischargeVoltage });
    const cp = dischargeMode() === 'cp';
    setBounds(discharge.elements.value, {
      max: cp ? Math.min(limits.power, limits.dischargeCurrent * (Number(discharge.elements.cutoff.value) || limits.dischargeVoltage))
        : limits.dischargeCurrent,
    });
  }

  function applyDischargeMode() {
    const cp = dischargeMode() === 'cp';
    $('value-label').textContent = t(cp ? 'Power (W)' : 'Current (A)');
    setBounds(discharge.elements.value, { min: cp ? 1 : 0.01, step: cp ? 1 : 0.01 });
    discharge.elements.value.value = cp ? manual.power ?? 5 : manual.dischargeCurrent ?? 0.5;
    discharge.elements.cutoff.value = cp ? manual.powerCutoff ?? 2.5 : manual.dischargeCutoff ?? 2.5;
    discharge.elements.minutes.value = cp ? manual.powerMinutes ?? 239 : manual.dischargeMinutes ?? 239;
    updateLimits();
  }

  function blockReason(status) {
    const link = status?.link;
    if (!status) return '';
    if (!link?.connected) return 'EBC tester not connected. Use Connect in the Connection card to enable starting.';
    if (!link.hasFrame) return 'Connected, waiting for the first data frame from the EBC.';
    if (link.pending) return 'A command to the EBC is still pending.';
    if (link.active) return 'The EBC is currently running a mode. Stop it first.';
    if (status.plan?.state === 'running') return 'A test plan is running. Abort it first.';
    if (status.controlsBusy) return 'Another operation is in progress.';
    return '';
  }

  function updateControls() {
    const link = latest?.link;
    const busy = submitting || !latest || latest.controlsBusy || link?.pending || link?.active ||
      latest.plan?.state === 'running';
    for (const form of [charge, discharge]) {
      form.querySelector('button[type="submit"]').disabled =
        busy || !link?.connected || !link?.hasFrame || link?.controlEnabled === false;
      const reason = submitting ? '' : blockReason(latest);
      const hint = form.querySelector('[data-field="hint"]');
      hint.hidden = !reason;
      hint.textContent = reason ? t(reason) : '';
    }
    button('connect').disabled = Boolean(busy);
    button('disconnect').disabled = Boolean(busy);
    button('stop').disabled = !link?.connected;
  }

  function render(status) {
    latest = status;
    const link = status.link || {};
    if (link.limits) limits = link.limits;
    $('subtitle').textContent = t('Direct control of the {model}. Active tests are recorded automatically.',
      { model: modelName(link) });
    updateLimits();
    const badge = $('badge');
    if (link.connected && link.active) {
      badge.className = 'badge ebct-badge-ok';
      badge.textContent = t(link.modeName);
    } else if (link.connected) {
      badge.className = 'badge ebct-badge-info';
      badge.textContent = t('Connected');
    } else {
      badge.className = 'badge';
      badge.textContent = t('Disconnected');
    }
    const data = link.connected && link.hasFrame;
    $('voltage').textContent = data ? fmt(link.voltage, 3) : '–';
    $('current').textContent = data ? fmt(link.current, 2) : '–';
    $('power').textContent = data ? fmt(link.power, 2) : '–';
    $('capacity').textContent = data ? fmt(link.capacity, 3) : '–';
    $('mode').textContent = data ? `${t(link.modeName)} (0x${link.mode.toString(16).padStart(2, '0')})` : '–';
    $('setpoints').textContent = data
      ? `${link.setpoint1.toFixed(2)} / ${link.setpoint2.toFixed(2)} / ${link.setpoint3.toFixed(2)}` : '–';
    $('battery').textContent = status.battery || t('(no battery selected)');
    const recorder = status.recorder || {};
    let recording = recorder.active ? t('running, {p0} measurements saved', { p0: recorder.written }) : t('inactive');
    if (recorder.pending) recording += t(', {p0} queued', { p0: recorder.pending });
    if (recorder.dropped) recording += t(', {p0} dropped', { p0: recorder.dropped });
    if (recorder.failed) recording += ' ' + t('– Error: {p0}', { p0: msg(recorder.error) });
    if (!status.databaseReady) recording += ' ' + t('(SD database not ready)');
    $('recorder').textContent = recording;
    const plan = status.plan || {};
    $('plan').textContent = plan.state === 'running'
      ? t('running (step {p0}/{p1}) – manual commands locked', { p0: plan.step, p1: plan.steps }) : t('no active plan');
    $('model').textContent = link.hasDetectedModel ? link.detectedModel : '–';
    $('frames').textContent = `${link.framesOk ?? 0} / ${link.framesBad ?? 0}`;
    $('age').textContent = link.ageMs >= 0 ? t('{p0} s ago', { p0: (link.ageMs / 1000).toFixed(1) }) : t('none yet');
    $('pending').textContent = t(link.pending ? 'yes' : 'no');
    $('auto').checked = Boolean(link.autoConnect);
    if (link.error || lastError) message(link.error || '', 'danger');
    lastError = link.error || '';
    updateControls();
  }

  async function refresh() {
    if (root.hidden || document.hidden) return;
    try {
      render(await Engine.api('GET', '/api/tester/status'));
    } catch (error) {
      latest = null;
      updateControls();
      if (error.status) message(t('Status unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  async function command(body) {
    if (submitting && body.action !== 'stop') return;
    submitting = true;
    updateControls();
    message('');
    try {
      message((await Engine.api('POST', '/api/tester/command', body)).message, 'success');
    } catch (error) {
      if (error.status) message(error.message, 'danger');
    } finally {
      submitting = false;
      latest = null;
      updateControls();
      refresh();
    }
  }

  async function loadSettings() {
    try {
      manual = (await Engine.api('GET', '/api/tester/settings')).manual || {};
      charge.elements.current.value = manual.chargeCurrent ?? 0.5;
      charge.elements.voltage.value = Number(manual.chargeVoltage ?? 3.45).toFixed(3);
      charge.elements.cutoff.value = manual.chargeCutoff ?? 0.1;
      applyDischargeMode();
    } catch (error) {
      if (error.status) message(t('Settings unavailable: {p0}', { p0: error.message }), 'danger');
    }
  }

  button('stop').addEventListener('click', () => command({ action: 'stop' }));
  button('connect').addEventListener('click', () => command({ action: 'connect' }));
  button('disconnect').addEventListener('click', () => command({ action: 'disconnect' }));
  $('auto').addEventListener('change', () => command({ action: 'auto_connect', enabled: $('auto').checked }));
  charge.addEventListener('submit', (event) => {
    event.preventDefault();
    if (!charge.reportValidity()) return;
    manual.chargeCurrent = Number(charge.elements.current.value);
    manual.chargeVoltage = Number(charge.elements.voltage.value);
    manual.chargeCutoff = Number(charge.elements.cutoff.value);
    command({ action: 'charge', current: manual.chargeCurrent, voltage: manual.chargeVoltage, cutoff: manual.chargeCutoff });
  });
  discharge.addEventListener('submit', (event) => {
    event.preventDefault();
    if (!discharge.reportValidity()) return;
    const value = Number(discharge.elements.value.value);
    const cutoff = Number(discharge.elements.cutoff.value);
    const minutes = Number(discharge.elements.minutes.value);
    if (dischargeMode() === 'cp') {
      Object.assign(manual, { power: value, powerCutoff: cutoff, powerMinutes: minutes });
      command({ action: 'discharge_cp', power: value, cutoff, minutes });
    } else {
      Object.assign(manual, { dischargeCurrent: value, dischargeCutoff: cutoff, dischargeMinutes: minutes });
      command({ action: 'discharge_cc', current: value, cutoff, minutes });
    }
  });
  for (const radio of discharge.elements.mode) radio.addEventListener('change', applyDischargeMode);
  charge.elements.current.addEventListener('input', updateLimits);
  discharge.elements.cutoff.addEventListener('input', updateLimits);

  $('subtitle').textContent = t('Direct control of the {model}. Active tests are recorded automatically.', { model: t('Unknown') });
  loadSettings();
  updateControls();
  refresh();
  setInterval(refresh, 1000);
});
