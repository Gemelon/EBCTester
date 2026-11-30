// SPDX-FileCopyrightText: 2026 Thomas Stoll
// SPDX-License-Identifier: Apache-2.0

"use strict";

(() => {
  const $ = id => document.getElementById(id);
  const loaded = { model: false, bridge: false };
  let submitting = false;
  let latestStatus = null;

  function showMessage(text, kind = "info") {
    $("tester-message").className = `alert alert-${kind}${text ? "" : " d-none"}`;
    $("tester-message").textContent = I18n.message(text || "");
  }

  function updateControls() {
    const busy = submitting || !latestStatus || latestStatus.controlsBusy || latestStatus.recorder?.active;
    $("tester-model").disabled = Boolean(busy);
    $("tester-model-save").disabled = Boolean(busy);
    $("tester-bridge").disabled = Boolean(busy);
    $("tester-bridge-save").disabled = Boolean(busy);
  }

  function render(status) {
    latestStatus = status;
    if (!loaded.model) {
      $("tester-model").value = status.link?.hasModel ? String(status.link.model) : "";
      loaded.model = true;
    }
    if (!loaded.bridge) {
      $("tester-bridge").checked = Boolean(status.bridgeEnabled);
      loaded.bridge = true;
    }
    const error = status.link?.error || "";
    $("tester-model-error").textContent = I18n.message(error);
    $("tester-model-error").classList.toggle("d-none", !error);
    updateControls();
  }

  async function refresh() {
    try {
      const response = await fetch("/api/tester/status", { cache: "no-store", credentials: "same-origin" });
      if (!response.ok) throw new Error(await response.text() || `HTTP ${response.status}`);
      const status = await response.json();
      document.dispatchEvent(new CustomEvent("tester-status", { detail: status }));
    } catch (error) {
      latestStatus = null;
      updateControls();
      showMessage(error.message, "danger");
    }
  }

  async function save(section, payload) {
    if (submitting || !latestStatus || $(`tester-${section}-save`).disabled) return;
    submitting = true;
    updateControls();
    try {
      const headers = await WebAuth.settingsHeaders();
      if (headers === null) return;
      const statusResponse = await fetch("/api/status", { cache: "no-store", credentials: "same-origin" });
      if (!statusResponse.ok) throw new Error(`Status HTTP ${statusResponse.status}`);
      const response = await fetch(`/api/tester/${section}`, {
        method: "POST", credentials: "same-origin",
        headers: { ...headers, "Content-Type": "application/json",
          "X-CSRF-Token": (await statusResponse.json()).csrfToken || "" },
        body: JSON.stringify(payload),
      });
      const text = await response.text();
      if (!response.ok) throw new Error(text || `HTTP ${response.status}`);
      loaded[section] = false;
      showMessage(text, "success");
      await refresh();
    } catch (error) {
      showMessage(error.message, "danger");
    } finally {
      submitting = false;
      updateControls();
    }
  }
  $("tester-model-form").addEventListener("submit", event => {
    event.preventDefault();
    return save("model", { model: Number($("tester-model").value) });
  });
  $("tester-bridge-form").addEventListener("submit", event => {
    event.preventDefault();
    return save("bridge", { enabled: $("tester-bridge").checked });
  });
  document.addEventListener("tester-status", event => render(event.detail));
  document.addEventListener("tester-status-error", () => {
    latestStatus = null;
    updateControls();
  });
  updateControls();
  void refresh();
})();
