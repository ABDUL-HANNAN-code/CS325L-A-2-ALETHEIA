/* SPDX-License-Identifier: GPL-3.0-or-later */
"use strict";

const $ = (sel, root = document) => root.querySelector(sel);
const state = { name: null, data: null, timer: null, busy: false };

const esc = (value) =>
  String(value ?? "").replace(/[&<>"']/g, (ch) => ({
    "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;",
  }[ch]));

function bytes(n) {
  n = Number(n) || 0;
  const units = ["B", "KiB", "MiB", "GiB", "TiB"];
  let i = 0;
  while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i === 0 ? 0 : 1)} ${units[i]}`;
}

function toast(message, kind = "") {
  const el = $("#toast");
  el.textContent = message;
  el.className = `toast ${kind}`;
  el.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { el.hidden = true; }, 4200);
}

async function getJSON(url) {
  const res = await fetch(url, { headers: { Accept: "application/json" } });
  const body = await res.json().catch(() => ({ ok: false, error: "invalid response" }));
  if (!res.ok) throw new Error(body.error || `HTTP ${res.status}`);
  return body;
}

async function postJSON(url, payload) {
  const res = await fetch(url, {
    method: "POST",
    headers: { "Content-Type": "application/json", "X-Aletheia": "1" },
    body: JSON.stringify(payload),
  });
  const body = await res.json().catch(() => ({ ok: false, error: "invalid response" }));
  if (!res.ok) throw new Error(body.error || `HTTP ${res.status}`);
  return body;
}

function setProgress(p) {
  const pct = Math.max(0, Math.min(100, Number(p.percent) || 0));
  $("#progress-bar").style.width = `${pct}%`;
  $("#progress-text").textContent = `${p.status || "idle"} · ${pct.toFixed(0)}%`;
  $("#progress-bytes").textContent =
    p.total ? `${bytes(p.bytes)} / ${bytes(p.total)}` : "";
}

function show(el, text) {
  el.textContent = text;
  el.hidden = !text;
}

function chainClass(chain) {
  return chain && chain.valid ? "ok" : "bad";
}

function eventClass(event) {
  if (/MISMATCH|FAILED|BROKEN/.test(event)) return "bad";
  if (/PARTIAL/.test(event)) return "warn";
  return "";
}

function render(data) {
  const c = data.case;
  $("#case-title").textContent = c.case_id;
  $("#case-meta").innerHTML =
    `${esc(c.examiner)} · created ${esc(c.created_at)} · chain ${esc(c.chain_algo || "A")} · <code>${esc(c.root)}</code>`;

  const sum = data.summary || {};
  $("#stat-evidence").textContent = sum.evidence_count ?? data.evidence.length;
  $("#stat-verified").textContent = sum.verified ?? 0;
  $("#stat-mismatch").textContent = sum.mismatched ?? 0;
  $("#stat-custody").textContent = data.custody.length;

  const chain = data.chain;
  const badge = $("#chain-badge");
  badge.textContent = chain.valid
    ? `chain valid · ${chain.algo || c.chain_algo || "A"}`
    : `chain broken @ ${chain.broken_seq}`;
  badge.className = `pill ${chain.valid ? "ok" : "broken"}`;
  $("#last-checkpoint").textContent = data.last_checkpoint
    ? `checkpoint ${data.last_checkpoint.ts} · ${data.last_checkpoint.result}`
    : "no checkpoint";

  const cl = $("#chain-line");
  cl.className = `chain-line ${chainClass(chain)}`;
  cl.textContent = chain.valid
    ? `Verified hash chain (${chain.algo || "A"}): ${chain.entries} entries, tail ${String(chain.tail).slice(0, 16)}…`
    : `Chain broken at entry ${chain.broken_seq}. Expected ${String(chain.expected).slice(0, 16)}… but found ${String(chain.found).slice(0, 16)}…`;

  const evBody = $("#evidence-body");
  evBody.innerHTML = data.evidence.length
    ? data.evidence.map((ev) => {
        const verified = ev.verified_sha256 || "";
        const match = verified ? (verified === ev.sha256 ? "MATCH" : "MISMATCH") : "";
        return `
        <tr>
          <td><code>${esc(ev.id)}</code><br><small>${esc(ev.label)}</small></td>
          <td>${bytes(ev.size)}<br><small>${esc(ev.acquired_at || "")}</small></td>
          <td><span class="pill ${esc(ev.status)}">${esc(ev.status)}</span>
            ${match ? `<br><span class="pill ${match === "MATCH" ? "ok" : "mismatch"}">${match}</span>` : ""}</td>
          <td class="mono" title="${esc(ev.sha256)}">
            <small>acquired</small><br>${esc(String(ev.sha256 || "").slice(0, 32))}…<br>
            <small>verified</small><br>${verified ? esc(String(verified).slice(0, 32)) + "…" : "—"}</td>
          <td class="mono" title="${esc(ev.blake2b)}">${ev.blake2b ? esc(String(ev.blake2b).slice(0, 24)) + "…" : "—"}</td>
          <td class="mono"><small>source</small> ${esc(ev.source)}<br>
            <small>identity</small> ${esc(ev.source_identity || "—")}<br>
            <span class="pill ${esc(ev.protection || "unprotected")}">${esc(ev.protection || "—")}</span></td>
          <td><button class="btn ghost" data-verify="${esc(ev.id)}"
              ${ev.status === "complete" || ev.status === "verified" || ev.status === "mismatch" ? "" : "disabled"}>Verify</button></td>
        </tr>`;
      }).join("")
    : '<tr><td colspan="7" class="empty">No evidence yet.</td></tr>';

  const cuBody = $("#custody-body");
  cuBody.innerHTML = data.custody.length
    ? data.custody.map((ev) => `
        <tr>
          <td>${esc(ev.seq)}</td>
          <td>${esc(ev.ts)}</td>
          <td>${esc(ev.actor)}</td>
          <td><span class="pill ${eventClass(ev.event) || "neutral"}">${esc(ev.event)}</span></td>
          <td>${esc(ev.subject)}</td>
          <td class="small">${esc(ev.detail)}</td>
          <td class="mono" title="${esc(ev.hash)}">${esc(String(ev.hash).slice(0, 14))}…</td>
        </tr>`).join("")
    : '<tr><td colspan="7" class="empty">No events.</td></tr>';

  const tl = $("#timeline");
  const timeline = data.timeline || [...data.custody].reverse();
  tl.innerHTML = timeline.length
    ? timeline.map((ev) => {
        const cls = eventClass(ev.event);
        return `<li class="${cls}">
          <div class="t-time">${esc(ev.ts)} · ${esc(ev.actor)}</div>
          <div class="t-event">${esc(ev.event)} · ${esc(ev.subject)}</div>
          <div class="t-detail">${esc(ev.detail)}</div>
        </li>`;
      }).join("")
    : '<li class="empty">No events.</li>';

  setProgress(data.progress || { status: "idle", percent: 0 });
}

async function loadCase(name) {
  const body = await getJSON(`/api/case?case=${encodeURIComponent(name)}`);
  state.name = name;
  state.data = body.data;
  localStorage.setItem("aletheia.case", name);
  render(body.data);
}

async function loadCases() {
  const body = await getJSON("/api/cases");
  const select = $("#case-select");
  select.innerHTML = body.cases.length
    ? body.cases.map((c) => `<option value="${esc(c.name)}">${esc(c.case_id)} — ${esc(c.examiner)}</option>`).join("")
    : '<option value="">no cases</option>';

  if (!body.cases.length) {
    $("#case-title").textContent = "No cases found";
    $("#case-meta").innerHTML = "Create one with <code>aletheia init</code>.";
    return;
  }
  const remembered = localStorage.getItem("aletheia.case");
  const pick = body.cases.some((c) => c.name === remembered) ? remembered : body.cases[0].name;
  select.value = pick;
  await loadCase(pick);
}

function startPolling() {
  stopPolling();
  state.timer = setInterval(async () => {
    if (!state.name) return;
    try {
      const body = await getJSON(`/api/progress?case=${encodeURIComponent(state.name)}`);
      setProgress(body.progress);
    } catch { /* keep the last known value */ }
  }, 800);
}

function stopPolling() {
  if (state.timer) clearInterval(state.timer);
  state.timer = null;
}

async function submitAcquisition(event) {
  event.preventDefault();
  if (!state.name) { toast("Select a case first", "bad"); return; }
  if (state.busy) return;
  state.busy = true;
  const button = event.target.querySelector("button[type=submit]");
  button.disabled = true;
  const payload = {
    case: state.name,
    source: $("#acq-source").value.trim(),
    id: $("#acq-id").value.trim(),
    label: $("#acq-label").value.trim(),
    algo: $("#acq-algo").value,
    allow_unprotected: $("#acq-allow").checked,
  };
  show($("#acq-log"), "starting acquisition…");
  startPolling();
  try {
    const res = await postJSON("/api/acquire", payload);
    show($("#acq-log"), [res.stdout, res.stderr].filter(Boolean).join("\n"));
    toast(res.ok ? "Acquisition complete" : "Acquisition failed", res.ok ? "ok" : "bad");
    await loadCase(state.name);
  } catch (err) {
    toast(err.message, "bad");
    show($("#acq-log"), err.message);
  } finally {
    state.busy = false;
    button.disabled = false;
    stopPolling();
  }
}

async function verifyEvidence(id) {
  try {
    toast(`Verifying ${id}…`);
    const res = await postJSON("/api/verify", { case: state.name, id });
    const line = (res.stdout || "").trim();
    toast(res.ok ? `Verified ${id}` : `Mismatch or error for ${id}`, res.ok ? "ok" : "bad");
    show($("#acq-log"), line || res.stderr || "verification finished");
    await loadCase(state.name);
  } catch (err) {
    toast(err.message, "bad");
  }
}

async function checkChain() {
  try {
    const res = await postJSON("/api/check", { case: state.name });
    const line = (res.stdout || res.stderr || "").trim();
    const ok = res.ok && line.includes("valid");
    toast(ok ? "Custody chain is valid" : "Custody chain is broken", ok ? "ok" : "bad");
    const el = $("#chain-line");
    el.className = `chain-line ${ok ? "ok" : "bad"}`;
    el.textContent = line || "no output";
    await loadCase(state.name);
  } catch (err) {
    toast(err.message, "bad");
  }
}

async function startDaemon() {
  try {
    const res = await postJSON("/api/daemon", { case: state.name, interval: 30 });
    toast(`Custody daemon started (pid ${res.pid})`, "ok");
  } catch (err) {
    toast(err.message, "bad");
  }
}

async function protect(action) {
  const device = $("#protect-device").value.trim();
  if (!device) { toast("Enter a device path", "bad"); return; }
  try {
    const res = await postJSON("/api/protect", { device, action, case: state.name });
    show($("#protect-log"), [res.stdout, res.stderr].filter(Boolean).join("\n"));
    toast(res.ok ? `Protection ${action} issued` : `Protection ${action} failed`, res.ok ? "ok" : "bad");
    await loadCase(state.name);
  } catch (err) {
    toast(err.message, "bad");
  }
}

async function previewReport() {
  try {
    const res = await fetch(`/api/report?case=${encodeURIComponent(state.name)}&format=json`);
    const text = await res.text();
    show($("#report-preview"), text.slice(0, 12000));
  } catch (err) {
    toast(err.message, "bad");
  }
}

window.addEventListener("DOMContentLoaded", async () => {
  $("#case-select").addEventListener("change", (e) => {
    if (e.target.value) loadCase(e.target.value).catch((err) => toast(err.message, "bad"));
  });
  $("#refresh").addEventListener("click", () => {
    loadCases().catch((err) => toast(err.message, "bad"));
  });
  $("#acq-form").addEventListener("submit", submitAcquisition);
  $("#evidence-body").addEventListener("click", (e) => {
    const id = e.target.getAttribute("data-verify");
    if (id) verifyEvidence(id);
  });
  $("#check-chain").addEventListener("click", checkChain);
  $("#start-daemon").addEventListener("click", startDaemon);
  document.querySelectorAll("[data-protect]").forEach((btn) => {
    btn.addEventListener("click", () => protect(btn.getAttribute("data-protect")));
  });
  document.querySelectorAll("[data-report]").forEach((btn) => {
    btn.addEventListener("click", () => {
      const format = btn.getAttribute("data-report");
      window.location.href = `/api/report?case=${encodeURIComponent(state.name)}&format=${format}&download=1`;
    });
  });
  $("#preview-report").addEventListener("click", previewReport);

  try {
    await loadCases();
    if (state.name) startPolling();
  } catch (err) {
    toast(err.message, "bad");
  }
});
