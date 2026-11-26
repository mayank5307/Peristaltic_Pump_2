#ifndef INDEX_HTML_H
#define INDEX_HTML_H

#include <Arduino.h>

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DFA Pump Settings</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --accent:#0ea5e9; --ok:#22c55e; --danger:#ef4444; --txt:#f8fafc; --muted:#94a3b8; }
  body { font-family:system-ui,-apple-system,sans-serif; background:var(--bg); color:var(--txt); margin:0; padding:16px; }
  .wrap { max-width:980px; margin:0 auto; display:grid; gap:16px; }
  .card { background:var(--card); border-radius:10px; padding:16px; border:1px solid #334155; }
  h2, h3, h4 { margin:0 0 10px 0; font-weight:600; }
  .status-bar { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:10px; background:#0284c722; border:1px solid var(--accent); padding:12px 16px; border-radius:8px; }
  .badge { padding:5px 12px; border-radius:99px; font-weight:700; font-size:12px; background:#334155; }
  .badge.unlocked { background:#16a34a33; color:#4ade80; border:1px solid #22c55e; }
  .badge.locked { background:#dc262633; color:#fca5a5; border:1px solid #ef4444; }
  .cfg-grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(175px,1fr)); gap:12px; margin-top:8px; }
  label { display:block; font-size:12px; color:var(--muted); margin-bottom:4px; text-transform:uppercase; letter-spacing:0.04em; }
  select, input.std-input {
    width:100%; box-sizing:border-box; padding:8px 10px; border-radius:6px;
    border:1px solid #475569; background:#0f172a; color:var(--txt); font-size:14px;
  }
  select:disabled, input.std-input:disabled { opacity:0.6; cursor:not-allowed; }
  table { width:100%; border-collapse:collapse; font-size:14px; margin-top:8px; }
  th, td { text-align:left; padding:8px 6px; border-bottom:1px solid #334155; vertical-align:middle; }
  th { color:var(--muted); font-size:12px; text-transform:uppercase; letter-spacing:0.04em; }
  .cell-input {
    width:100%; box-sizing:border-box; padding:6px 8px; border-radius:5px;
    border:1px solid transparent; background:transparent; color:var(--txt);
    font-size:14px; font-family:inherit; transition:border 0.15s, background 0.15s;
  }
  .cell-input:hover:not(:disabled) { border-color:#475569; background:#0f172a88; cursor:pointer; }
  .cell-input:focus:not(:disabled) { border-color:var(--accent); background:#0f172a; outline:none; cursor:text; }
  .cell-input:disabled { opacity:0.6; cursor:not-allowed; }
  button { padding:9px 14px; border:none; border-radius:6px; font-weight:600; cursor:pointer; color:#fff; background:var(--accent); transition:opacity 0.15s; }
  button:disabled { opacity:0.4; cursor:not-allowed; }
  button.ok { background:var(--ok); }
  button.danger { background:var(--danger); }
  button.secondary { background:#475569; }
  .table-footer { margin-top:14px; display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:10px; }
  .csv-actions { display:flex; flex-wrap:wrap; gap:8px; }
  .toast { font-size:13px; color:#4ade80; font-weight:600; opacity:0; transition:opacity 0.2s; }
  .toast.show { opacity:1; }
  .sub-note { font-size:12px; color:var(--muted); margin-top:6px; }
</style>
</head>
<body>
<div class="wrap">
  <!-- Header Card -->
  <div class="card">
    <div class="status-bar">
      <div>
        <div style="font-size:20px;font-weight:700;">DFA Pump Settings</div>
        <div id="stText" style="color:var(--muted);font-size:13px;margin-top:2px;">Connecting to pump...</div>
      </div>
      <div>
        <span id="lockBadge" class="badge unlocked">UNLOCKED (Web Editing Active)</span>
      </div>
    </div>
  </div>

  <!-- Top Card: Inline-Editable Liquid Preset Table -->
  <div class="card">
    <div style="display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px;">
      <h3 style="margin:0;">Liquid Preset Table (Click Any Value to Edit)</h3>
      <span id="saveToast" class="toast">Saved to Pump Flash</span>
    </div>

    <div style="overflow-x:auto;margin-top:8px;">
      <table>
        <thead>
          <tr>
            <th style="width:40px;">#</th>
            <th style="min-width:160px;">Liquid Name</th>
            <th style="width:110px;">Vol (mL)</th>
            <th style="width:100px;">Bottles</th>
            <th style="width:110px;">Pause (s)</th>
            <th style="width:125px;">Steps/mL</th>
            <th style="width:115px;text-align:right;">Action</th>
          </tr>
        </thead>
        <tbody id="presetBody"></tbody>
      </table>
    </div>

    <!-- Bottom Bar: Add New Slot + CSV Backup & Restore -->
    <div class="table-footer">
      <button id="addSlotBtn" class="ok" onclick="addNewSlot()">+ Add New Slot</button>
      <div class="csv-actions">
        <button id="downloadCsvBtn" class="secondary" onclick="downloadCSV()">&#8681; Download Table (CSV)</button>
        <button id="uploadCsvBtn" class="secondary" onclick="triggerUploadCSV()">&#8679; Upload Table (CSV)</button>
        <input type="file" id="csvFileInput" accept=".csv,text/csv" style="display:none;" onchange="uploadCSV(event)">
      </div>
    </div>
  </div>

  <!-- Bottom Card: Priming, Dosing Direction, Accel/Decel & Linear RPM-mL Correlation -->
  <div class="card">
    <h3>Priming &amp; Motion Profile Settings</h3>
    <div class="cfg-grid">
      <div>
        <label>Priming Speed (10 - 200 RPM)</label>
        <input class="std-input sys-field" type="number" id="primeRpm" min="10" max="200" value="180"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
      <div>
        <label>Priming Direction</label>
        <select class="sys-field" id="primeDir" onchange="saveSysSettings()">
          <option value="1">Clockwise (CW)</option>
          <option value="0">Counter-Clockwise (CCW)</option>
        </select>
      </div>
      <div>
        <label>Filling Direction (Dosing)</label>
        <select class="sys-field" id="doseDir" onchange="saveSysSettings()">
          <option value="1">Clockwise (CW)</option>
          <option value="0">Counter-Clockwise (CCW)</option>
        </select>
      </div>
      <div>
        <label>Acceleration Pick-Up (RPM/s)</label>
        <input class="std-input sys-field" type="number" id="accelRate" min="10" max="1000" step="10" value="150"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
      <div>
        <label>Deceleration Brake (RPM/s)</label>
        <input class="std-input sys-field" type="number" id="decelRate" min="10" max="1000" step="10" value="150"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
    </div>

    <h4 style="margin-top:18px;">Linear RPM-to-mL Correlation (Auto-Calculates Dosing Speed, Max 200 RPM)</h4>
    <div class="cfg-grid">
      <div>
        <label>Low Point Volume (mL)</label>
        <input class="std-input sys-field" type="number" id="mapVolLow" min="0.5" max="500" step="0.5" value="2.0"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
      <div>
        <label>Low Point Speed (RPM)</label>
        <input class="std-input sys-field" type="number" id="mapRpmLow" min="10" max="200" value="50"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
      <div>
        <label>High Point Volume (mL)</label>
        <input class="std-input sys-field" type="number" id="mapVolHigh" min="0.5" max="500" step="0.5" value="10.0"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
      <div>
        <label>High Point Speed (RPM)</label>
        <input class="std-input sys-field" type="number" id="mapRpmHigh" min="10" max="200" value="200"
          onchange="saveSysSettings()" onkeydown="if(event.key==='Enter') this.blur()">
      </div>
    </div>
    <div id="curvePreview" class="sub-note">Linear Curve: 2.0 mL = 50 RPM | 6.0 mL = 125 RPM | 10.0 mL = 200 RPM</div>
  </div>
</div>

<script>
let cachedPresets = [];
let canEdit = true;
let initialLoaded = false;

function showToast(msg) {
  const t = document.getElementById('saveToast');
  t.innerText = msg || 'Saved to Pump Flash';
  t.classList.add('show');
  setTimeout(() => t.classList.remove('show'), 2200);
}

function calcLinearRpmJS(vol) {
  const v1 = parseFloat(document.getElementById('mapVolLow').value) || 2.0;
  const r1 = parseFloat(document.getElementById('mapRpmLow').value) || 50;
  const v2 = parseFloat(document.getElementById('mapVolHigh').value) || 10.0;
  const r2 = parseFloat(document.getElementById('mapRpmHigh').value) || 200;
  let rpm = r2;
  if (Math.abs(v2 - v1) >= 0.01) {
    rpm = r1 + ((vol - v1) / (v2 - v1)) * (r2 - r1);
  }
  rpm = Math.round(rpm);
  if (rpm < 10) rpm = 10;
  if (rpm > 200) rpm = 200;
  return rpm;
}

function updateCurvePreview() {
  const v1 = parseFloat(document.getElementById('mapVolLow').value) || 2.0;
  const v2 = parseFloat(document.getElementById('mapVolHigh').value) || 10.0;
  const vMid = ((v1 + v2) / 2.0).toFixed(1);
  document.getElementById('curvePreview').innerText =
    `Linear Curve Preview: ${v1.toFixed(1)} mL = ${calcLinearRpmJS(v1)} RPM | ${vMid} mL = ${calcLinearRpmJS(parseFloat(vMid))} RPM | ${v2.toFixed(1)} mL = ${calcLinearRpmJS(v2)} RPM (Capped at 200 RPM)`;
}

async function fetchState() {
  try {
    const r = await fetch('/api/state');
    const d = await r.json();

    const badge = document.getElementById('lockBadge');
    const prevCanEdit = canEdit;
    canEdit = d.canEdit;

    if (canEdit) {
      badge.className = 'badge unlocked';
      badge.innerText = 'UNLOCKED (Web Editing Active)';
    } else {
      badge.className = 'badge locked';
      badge.innerText = 'LOCKED (Dosing Mode Active on LCD)';
    }

    document.getElementById('stText').innerText =
      `LCD Mode: ${d.screenName} | State: ${d.stateName} | Liquid: ${d.activeLiquid} | Total Filled: ${d.totalBottles} Bottles`;

    const syncInput = (id, val) => {
      const el = document.getElementById(id);
      if (document.activeElement !== el) el.value = val;
    };

    syncInput('primeRpm', d.primeRpm);
    syncInput('primeDir', d.primeDirCW ? '1' : '0');
    syncInput('doseDir', d.doseDirCW ? '1' : '0');
    syncInput('accelRate', d.accel);
    syncInput('decelRate', d.decel);
    syncInput('mapVolLow', d.mapVolLow);
    syncInput('mapRpmLow', d.mapRpmLow);
    syncInput('mapVolHigh', d.mapVolHigh);
    syncInput('mapRpmHigh', d.mapRpmHigh);
    updateCurvePreview();

    if (!initialLoaded) {
      initialLoaded = true;
      await fetchPresets();
      applyLockState();
    } else if (prevCanEdit !== canEdit) {
      applyLockState();
    }
  } catch (e) {}
}

function applyLockState() {
  document.querySelectorAll('.cell-input, .del-btn, .sys-field').forEach(el => {
    el.disabled = !canEdit;
  });
  document.getElementById('addSlotBtn').disabled = !canEdit;
  document.getElementById('uploadCsvBtn').disabled = !canEdit;
}

async function saveSysSettings() {
  if (!canEdit) {
    alert('Locked: Exit Dosing Mode on the LCD before editing settings.');
    return;
  }

  const clampRpm = (v) => Math.min(200, Math.max(10, parseInt(v) || 100));
  const clampRate = (v) => Math.min(1000, Math.max(10, parseInt(v) || 150));

  const primeRpm   = clampRpm(document.getElementById('primeRpm').value);
  const primeDir   = document.getElementById('primeDir').value;
  const doseDir    = document.getElementById('doseDir').value;
  const accel      = clampRate(document.getElementById('accelRate').value);
  const decel      = clampRate(document.getElementById('decelRate').value);
  const mapVolLow  = parseFloat(document.getElementById('mapVolLow').value) || 2.0;
  const mapRpmLow  = clampRpm(document.getElementById('mapRpmLow').value);
  const mapVolHigh = parseFloat(document.getElementById('mapVolHigh').value) || 10.0;
  const mapRpmHigh = clampRpm(document.getElementById('mapRpmHigh').value);

  document.getElementById('primeRpm').value  = primeRpm;
  document.getElementById('accelRate').value = accel;
  document.getElementById('decelRate').value = decel;
  document.getElementById('mapRpmLow').value = mapRpmLow;
  document.getElementById('mapRpmHigh').value= mapRpmHigh;

  const params = new URLSearchParams({
    primeRpm, primeDir, doseDir, accel, decel, mapVolLow, mapRpmLow, mapVolHigh, mapRpmHigh
  });

  const res = await fetch('/api/sys?' + params.toString(), {method:'POST'});
  if (res.ok) {
    updateCurvePreview();
    await fetchPresets();
    showToast('Motion & Curve Settings Saved');
  } else {
    alert('Locked: Exit Dosing Mode on the LCD before editing.');
  }
}

async function fetchPresets() {
  const r = await fetch('/api/presets');
  cachedPresets = await r.json();
  renderTable();
}

function renderTable() {
  const tbody = document.getElementById('presetBody');
  tbody.innerHTML = '';
  let rowNum = 1;

  cachedPresets.forEach((p, idx) => {
    if (!p.used) return;
    const tr = document.createElement('tr');
    const dis = canEdit ? '' : 'disabled';

    tr.innerHTML = `
      <td><b>${rowNum++}</b></td>
      <td><input class="cell-input" type="text" maxlength="12" value="${p.name}" ${dis}
          onchange="updateRow(${idx}, 'name', this.value)"
          onkeydown="if(event.key==='Enter') this.blur()"></td>
      <td><input class="cell-input" type="number" step="0.1" min="0.5" max="500" value="${p.vol}" ${dis}
          onchange="updateRow(${idx}, 'vol', this.value)"
          onkeydown="if(event.key==='Enter') this.blur()"></td>
      <td><input class="cell-input" type="number" min="1" max="500" value="${p.btl}" ${dis}
          onchange="updateRow(${idx}, 'btl', this.value)"
          onkeydown="if(event.key==='Enter') this.blur()"></td>
      <td><input class="cell-input" type="number" step="0.5" min="0.5" max="120" value="${p.pause}" ${dis}
          onchange="updateRow(${idx}, 'pause', this.value)"
          onkeydown="if(event.key==='Enter') this.blur()"></td>
      <td><input class="cell-input" type="number" step="0.1" min="10" max="20000" value="${p.spml}" ${dis}
          onchange="updateRow(${idx}, 'spml', this.value)"
          onkeydown="if(event.key==='Enter') this.blur()"></td>
      <td style="text-align:right;">
        <button class="danger del-btn" style="padding:6px 10px;font-size:12px;" ${dis}
          onclick="delPreset(${idx}, '${p.name.replace(/'/g, "\\'")}')">Delete Slot</button>
      </td>
    `;
    tbody.appendChild(tr);
  });
}

async function updateRow(idx, field, val) {
  if (!canEdit) {
    alert('Locked: Web editing is disabled while the pump is in Dosing Mode.');
    await fetchPresets();
    return;
  }
  const p = cachedPresets[idx];
  if (!p) return;
  p[field] = val;

  const params = new URLSearchParams({
    slot: idx,
    name: p.name || 'Liquid',
    vol: p.vol,
    btl: p.btl,
    pause: p.pause,
    spml: p.spml
  });

  const res = await fetch('/api/preset/save?' + params.toString(), {method:'POST'});
  if (res.ok) {
    showToast('Saved Slot #' + (idx + 1));
  } else {
    alert('Locked: Exit Dosing Mode on the LCD before editing.');
  }
  await fetchPresets();
}

async function addNewSlot() {
  if (!canEdit) {
    alert('Locked: Exit Dosing Mode on the LCD to add a new slot.');
    return;
  }
  const res = await fetch('/api/preset/add', {method:'POST'});
  if (res.ok) {
    showToast('New Slot Added');
    await fetchPresets();
  } else {
    const err = await res.json().catch(() => ({}));
    alert(err.msg || 'Cannot add slot (Table full or machine is in Dosing Mode).');
  }
}

async function delPreset(idx, name) {
  if (!canEdit) {
    alert('Locked: Exit Dosing Mode on the LCD to delete a slot.');
    return;
  }
  if (!confirm(`Are you sure you want to delete "${name}"?`)) {
    return;
  }
  const res = await fetch('/api/preset/delete?slot=' + idx, {method:'POST'});
  if (res.ok) {
    showToast('Slot Deleted');
    await fetchPresets();
  } else {
    const err = await res.json().catch(() => ({}));
    alert(err.msg || 'Could not delete slot (Must keep at least 1 liquid preset).');
  }
}

// ---------------- CSV Backup & Restore ----------------
function downloadCSV() {
  const rows = [['Liquid Name', 'Vol (mL)', 'Bottles', 'Pause (s)', 'Steps/mL']];
  cachedPresets.forEach(p => {
    if (!p.used) return;
    const safeName = `"${String(p.name).replace(/"/g, '""')}"`;
    rows.push([safeName, p.vol, p.btl, p.pause, p.spml]);
  });

  const csvContent = rows.map(r => r.join(',')).join('\r\n');
  const blob = new Blob([csvContent], { type: 'text/csv;charset=utf-8;' });
  const url = URL.createObjectURL(blob);

  const a = document.createElement('a');
  const dateStr = new Date().toISOString().slice(0, 10);
  a.href = url;
  a.download = `DFA_Pump_Presets_${dateStr}.csv`;
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  URL.revokeObjectURL(url);
  showToast('CSV Backup Downloaded');
}

function triggerUploadCSV() {
  if (!canEdit) {
    alert('Locked: Exit Dosing Mode on the LCD before restoring a CSV.');
    return;
  }
  const input = document.getElementById('csvFileInput');
  input.value = '';
  input.click();
}

function parseCsvLine(line) {
  const result = [];
  let cur = '';
  let inQuotes = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (ch === '"') {
      if (inQuotes && line[i + 1] === '"') {
        cur += '"';
        i++;
      } else {
        inQuotes = !inQuotes;
      }
    } else if (ch === ',' && !inQuotes) {
      result.push(cur.trim());
      cur = '';
    } else {
      cur += ch;
    }
  }
  result.push(cur.trim());
  return result;
}

async function uploadCSV(event) {
  const file = event.target.files[0];
  if (!file) return;

  if (!canEdit) {
    alert('Locked: Exit Dosing Mode on the LCD before restoring.');
    return;
  }

  const text = await file.text();
  const lines = text.split(/\r?\n/).map(l => l.trim()).filter(l => l.length > 0);
  if (lines.length < 2) {
    alert('Invalid CSV file: No preset rows found.');
    return;
  }

  const parsedSlots = [];
  for (let i = 0; i < lines.length; i++) {
    const cols = parseCsvLine(lines[i]);
    if (cols.length < 5) continue;

    // Skip header row if detected
    if (i === 0 && isNaN(parseFloat(cols[1]))) continue;

    const name  = (cols[0] || 'Liquid').slice(0, 12);
    const vol   = Math.min(500, Math.max(0.5, parseFloat(cols[1]) || 10.0));
    const btl   = Math.min(500, Math.max(1, parseInt(cols[2]) || 10));
    const pause = Math.min(120, Math.max(0.5, parseFloat(cols[3]) || 2.0));
    const spml  = Math.min(20000, Math.max(10, parseFloat(cols[4]) || 1951.0));

    parsedSlots.push({ name, vol, btl, pause, spml });
    if (parsedSlots.length >= 12) break;
  }

  if (parsedSlots.length === 0) {
    alert('No valid preset rows found in the CSV file.');
    return;
  }

  if (!confirm(`Restore ${parsedSlots.length} liquid preset(s) from "${file.name}"? This will overwrite the current table.`)) {
    return;
  }

  // Clear existing slots on ESP32 before writing restored slots
  const clearRes = await fetch('/api/preset/clear_all', { method: 'POST' });
  if (!clearRes.ok) {
    alert('Locked: Exit Dosing Mode on the LCD before restoring.');
    return;
  }

  for (let idx = 0; idx < parsedSlots.length; idx++) {
    const s = parsedSlots[idx];
    const params = new URLSearchParams({
      slot: idx,
      name: s.name,
      vol: s.vol,
      btl: s.btl,
      pause: s.pause,
      spml: s.spml
    });
    await fetch('/api/preset/save?' + params.toString(), { method: 'POST' });
  }

  await fetchPresets();
  showToast(`Restored ${parsedSlots.length} Presets from CSV`);
}

setInterval(fetchState, 500);
fetchState();
</script>
</body>
</html>
)rawliteral";

#endif