/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Dashboard: measurements of a test run from the SD database (Chart.js).
 */
Engine.onPage('dashboard', (root) => {
  const t = Engine.t;
  const el = Engine.el;
  const $ = (name) => root.querySelector(`[data-field="${name}"]`);
  const button = (action) => root.querySelector(`[data-action="${action}"]`);
  const batterySelect = root.querySelector('select[name="battery"]');
  const runSelect = root.querySelector('select[name="run"]');
  const MAX_POINTS = 1500;
  const REFRESH_MS = 15000;
  const MODES = {
    'C-CV': { label: 'Charge CV', badge: 'ebct-badge-ok' },
    'D-CC': { label: 'Discharge CC', badge: 'ebct-badge-danger' },
    'D-CP': { label: 'Discharge CP', badge: 'ebct-badge-danger' },
    WAIT: { label: 'Wait', badge: '' },
    CYCLE: { label: 'Cycle', badge: 'ebct-badge-info' },
  };
  const STATUS = {
    RUNNING: ['Running', 'ebct-badge-info'],
    COMPLETED: ['Completed', 'ebct-badge-ok'],
    STOPPED: ['Stopped', 'ebct-badge-warn'],
    INTERRUPTED: ['Interrupted', 'ebct-badge-warn'],
    ERROR: ['Error', 'ebct-badge-danger'],
  };
  const PALETTE = ['#0d6efd', '#dc3545', '#198754', '#fd7e14', '#6f42c1', '#20c997', '#d63384', '#0dcaf0',
    '#6c757d', '#ffc107'];
  let catalog = { batteries: [], runs: [] };
  let charts = {};
  let currentRunId = '';
  let refreshTimer = 0;
  let catalogBusy = false;
  let busy = false;

  const modeInfo = (mode) => MODES[mode] || { label: mode || '?', badge: '' };
  const color = (index) => PALETTE[index % PALETTE.length];
  const fmt = (value, digits) => (typeof value === 'number' && Number.isFinite(value) ? value.toFixed(digits) : '–');

  function message(text, kind = 'info') {
    const box = $('message');
    box.hidden = !text;
    box.className = `ebct-alert ${kind}`;
    box.textContent = text ? t(text) : '';
  }

  function parseUtc(text) {
    if (!text) return NaN;
    let iso = String(text).trim().replace(' ', 'T');
    if (!/[zZ]|[+-]\d\d:?\d\d$/.test(iso)) iso += 'Z';
    return Date.parse(iso);
  }

  function formatDate(text) {
    const ms = parseUtc(text);
    return Number.isFinite(ms) ? new Date(ms).toLocaleString() : '–';
  }

  function formatDuration(ms) {
    if (!Number.isFinite(ms) || ms < 0) return '–';
    const minutes = Math.round(ms / 60000);
    return `${Math.floor(minutes / 60)}:${String(minutes % 60).padStart(2, '0')} h`;
  }

  function hoursLabel(hours) {
    const minutes = Math.round(hours * 60);
    const abs = Math.abs(minutes);
    return `${minutes < 0 ? '-' : ''}${Math.floor(abs / 60)}:${String(abs % 60).padStart(2, '0')}`;
  }

  function loadChartLibrary() {
    if (window.Chart) return Promise.resolve(window.Chart);
    if (loadChartLibrary.pending) return loadChartLibrary.pending;
    loadChartLibrary.pending = new Promise((resolve, reject) => {
      const script = document.createElement('script');
      script.src = '/ui/dashboard/chart.js';
      script.onload = () => (window.Chart ? resolve(window.Chart) : reject(new Error('Chart.js is missing')));
      script.onerror = () => {
        loadChartLibrary.pending = null;
        reject(new Error(t('Could not load Chart.js')));
      };
      document.head.append(script);
    });
    return loadChartLibrary.pending;
  }

  const batteryById = (id) => catalog.batteries.find((battery) => String(battery.id) === String(id));

  function renderBatterySelect(preferred) {
    batterySelect.replaceChildren(new Option(t('All batteries ({p0})', { p0: catalog.batteries.length }), ''),
      ...catalog.batteries.map((battery) => new Option(
        `${battery.label || `${t('Battery')} ${battery.id}`}${typeof battery.nominalAh === 'number' ? ` · ${battery.nominalAh} Ah` : ''}`,
        String(battery.id))));
    if (preferred !== undefined && [...batterySelect.options].some((item) => item.value === preferred)) {
      batterySelect.value = preferred;
    }
  }

  function renderRunSelect(preferred) {
    const filter = batterySelect.value;
    const runs = catalog.runs.filter((run) => !filter || String(run.batteryId) === filter);
    runSelect.replaceChildren(...runs.map((run) => {
      const battery = batteryById(run.batteryId);
      const state = t((STATUS[run.status] || [run.status])[0]);
      return new Option(run.name ||
        `${formatDate(run.started)} · ${battery ? battery.label : '?'} · ${run.plan || t('no plan')} · ${state}`, run.id);
    }));
    if (!runs.length) runSelect.append(new Option(t('No test runs available'), ''));
    if (preferred && runs.some((run) => run.id === preferred)) runSelect.value = preferred;
    button('load').disabled = !runs.length;
  }

  async function loadCatalog(preferredRun) {
    catalog = await Engine.api('GET', '/api/db/runs');
    catalog.batteries = catalog.batteries || [];
    catalog.runs = catalog.runs || [];
    const run = catalog.runs.find((item) => item.id === preferredRun);
    renderBatterySelect(run ? '' : batterySelect.value);
    renderRunSelect(preferredRun);
  }

  function renderSummary(details) {
    const run = details.run || {};
    const last = details.last || {};
    $('battery-label').textContent = run.batteryLabel || '–';
    $('battery-detail').textContent = [run.manufacturer, run.serial].filter(Boolean).join(' · ') || '–';
    $('battery-nominal').textContent = typeof run.nominalAh === 'number' ? t('Nominal capacity {p0} Ah', { p0: run.nominalAh }) : '–';
    $('current').textContent = fmt(last.current, 2);
    $('voltage').textContent = fmt(last.voltage, 3);
    $('capacity').textContent = fmt(last.capacity, 3);
    const [label, badge] = STATUS[run.status] || [run.status || '–', ''];
    $('status').className = `badge ${badge}`;
    $('status').textContent = t(label);
    $('step').textContent = t('Step {p0} / cycle {p1}', { p0: run.currentStep ?? '–', p1: run.cyclePass ?? '–' });
    $('run-title').textContent = run.name ||
      (run.started ? t('{p0} · Started {p1}', { p0: run.plan || t('no plan'), p1: formatDate(run.started) }) +
        (run.ended ? t(' · Ended {p0}', { p0: formatDate(run.ended) }) : '') : '');
  }

  function renderSegments(segments) {
    const body = $('segments');
    if (!segments.length) {
      body.replaceChildren(el('tr', null, el('td', { colspan: 11, class: 'muted', text: t('No segments saved.') })));
      return;
    }
    body.replaceChildren(...segments.map((segment) => {
      const info = modeInfo(segment.mode);
      const duration = Number.isFinite(segment.endMs) && Number.isFinite(segment.startMs)
        ? segment.endMs - segment.startMs : segment.endUptime - segment.startUptime;
      return el('tr', null,
        el('td', { text: segment.n }), el('td', null, el('span', { class: `badge ${info.badge}`, text: t(info.label) })),
        el('td', { text: segment.step ?? '–' }), el('td', { text: segment.cycle ?? '–' }),
        el('td', { class: 'num', text: fmt(segment.sp1, 2) }), el('td', { class: 'num', text: fmt(segment.sp2, 2) }),
        el('td', { class: 'num', text: fmt(segment.sp3, 2) }), el('td', { class: 'num', text: segment.samples ?? 0 }),
        el('td', { class: 'num', text: fmt(segment.capacityAh, 3) }),
        el('td', { text: Number.isFinite(segment.startMs) ? new Date(segment.startMs).toLocaleString() : '–' }),
        el('td', { class: 'num', text: formatDuration(duration) }));
    }));
  }

  /* Relative hours from run start; prefers wall-clock time, falls back to device uptime. */
  function timeAxis(points) {
    const useEpoch = points.length > 0 && points.every((point) => point[2] !== null);
    const index = useEpoch ? 2 : 1;
    const origin = points.length ? points[0][index] : 0;
    return (point) => (point[index] - origin) / 3600000;
  }

  function destroyCharts() {
    for (const chart of Object.values(charts)) chart.destroy();
    charts = {};
  }

  function renderCharts(Chart, details, series) {
    destroyCharts();
    const css = getComputedStyle(document.documentElement);
    Chart.defaults.color = css.getPropertyValue('--muted').trim() || '#637083';
    Chart.defaults.borderColor = css.getPropertyValue('--border').trim() || '#d9dee5';
    const linearX = () => ({
      type: 'linear',
      title: { display: true, text: t('Time since start (h:mm)') },
      ticks: { callback: (value) => hoursLabel(value), maxTicksLimit: 12 },
    });
    const tooltipTitle = (items) => (items.length ? `t = ${hoursLabel(items[0].parsed.x)} h` : '');
    const segments = details.segments || [];
    const points = series.points || [];
    const toX = timeAxis(points);
    const bySegment = new Map();
    for (const point of points) {
      if (!bySegment.has(point[0])) bySegment.set(point[0], []);
      bySegment.get(point[0]).push(point);
    }
    const info = new Map(segments.map((segment) => [segment.n, segment]));
    const viData = [];
    const capData = [];
    let colorIndex = 0;
    for (const [number, list] of bySegment) {
      const segment = info.get(number) || {};
      const name = `S${number} ${t(modeInfo(segment.mode).label)}`;
      const tone = color(colorIndex++);
      viData.push({ label: `U · ${name}`, yAxisID: 'u', borderColor: tone, backgroundColor: tone, borderWidth: 1.5,
        pointRadius: 0, data: list.map((point) => ({ x: toX(point), y: point[4] })) });
      viData.push({ label: `I · ${name}`, yAxisID: 'i', borderColor: tone, backgroundColor: tone, borderWidth: 1.2,
        borderDash: [6, 4], pointRadius: 0, data: list.map((point) => ({ x: toX(point), y: point[3] })) });
      if (segment.mode !== 'WAIT') {
        capData.push({ label: name, borderColor: tone, backgroundColor: `${tone}33`, fill: 'origin', borderWidth: 1.5,
          pointRadius: 0, data: list.map((point) => ({ x: toX(point), y: point[5] })) });
      }
    }
    const common = {
      parsing: false, normalized: true, animation: false, maintainAspectRatio: false, responsive: true,
      interaction: { mode: 'nearest', axis: 'x', intersect: false },
    };
    const legend = { position: 'bottom', labels: { boxWidth: 12, font: { size: 10 } } };
    const canvas = (name) => root.querySelector(`[data-chart="${name}"]`);
    charts.vi = new Chart(canvas('vi'), {
      type: 'line',
      data: { datasets: viData },
      options: { ...common,
        scales: {
          x: linearX(),
          u: { type: 'linear', position: 'left', title: { display: true, text: t('Voltage (V)') } },
          i: { type: 'linear', position: 'right', title: { display: true, text: t('Current (A)') }, grid: { drawOnChartArea: false } },
        },
        plugins: { legend, tooltip: { callbacks: { title: tooltipTitle } } } },
    });
    charts.cap = new Chart(canvas('cap'), {
      type: 'line',
      data: { datasets: capData },
      options: { ...common,
        scales: { x: linearX(), y: { beginAtZero: true, title: { display: true, text: t('Capacity (Ah)') } } },
        plugins: { legend, tooltip: { callbacks: { title: tooltipTitle } } } },
    });
    const bars = segments.filter((segment) => segment.mode !== 'WAIT');
    charts.bar = new Chart(canvas('bar'), {
      type: 'bar',
      data: {
        labels: bars.map((segment) => `S${segment.n} ${t(modeInfo(segment.mode).label)} Z${segment.cycle ?? '–'}`),
        datasets: [{ label: t('Capacity (Ah)'), data: bars.map((segment) => segment.capacityAh ?? 0),
          backgroundColor: bars.map((segment) => (String(segment.mode).startsWith('D-') ? '#dc3545' : '#198754')) }],
      },
      options: { animation: false, maintainAspectRatio: false, responsive: true,
        scales: { y: { beginAtZero: true, title: { display: true, text: 'Ah' } } }, plugins: { legend: { display: false } } },
    });
    $('sample-info').textContent = series.stride > 1
      ? t('{p0} of {p1} samples displayed (every {p2})', { p0: points.length, p1: series.total, p2: series.stride })
      : t('{p0} samples', { p0: points.length });
  }

  function scheduleRefresh(details) {
    clearTimeout(refreshTimer);
    refreshTimer = 0;
    if (details?.run?.status === 'RUNNING') {
      refreshTimer = setTimeout(() => {
        if (!root.hidden && document.visibilityState === 'visible') loadRun(currentRunId, true);
        else scheduleRefresh(details);
      }, REFRESH_MS);
    }
  }

  async function loadRun(runId, silent = false) {
    if (!runId || busy) return;
    busy = true;
    button('load').disabled = true;
    if (!silent) message('Loading measurements from the SD card …', 'info');
    try {
      const id = encodeURIComponent(runId);
      const [Chart, details, series] = await Promise.all([
        loadChartLibrary(),
        Engine.api('GET', `/api/db/run?id=${id}`),
        Engine.api('GET', `/api/db/measurements?id=${id}&max=${MAX_POINTS}`),
      ]);
      currentRunId = runId;
      renderSummary(details);
      renderSegments(details.segments || []);
      renderCharts(Chart, details, series);
      message('');
      scheduleRefresh(details);
    } catch (error) {
      message(t('Could not load measurements: {p0}', { p0: error.message }), 'danger');
    } finally {
      busy = false;
      button('load').disabled = !runSelect.value;
    }
  }

  async function refreshCatalog(preferredRun) {
    if (catalogBusy) return false;
    catalogBusy = true;
    try {
      await loadCatalog(preferredRun || runSelect.value);
      message(catalog.runs.length ? '' : 'No test runs in the database yet.', 'info');
      return true;
    } catch (error) {
      message(t('Could not read test runs: {p0}', { p0: error.message }), 'danger');
      setTimeout(() => refreshCatalog(), REFRESH_MS);
      return false;
    } finally {
      catalogBusy = false;
    }
  }

  batterySelect.addEventListener('change', () => renderRunSelect());
  runSelect.addEventListener('change', () => { button('load').disabled = !runSelect.value; });
  button('load').addEventListener('click', () => loadRun(runSelect.value));
  button('refresh').addEventListener('click', () => refreshCatalog());
  /* Sent by the test run page after a rename or (multi-)delete. */
  window.addEventListener('ebct-runs-changed', async (event) => {
    const ids = event.detail.ids || [event.detail.id];
    if (event.detail.action === 'delete' && ids.includes(currentRunId)) {
      clearTimeout(refreshTimer);
      currentRunId = '';
      destroyCharts();
      renderSummary({});
      renderSegments([]);
    }
    await refreshCatalog();
    if (event.detail.action === 'rename' && event.detail.id === currentRunId) loadRun(currentRunId);
  });

  (async () => {
    if (await refreshCatalog() && catalog.runs.length) await loadRun(runSelect.value);
  })();
});
