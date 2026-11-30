// SPDX-FileCopyrightText: 2026 Thomas Stoll
// SPDX-License-Identifier: Apache-2.0

"use strict";

(() => {
  const FRAME_START = 0xFA;
  const FRAME_END = 0xF8;
  const FLAG_RX_ERROR = 1;
  const FLAG_WRITE_FAILED = 2;
  const FLAG_INJECTED = 4;
  const VIEW_LIMIT = 2000;
  const DIRECTIONS = ["Tester → PC", "PC → Tester"];
  const INJECTED_DIRECTIONS = ["EBCTester → PC", "EBCTester → Tester"];
  const SOURCES = ["Tester (UART1)", "PC dongle (UART2)"];
  const COMMANDS = { 0x01: "discharge CC", 0x02: "stop", 0x05: "connect", 0x06: "disconnect",
    0x11: "discharge CP", 0x21: "charge CV" };
  const MODES = { 0x00: "D-CC stopped", 0x01: "D-CP stopped", 0x02: "C-CV stopped",
    0x0A: "D-CC active", 0x0B: "D-CP active", 0x0C: "C-CV active",
    0x14: "D-CC completed", 0x15: "D-CP completed", 0x16: "C-CV completed" };
  const hexByte = value => value.toString(16).toUpperCase().padStart(2, "0");
  const xor = (bytes, from, to) => bytes.slice(from, to + 1).reduce((sum, value) => sum ^ value, 0);

  function parseHex(hex) {
    const bytes = [];
    for (let i = 0; i + 1 < hex.length; i += 2) bytes.push(parseInt(hex.slice(i, i + 2), 16));
    return bytes;
  }

  /* Describes one log line; frames are recognized independently of the direction. */
  function interpret(bytes) {
    const framed = bytes[0] === FRAME_START && bytes[bytes.length - 1] === FRAME_END;
    if (framed && bytes.length === 19) {
      const checksum = xor(bytes, 1, 16);
      const valid = bytes[17] === checksum || ((checksum & 0xF0) === 0xF0 && bytes[17] === (checksum & 0x0F));
      const mode = bytes[1];
      let text = `Status frame, mode 0x${hexByte(mode)}${MODES[mode] ? ` (${MODES[mode]})` : ""}, ident ${bytes[16] % 100}`;
      const auxiliary = (mode >= 0x64 && mode <= 0x66) || (mode >= 0x6E && mode <= 0x70);
      if (!auxiliary) {
        const current = (bytes[2] * 240 + bytes[3]) * 0.01;
        const voltage = (bytes[4] * 240 + bytes[5]) * 0.001;
        text += `, U ${voltage.toFixed(3)} V, I ${current.toFixed(2)} A`;
      }
      return { text: valid ? text : `${text}, CHECKSUM ERROR`, ok: valid };
    }
    if (framed && bytes.length === 10) {
      const valid = bytes[8] === xor(bytes, 1, 7);
      const command = bytes[1];
      const params = [2, 4, 6].map(i => bytes[i] * 240 + bytes[i + 1]).join("/");
      const name = COMMANDS[command] ? ` (${COMMANDS[command]})` : "";
      const text = `Command 0x${hexByte(command)}${name}, parameters ${params}`;
      return { text: valid ? text : `${text}, CHECKSUM ERROR`, ok: valid };
    }
    if (framed) return { text: `Frame with unexpected length ${bytes.length}`, ok: false };
    if (bytes[0] === FRAME_START) return { text: "Incomplete frame (no end marker)", ok: false };
    return { text: "Bytes without frame start", ok: false };
  }

  /* Merges a server response into the local line list; the newest line may have grown. */
  function merge(lines, entries) {
    for (const entry of entries) {
      const line = { ...entry, bytes: parseHex(entry.hex) };
      const index = lines.length - 1;
      if (index >= 0 && lines[index].seq === entry.seq) lines[index] = line;
      else if (index < 0 || entry.seq > lines[index].seq) lines.push(line);
    }
    if (lines.length > VIEW_LIMIT) lines.splice(0, lines.length - VIEW_LIMIT);
    return lines;
  }

  function flagText(flags) {
    const parts = [];
    if (flags & FLAG_RX_ERROR) parts.push("RX error");
    if (flags & FLAG_WRITE_FAILED) parts.push("write failed");
    return parts.join(", ");
  }

  function formatLine(line, previous) {
    const delta = previous ? ((line.us - previous.us) / 1000).toFixed(1) : "";
    const injected = (line.flags & FLAG_INJECTED) !== 0;
    let info = interpret(line.bytes);
    if (injected && line.bytes[0] !== FRAME_START) {
      const text = String.fromCharCode(...line.bytes).replace(/[^\x20-\x7E]/g, "").trim();
      info = { text: `Test text "${text}"`, ok: true };
    }
    if (injected) info = { ...info, text: `Diagnostic test: ${info.text}` };
    const flags = flagText(line.flags);
    const directions = injected ? INJECTED_DIRECTIONS : DIRECTIONS;
    return [String(line.seq), (line.us / 1e6).toFixed(3), delta, directions[line.dir] || "?",
      String(line.bytes.length), line.bytes.map(hexByte).join(" "),
      flags ? `${flags}; ${info.text}` : info.text, info.ok && !flags];
  }

  globalThis.EbcBridgeLog = { interpret, merge, formatLine, parseHex };
  const $ = id => document.getElementById(id);
  if (!$("bridge-log")) return;

  let lines = [];
  let since = 0;
  let paused = false;
  let gapNotice = "";

  function showMessage(text, kind = "info") {
    $("bridge-message").className = `alert alert-${kind}${text ? "" : " d-none"}`;
    $("bridge-message").textContent = I18n.message(text || "");
  }

  function testResult(text, kind) {
    $("bridge-test-result").className = `small mt-2 mb-0 text-${kind}`;
    $("bridge-test-result").textContent = I18n.message(text);
  }

  function cell(row, text) {
    const td = document.createElement("td");
    td.textContent = text;
    row.append(td);
  }

  function renderLog() {
    const body = $("bridge-log");
    const container = body.closest(".table-responsive");
    const follow = container ? container.scrollHeight - container.scrollTop - container.clientHeight < 40 : true;
    body.replaceChildren();
    lines.forEach((line, index) => {
      const values = formatLine(line, lines[index - 1]);
      const row = document.createElement("tr");
      row.className = values[7] ? "" : "table-warning";
      values.slice(0, 7).forEach(value => cell(row, value));
      body.append(row);
    });
    if (follow && container) container.scrollTop = container.scrollHeight;
  }

  function renderStatus(data) {
    $("bridge-state").textContent = data.active ? (paused ? "Paused" : "Active") : "Inactive";
    $("bridge-state").className = `badge fs-6 text-bg-${data.active ? (paused ? "warning" : "success") : "secondary"}`;
    const uart = item => item ? `${item.baud} baud 8O1, TX GPIO ${item.tx}, RX GPIO ${item.rx}` : "-";
    $("bridge-uart-tester").textContent = uart(data.uart?.tester);
    $("bridge-uart-dongle").textContent = uart(data.uart?.dongle);
    /* Index 0 is the RX pin receiving from the tester, index 1 the RX pin receiving from the dongle. */
    const level = value => value === 1 ? I18n.message("high (idle level, OK)")
      : value === 0 ? I18n.message("low (no signal, unpowered dongle or swapped TX/RX?)") : "-";
    $("bridge-level-tester").textContent = level(data.rxLevel?.[0]);
    $("bridge-level-dongle").textContent = level(data.rxLevel?.[1]);
    $("bridge-level-tester").className = `col-7${data.rxLevel?.[0] === 0 ? " text-danger" : ""}`;
    $("bridge-level-dongle").className = `col-7${data.rxLevel?.[1] === 0 ? " text-danger" : ""}`;
    document.querySelectorAll("[data-bridge-test]").forEach(button => { button.disabled = !data.active; });
    const body = $("bridge-counters");
    body.replaceChildren();
    (data.counters || []).forEach((counter, index) => {
      const row = document.createElement("tr");
      [SOURCES[index], counter.bytes, counter.parityErrors, counter.frameErrors, counter.overflows,
        counter.breaks, counter.writeErrors].forEach(value => cell(row, String(value)));
      body.append(row);
    });
  }

  async function poll() {
    try {
      let data;
      do {
        const response = await fetch(`/api/tester/bridge/log?since=${since}`,
          { cache: "no-store", credentials: "same-origin" });
        if (!response.ok) throw new Error(await response.text() || `HTTP ${response.status}`);
        data = await response.json();
        if (data.nextSeq < since) {
          lines = [];
          since = 0;
          gapNotice = "The device restarted; the log starts again.";
          continue;
        }
        if (since > 0 && data.oldestSeq > since) {
          gapNotice = `Lines ${since}–${data.oldestSeq - 1} were overwritten on the device before they could be shown.`;
        }
        merge(lines, data.entries || []);
        if (data.entries?.length) since = data.entries[data.entries.length - 1].seq;
        else since = Math.max(since, data.oldestSeq);
      } while (data.more);
      renderStatus(data);
      if (!data.active) showMessage("The bridge is not active. Enable it under Settings → EBC tester and restart.", "warning");
      else showMessage(gapNotice, "warning");
      if (!paused) renderLog();
    } catch (error) {
      showMessage(error.message, "danger");
    } finally {
      setTimeout(poll, document.hidden ? 2000 : 500);
    }
  }

  $("bridge-pause").addEventListener("click", () => {
    paused = !paused;
    $("bridge-pause").textContent = paused ? "Resume" : "Pause";
    if (!paused) renderLog();
  });
  $("bridge-clear").addEventListener("click", () => {
    lines = [];
    gapNotice = "";
    renderLog();
  });
  $("bridge-download").addEventListener("click", () => {
    const header = "seq\ttime_s\tdelta_ms\tdirection\tbytes\thex\tinterpretation";
    const text = [header, ...lines.map((line, index) =>
      formatLine(line, lines[index - 1]).slice(0, 7).join("\t"))].join("\n");
    const link = document.createElement("a");
    link.href = URL.createObjectURL(new Blob([text + "\n"], { type: "text/plain" }));
    link.download = "ebc-bridge-log.tsv";
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
  });
  document.querySelectorAll("[data-bridge-test]").forEach(button => button.addEventListener("click", async () => {
    button.disabled = true;
    try {
      const status = await fetch("/api/status", { cache: "no-store", credentials: "same-origin" });
      if (!status.ok) throw new Error(`Status HTTP ${status.status}`);
      const response = await fetch("/api/tester/bridge/test", {
        method: "POST", cache: "no-store", credentials: "same-origin",
        headers: { "Content-Type": "application/json", "X-CSRF-Token": (await status.json()).csrfToken || "" },
        body: JSON.stringify({ action: button.dataset.bridgeTest }) });
      const text = await response.text();
      if (!response.ok) throw new Error(text || `HTTP ${response.status}`);
      testResult(text, "success");
    } catch (error) {
      testResult(error.message, "danger");
    } finally {
      button.disabled = false;
    }
  }));
  void poll();
})();
