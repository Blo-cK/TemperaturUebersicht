/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright (C) 2026 Robert */
/* ==========================================================================
   TempÜbersicht – Lokale Web-App & HiDPI Canvas Chart-Engine
   ========================================================================== */

const App = (() => {
  const state = {
    activeTab: 'overview',
    scale: parseFloat(localStorage.getItem('tu_scale') || '1') || 1,
    theme: localStorage.getItem('tu_theme') || 'dark',

    sensors: [],
    groups: [],
    network: {},
    storage: {},

    // Hauptgraph-Zustand
    mainMode: 'individual', // 'individual' | 'average' | 'both'
    mainRangeSec: 3600,     // Zahl in Sek. oder 'custom'
    mainCustomFrom: 0,
    mainCustomTo: 0,
    mainCustomLive: false,  // eigener Zeitraum, der bis "jetzt" reicht -> läuft live mit
    mainLoadSeq: 0,         // verwirft veraltete Antworten bei schnellem Zoomen
    selectedSlots: new Set(),
    knownSlots: new Set(), // Alle Slots, die diese Seite schon gesehen hat
    pairs: [],             // ΔT-Paare vom Gerät
    hiddenPairs: new Set(JSON.parse(localStorage.getItem('tu_hidden_pairs') || '[]')),
    mainSelection: null,   // { from, to } markierter Bereich im Hauptgraphen
    selectionInitialized: false,
    mainSeriesRaw: null,

    // Gruppen-Seite
    groupsRangeSec: 3600,
    groupsSeriesRaw: null,
    groupHiddenSlots: {}, // { [groupId]: Set(slot) }

    // Auswertungs-Seite
    anaStats: null,
    anaSeries: null,

    // Einstellungs-Seite Signatur (verhindert Überschreiben beim Tippen!)
    settingsStructSig: '',
    pendingOrder: { sensors: null, groups: null }, // per ▲▼ gesetzt, vom Gerät noch nicht bestätigt
    dirtySensorSlots: new Set(), // Sensor-Karten mit ungespeicherten Änderungen
    sensorEditSeq: {},           // Änderungszähler je Sensor-Slot (für Auto-Speichern)
    storageFormLoaded: false,
    netFormLoaded: false
  };

  const chartInstances = {};

  // --------------------------------------------------------------------------
  // Hilfsfunktionen Formatierung
  // --------------------------------------------------------------------------
  function fmtTemp(v, digits = 2) {
    if (v === null || v === undefined || Number.isNaN(Number(v))) return '—';
    return Number(v).toFixed(digits).replace('.', ',') + ' °C';
  }

  function fmtSigned(v, digits = 2, unit = ' °C') {
    if (v === null || v === undefined || Number.isNaN(Number(v))) return '—';
    const n = Number(v);
    const sign = n > 0 ? '+' : '';
    return sign + n.toFixed(digits).replace('.', ',') + unit;
  }

  function fmtKelvin(v) {
    return fmtSigned(v, 2, ' K');
  }

  function fmtDuration(sec) {
    const s = Math.max(0, Math.round(sec));
    if (s < 120) return `${s} s`;
    if (s < 7200) return `${Math.round(s / 60)} Min`;
    if (s < 172800) return `${(s / 3600).toFixed(1).replace('.', ',')} Std`;
    return `${(s / 86400).toFixed(1).replace('.', ',')} Tage`;
  }

  function fmtDateTime(tsSec, shortMode = false) {
    if (!tsSec) return '—';
    const d = new Date(tsSec * 1000);
    if (shortMode) {
      return d.toLocaleTimeString('de-DE', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
    }
    return d.toLocaleString('de-DE', {
      day: '2-digit', month: '2-digit', year: '2-digit',
      hour: '2-digit', minute: '2-digit', second: '2-digit'
    });
  }

  function toLocalInputValue(tsSec) {
    const d = new Date(tsSec * 1000);
    const pad = n => String(n).padStart(2, '0');
    return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
  }

  function fromLocalInputValue(val) {
    if (!val) return 0;
    const ms = new Date(val).getTime();
    return Number.isNaN(ms) ? 0 : Math.floor(ms / 1000);
  }

  function fmtBytes(bytes) {
    const b = Number(bytes) || 0;
    if (b >= 1024 ** 3) return (b / (1024 ** 3)).toFixed(2).replace('.', ',') + ' GB';
    if (b >= 1024 ** 2) return (b / (1024 ** 2)).toFixed(1).replace('.', ',') + ' MB';
    if (b >= 1024) return (b / 1024).toFixed(0) + ' KB';
    return b + ' B';
  }

  function escHtml(str) {
    return String(str ?? '')
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
  }

  // Gruppen-Tag in Gruppenfarbe (Übersicht-Kacheln & Auswertungstabelle)
  function groupTagHtml(g) {
    return `<span class="tag-badge tag-grp" style="--chip-color:${escHtml(g.color)}"><span class="chip-dot"></span>${escHtml(g.name)}</span>`;
  }

  // Verzögerter Aufruf je Schlüssel (für Auto-Speichern beim Tippen)
  const debounceTimers = {};
  function debounce(key, fn, ms) {
    clearTimeout(debounceTimers[key]);
    debounceTimers[key] = setTimeout(() => { delete debounceTimers[key]; fn(); }, ms);
  }

  function toast(msg) {
    const c = document.getElementById('toast-container');
    const el = document.createElement('div');
    el.className = 'toast';
    el.textContent = msg;
    c.appendChild(el);
    setTimeout(() => el.remove(), 3200);
  }

  // --------------------------------------------------------------------------
  // Skalierung (UI-Zoom) & Theme
  // --------------------------------------------------------------------------
  function applyScaleAndTheme() {
    state.scale = Math.min(2.0, Math.max(0.7, Math.round(state.scale * 20) / 20));
    document.documentElement.style.setProperty('--ui-scale', String(state.scale));
    localStorage.setItem('tu_scale', String(state.scale));

    const slider = document.getElementById('ui-scale-slider');
    const label = document.getElementById('ui-scale-label');
    if (slider) slider.value = String(Math.round(state.scale * 100));
    if (label) label.textContent = `${Math.round(state.scale * 100)}%`;

    document.documentElement.setAttribute('data-theme', state.theme);
    localStorage.setItem('tu_theme', state.theme);
    const tIcon = document.getElementById('theme-icon');
    if (tIcon) tIcon.textContent = state.theme === 'dark' ? '☀' : '☾';

    requestAnimationFrame(redrawAllVisibleCharts);
  }

  function setScale(s) {
    state.scale = Number(s) || 1;
    applyScaleAndTheme();
  }

  // Während des Ziehens nur die Prozentanzeige aktualisieren: würde die Skalierung sofort
  // angewendet, verändert sich das Layout (und damit der Regler selbst) unter dem Mauszeiger.
  // Übernommen wird beim Loslassen (change-Event).
  function previewScale(percent) {
    const label = document.getElementById('ui-scale-label');
    if (label) label.textContent = `${Math.round(Number(percent))}%`;
  }

  function stepScale(delta) {
    setScale(state.scale + delta);
  }

  function toggleTheme() {
    state.theme = state.theme === 'dark' ? 'light' : 'dark';
    applyScaleAndTheme();
  }

  // --------------------------------------------------------------------------
  // Interaktive HiDPI Canvas Chart-Engine (skaliert dynamisch mit rem!)
  // --------------------------------------------------------------------------
  class InteractiveChart {
    constructor(canvasId, tooltipId, opts = {}) {
      this.canvasId = canvasId;
      this.tooltipId = tooltipId;
      this.opts = opts;
      this.seriesList = [];
      this.baseMinTs = 0;
      this.baseMaxTs = 0;
      this.viewMinTs = null;
      this.viewMaxTs = null;
      this.hoverX = null;
      this.dragging = false;
      this.dragStartX = 0;
      this.dragStartRange = [0, 0];
      // Markierter Zeitbereich (Shift + Ziehen) für die Bereichs-Statistik
      this.selFrom = null;
      this.selTo = null;
      this.selecting = false;
      // Ein/Aus-Spuren unter dem Graphen (z. B. Schalter-Eingänge)
      this.lanes = [];
      this.bindEvents();
    }

    tsAtX(x) {
      const [minT, maxT] = this.getCurrentDomain();
      const ratio = Math.min(1, Math.max(0, (x - this.padL) / (this.plotW || 1)));
      return minT + ratio * (maxT - minT);
    }

    isVisible() {
      const cv = this.getCanvas();
      return !!cv && cv.getBoundingClientRect().width > 20;
    }

    setSelection(from, to) {
      this.selFrom = from;
      this.selTo = to;
      this.draw();
    }

    setView(minTs, maxTs) {
      this.viewMinTs = minTs;
      this.viewMaxTs = maxTs;
      this.draw();
    }

    notifyView() {
      if (this.opts.onViewChange) this.opts.onViewChange(this.viewMinTs, this.viewMaxTs);
    }

    getCanvas() {
      return document.getElementById(this.canvasId);
    }

    bindEvents() {
      const cv = this.getCanvas();
      if (!cv || cv._boundChart) return;
      cv._boundChart = true;

      cv.addEventListener('mousemove', e => {
        const rect = cv.getBoundingClientRect();
        const x = e.clientX - rect.left;
        if (this.selecting && this.plotW > 10) {
          this.selTo = this.tsAtX(x);
          this.hoverX = x;
          this.draw();
          return;
        }
        if (this.dragging && this.plotW > 10) {
          const dx = x - this.dragStartX;
          const span = this.dragStartRange[1] - this.dragStartRange[0];
          const dtShift = -(dx / this.plotW) * span;
          this.viewMinTs = this.dragStartRange[0] + dtShift;
          this.viewMaxTs = this.dragStartRange[1] + dtShift;
          this.hoverX = null;
          this.draw();
          this.notifyView();
          return;
        }
        this.hoverX = x;
        this.draw();
      });

      cv.addEventListener('mouseleave', () => {
        this.dragging = false;
        this.hoverX = null;
        const tt = document.getElementById(this.tooltipId);
        if (tt) tt.classList.add('hidden');
        this.draw();
      });

      cv.addEventListener('mousedown', e => {
        if (e.button !== 0) return;
        const rect = cv.getBoundingClientRect();
        if (e.shiftKey && this.opts.onSelect && this.plotW > 10) {
          // Shift + Ziehen markiert einen Zeitbereich statt zu verschieben
          e.preventDefault();
          this.selecting = true;
          this.selFrom = this.selTo = this.tsAtX(e.clientX - rect.left);
          this.draw();
          return;
        }
        this.dragging = true;
        this.dragStartX = e.clientX - rect.left;
        const [minT, maxT] = this.getCurrentDomain();
        this.dragStartRange = [minT, maxT];
      });

      window.addEventListener('mouseup', () => {
        this.dragging = false;
        if (this.selecting) {
          this.selecting = false;
          const from = Math.min(this.selFrom, this.selTo);
          const to = Math.max(this.selFrom, this.selTo);
          // Versehentliche Klicks ohne nennenswerte Breite ignorieren
          const [minT, maxT] = this.getCurrentDomain();
          if (to - from < (maxT - minT) * 0.005) {
            this.selFrom = this.selTo = null;
            this.draw();
            this.opts.onSelect(null, null);
          } else {
            this.opts.onSelect(Math.round(from), Math.round(to));
          }
        }
      });

      cv.addEventListener('dblclick', () => {
        this.viewMinTs = null;
        this.viewMaxTs = null;
        this.draw();
        this.notifyView();
      });

      cv.addEventListener('wheel', e => {
        if (!this.seriesList.length || !this.plotW) return;
        e.preventDefault();
        const rect = cv.getBoundingClientRect();
        const x = e.clientX - rect.left;
        const ratio = Math.min(1, Math.max(0, (x - this.padL) / this.plotW));
        const [curMin, curMax] = this.getCurrentDomain();
        const span = curMax - curMin;
        if (span <= 5 && e.deltaY < 0) return;
        const factor = e.deltaY < 0 ? 0.78 : 1.28;
        const newSpan = Math.max(10, span * factor);
        const anchor = curMin + ratio * span;
        this.viewMinTs = anchor - ratio * newSpan;
        this.viewMaxTs = this.viewMinTs + newSpan;
        this.draw();
        this.notifyView();
      }, { passive: false });
    }

    setLanes(lanes) {
      this.lanes = lanes || [];
    }

    // Zustand einer Spur zum Zeitpunkt ts (null = unbekannt)
    laneStateAt(lane, ts) {
      let st = lane.initial;
      for (const c of lane.changes) {
        if (c.ts > ts) break;
        st = c.on;
      }
      return st;
    }

    setData(seriesList, minTs, maxTs, resetZoom = false) {
      this.seriesList = seriesList || [];
      this.baseMinTs = minTs || 0;
      this.baseMaxTs = maxTs || 0;
      if (resetZoom) {
        this.viewMinTs = null;
        this.viewMaxTs = null;
      }
      this.draw();
    }

    getCurrentDomain() {
      let minT = this.viewMinTs ?? this.baseMinTs;
      let maxT = this.viewMaxTs ?? this.baseMaxTs;
      if (!minT || !maxT || maxT <= minT) {
        let lo = Infinity, hi = -Infinity;
        for (const s of this.seriesList) {
          for (const p of s.points) {
            if (p.ts < lo) lo = p.ts;
            if (p.ts > hi) hi = p.ts;
          }
        }
        if (lo < Infinity) {
          minT = lo;
          maxT = hi > lo ? hi : lo + 60;
        } else {
          const now = Math.floor(Date.now() / 1000);
          minT = now - 3600;
          maxT = now;
        }
      }
      return [minT, maxT];
    }

    draw() {
      const cv = this.getCanvas();
      if (!cv) return;
      const rect = cv.getBoundingClientRect();
      if (rect.width < 20 || rect.height < 20) return;

      const dpr = window.devicePixelRatio || 1;
      const targetW = Math.round(rect.width * dpr);
      const targetH = Math.round(rect.height * dpr);
      if (cv.width !== targetW || cv.height !== targetH) {
        cv.width = targetW;
        cv.height = targetH;
      }

      const ctx = cv.getContext('2d');
      ctx.save();
      ctx.scale(dpr, dpr);
      const W = rect.width;
      const H = rect.height;
      ctx.clearRect(0, 0, W, H);

      // Dynamische rem-Schriftgröße & Farben aus dem CSS-Theme lesen!
      const rootStyle = getComputedStyle(document.documentElement);
      const remPx = parseFloat(rootStyle.fontSize) || 16;
      const textMuted = rootStyle.getPropertyValue('--text-muted').trim() || '#94a3b8';
      const textMain = rootStyle.getPropertyValue('--text').trim() || '#f1f5f9';
      const gridColor = rootStyle.getPropertyValue('--grid-line').trim() || 'rgba(148,163,184,0.14)';

      const fontPx = Math.max(10, Math.round(remPx * 0.74));
      ctx.font = `600 ${fontPx}px system-ui, -apple-system, sans-serif`;

      const totalPts = this.seriesList.reduce((sum, s) => sum + s.points.length, 0);
      if (totalPts === 0) {
        ctx.fillStyle = textMuted;
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.font = `600 ${Math.round(remPx * 0.9)}px system-ui, sans-serif`;
        ctx.fillText('Warte auf Messpunkte im gewählten Zeitraum / Filter…', W / 2, H / 2);
        ctx.restore();
        return;
      }

      this.padL = Math.round(remPx * 3.5);
      this.padR = Math.round(remPx * 1.1);
      this.padT = Math.round(remPx * 1.5);
      this.padB = Math.round(remPx * 2.1);
      this.plotW = Math.max(10, W - this.padL - this.padR);
      const laneH = Math.round(remPx * 1.15);
      const laneGap = Math.round(remPx * 0.3);
      const lanesH = this.lanes.length ? laneGap + this.lanes.length * (laneH + laneGap) : 0;
      const plotH = Math.max(10, H - this.padT - this.padB - lanesH);

      const [minT, maxT] = this.getCurrentDomain();
      const spanT = Math.max(1, maxT - minT);

      // Y-Bereich bestimmen
      let minY = Infinity, maxY = -Infinity;
      for (const s of this.seriesList) {
        for (const p of s.points) {
          if (p.ts < minT || p.ts > maxT) continue;
          const lo = (s.showBand && p.min !== undefined) ? p.min : p.avg;
          const hi = (s.showBand && p.max !== undefined) ? p.max : p.avg;
          if (lo < minY) minY = lo;
          if (hi > maxY) maxY = hi;
        }
      }
      if (!Number.isFinite(minY)) { minY = 15; maxY = 25; }
      if (maxY - minY < 0.8) {
        const mid = (maxY + minY) / 2;
        minY = mid - 0.5;
        maxY = mid + 0.5;
      } else {
        const padY = (maxY - minY) * 0.1;
        minY -= padY;
        maxY += padY;
      }

      const xOf = ts => this.padL + ((ts - minT) / spanT) * this.plotW;
      const yOf = val => this.padT + (1 - (val - minY) / (maxY - minY)) * plotH;

      // Horizontale Gitterlinien & Y-Achse
      const yTicks = 5;
      ctx.strokeStyle = gridColor;
      ctx.lineWidth = 1;
      ctx.fillStyle = textMuted;
      ctx.textAlign = 'right';
      ctx.textBaseline = 'middle';

      for (let i = 0; i <= yTicks; i++) {
        const v = minY + (i / yTicks) * (maxY - minY);
        const y = yOf(v);
        ctx.beginPath();
        ctx.moveTo(this.padL, y);
        ctx.lineTo(this.padL + this.plotW, y);
        ctx.stroke();
        const lbl = v.toFixed(1).replace('.', ',') + (this.opts.yUnit || '°');
        ctx.fillText(lbl, this.padL - Math.round(remPx * 0.45), y);
      }

      // Optionale Nulllinie (für Delta-T)
      if (this.opts.showZeroLine && minY < 0 && maxY > 0) {
        const y0 = yOf(0);
        ctx.save();
        ctx.strokeStyle = textMuted;
        ctx.setLineDash([4, 4]);
        ctx.beginPath();
        ctx.moveTo(this.padL, y0);
        ctx.lineTo(this.padL + this.plotW, y0);
        ctx.stroke();
        ctx.restore();
      }

      // Vertikale Gitterlinien & X-Zeitachse
      const xTicks = Math.max(3, Math.min(8, Math.floor(this.plotW / (remPx * 6.5))));
      ctx.textAlign = 'center';
      ctx.textBaseline = 'top';
      for (let i = 0; i <= xTicks; i++) {
        const t = minT + (i / xTicks) * spanT;
        const x = xOf(t);
        ctx.beginPath();
        ctx.moveTo(x, this.padT);
        ctx.lineTo(x, this.padT + plotH);
        ctx.stroke();

        const d = new Date(t * 1000);
        let tLbl;
        if (spanT <= 86400) {
          tLbl = d.toLocaleTimeString('de-DE', { hour: '2-digit', minute: '2-digit' });
        } else if (spanT <= 86400 * 14) {
          tLbl = d.toLocaleDateString('de-DE', { day: '2-digit', month: '2-digit' }) + ' ' +
                 d.toLocaleTimeString('de-DE', { hour: '2-digit', minute: '2-digit' });
        } else {
          tLbl = d.toLocaleDateString('de-DE', { day: '2-digit', month: '2-digit', year: '2-digit' });
        }
        ctx.fillText(tLbl, x, this.padT + plotH + lanesH + Math.round(remPx * 0.45));
      }

      // Clipping auf Zeichenfläche
      ctx.save();
      ctx.beginPath();
      ctx.rect(this.padL, this.padT, this.plotW, plotH);
      ctx.clip();

      // 0. Markierter Zeitbereich (Bereichs-Statistik)
      if (this.selFrom !== null && this.selTo !== null) {
        const x1 = xOf(Math.min(this.selFrom, this.selTo));
        const x2 = xOf(Math.max(this.selFrom, this.selTo));
        const accent = rootStyle.getPropertyValue('--primary').trim() || '#3b82f6';
        ctx.save();
        ctx.fillStyle = accent;
        ctx.globalAlpha = 0.12;
        ctx.fillRect(x1, this.padT, Math.max(1, x2 - x1), plotH);
        ctx.globalAlpha = 0.7;
        ctx.strokeStyle = accent;
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.moveTo(x1, this.padT); ctx.lineTo(x1, this.padT + plotH);
        ctx.moveTo(x2, this.padT); ctx.lineTo(x2, this.padT + plotH);
        ctx.stroke();
        ctx.restore();
      }

      // 1. Min/Max-Schattenbänder
      for (const s of this.seriesList) {
        if (!s.showBand || s.points.length < 2) continue;
        ctx.save();
        ctx.fillStyle = s.color;
        ctx.globalAlpha = 0.14;
        ctx.beginPath();
        let started = false;
        const vis = s.points.filter(p => p.ts >= minT - spanT * 0.05 && p.ts <= maxT + spanT * 0.05);
        if (vis.length >= 2) {
          vis.forEach((p, idx) => {
            const x = xOf(p.ts);
            const y = yOf(p.max ?? p.avg);
            if (!started) { ctx.moveTo(x, y); started = true; }
            else ctx.lineTo(x, y);
          });
          for (let idx = vis.length - 1; idx >= 0; idx--) {
            const p = vis[idx];
            ctx.lineTo(xOf(p.ts), yOf(p.min ?? p.avg));
          }
          ctx.closePath();
          ctx.fill();
        }
        ctx.restore();
      }

      // 2. Kurvenlinien & Einzelpunkte
      for (const s of this.seriesList) {
        if (!s.points.length) continue;
        ctx.save();
        ctx.strokeStyle = s.color;
        ctx.fillStyle = s.color;
        ctx.globalAlpha = s.alpha ?? 1.0;
        ctx.lineWidth = (s.width || 2.2) * Math.sqrt(state.scale);
        ctx.lineJoin = 'round';
        ctx.lineCap = 'round';
        if (s.dashed) ctx.setLineDash([5, 4]);

        if (s.points.length === 1) {
          const p = s.points[0];
          ctx.beginPath();
          ctx.arc(xOf(p.ts), yOf(p.avg), 4 * state.scale, 0, Math.PI * 2);
          ctx.fill();
        } else {
          ctx.beginPath();
          let down = false;
          // Lückenerkennung, falls Sensor zwischendurch lange abgesteckt war
          let prevTs = null;
          const maxGap = Math.max(120, spanT * 0.12);
          for (const p of s.points) {
            if (p.ts < minT - spanT * 0.1 || p.ts > maxT + spanT * 0.1) continue;
            const x = xOf(p.ts);
            const y = yOf(p.avg);
            if (!down || (prevTs !== null && (p.ts - prevTs) > maxGap)) {
              ctx.moveTo(x, y);
              down = true;
            } else {
              ctx.lineTo(x, y);
            }
            prevTs = p.ts;
          }
          ctx.stroke();
        }
        ctx.restore();
      }

      ctx.restore(); // Ende Clip

      // 2b. Ein/Aus-Spuren unter dem Graphen (gleiche Zeitachse)
      if (this.lanes.length) {
        const nowTs = Math.floor(Date.now() / 1000);
        this.lanes.forEach((lane, li) => {
          const y = this.padT + plotH + laneGap + li * (laneH + laneGap);
          ctx.save();
          ctx.fillStyle = textMuted;
          ctx.textAlign = 'right';
          ctx.textBaseline = 'middle';
          ctx.font = `600 ${Math.max(9, Math.round(remPx * 0.62))}px system-ui, sans-serif`;
          ctx.fillText(lane.short || lane.label, this.padL - Math.round(remPx * 0.45), y + laneH / 2);
          // Grundlinie = AUS
          ctx.fillStyle = gridColor;
          ctx.fillRect(this.padL, y, this.plotW, laneH);
          ctx.beginPath();
          ctx.rect(this.padL, y, this.plotW, laneH);
          ctx.clip();
          // Abschnitte durchgehen: [Start, Ende) mit Zustand
          const endT = Math.min(maxT, lane.liveUntil ?? nowTs);
          let st = this.laneStateAt(lane, minT);
          let segStart = minT;
          const segs = [];
          for (const c of lane.changes) {
            if (c.ts <= minT) continue;
            if (c.ts >= endT) break;
            segs.push([segStart, c.ts, st]);
            segStart = c.ts;
            st = c.on;
          }
          segs.push([segStart, endT, st]);
          for (const [a, b, on] of segs) {
            if (on !== true || b <= a) continue;
            ctx.fillStyle = lane.color;
            ctx.globalAlpha = 0.85;
            ctx.fillRect(xOf(a), y, Math.max(1.5, xOf(b) - xOf(a)), laneH);
          }
          ctx.restore();
        });
      }

      // Kompakt-Legende oben im Graphen
      let legX = this.padL + 6;
      const legY = Math.round(remPx * 0.65);
      ctx.font = `600 ${Math.max(10, Math.round(remPx * 0.72))}px system-ui, sans-serif`;
      ctx.textBaseline = 'middle';
      ctx.textAlign = 'left';
      for (const s of this.seriesList.slice(0, 8)) {
        const wText = ctx.measureText(s.label).width;
        if (legX + wText + 26 > W - this.padR) break;
        ctx.fillStyle = s.color;
        ctx.beginPath();
        ctx.arc(legX + 4, legY, 4 * Math.sqrt(state.scale), 0, Math.PI * 2);
        ctx.fill();
        ctx.fillStyle = textMain;
        ctx.fillText(s.label, legX + 12, legY);
        legX += wText + 24;
      }

      // 3. Hover-Fadenkreuz & Tooltip
      const tt = document.getElementById(this.tooltipId);
      if (this.hoverX !== null && this.hoverX >= this.padL && this.hoverX <= this.padL + this.plotW) {
        const hoverTs = minT + ((this.hoverX - this.padL) / this.plotW) * spanT;

        ctx.save();
        ctx.strokeStyle = textMuted;
        ctx.lineWidth = 1;
        ctx.setLineDash([3, 3]);
        ctx.beginPath();
        ctx.moveTo(this.hoverX, this.padT);
        ctx.lineTo(this.hoverX, this.padT + plotH + lanesH);
        ctx.stroke();
        ctx.restore();

        const hits = [];
        let snapTs = hoverTs;
        for (const s of this.seriesList) {
          let best = null;
          let bestDist = Infinity;
          for (const p of s.points) {
            const d = Math.abs(p.ts - hoverTs);
            if (d < bestDist) { bestDist = d; best = p; }
          }
          if (best && bestDist <= Math.max(60, spanT * 0.08)) {
            snapTs = best.ts;
            hits.push({ s, p: best });
            // Punkt auf der Kurve markieren
            ctx.fillStyle = s.color;
            ctx.beginPath();
            ctx.arc(xOf(best.ts), yOf(best.avg), 4.2 * Math.sqrt(state.scale), 0, Math.PI * 2);
            ctx.fill();
          }
        }

        if (tt && hits.length > 0) {
          hits.sort((a, b) => b.p.avg - a.p.avg);
          let html = `<div class="tt-time">${fmtDateTime(snapTs)}</div>`;
          for (const lane of this.lanes) {
            const st = this.laneStateAt(lane, hoverTs);
            html += `<div class="tt-row">
              <span><span style="color:${lane.color}">■</span> ${escHtml(lane.label)}</span>
              <strong>${st === null ? '?' : (st ? 'EIN' : 'AUS')}</strong>
            </div>`;
          }
          for (const h of hits.slice(0, 12)) {
            const bandTxt = (h.p.min !== undefined && h.p.max !== undefined && Math.abs(h.p.max - h.p.min) >= 0.05)
              ? ` <span class="muted">(${h.p.min.toFixed(1)}..${h.p.max.toFixed(1)})</span>` : '';
            html += `<div class="tt-row">
              <span><span style="color:${h.s.color}">●</span> ${escHtml(h.s.label)}</span>
              <strong>${(this.opts.fmtValue || fmtTemp)(h.p.avg)}${bandTxt}</strong>
            </div>`;
          }
          tt.innerHTML = html;
          tt.classList.remove('hidden');
          const leftPos = (this.hoverX > W * 0.58)
            ? Math.max(8, this.hoverX - tt.offsetWidth - 14)
            : Math.min(W - tt.offsetWidth - 8, this.hoverX + 14);
          tt.style.left = `${leftPos}px`;
          tt.style.top = `${this.padT + 8}px`;
        } else if (tt) {
          tt.classList.add('hidden');
        }
      } else if (tt) {
        tt.classList.add('hidden');
      }

      ctx.restore();
    }
  }

  function getOrCreateChart(canvasId, tooltipId, opts = {}) {
    if (!chartInstances[canvasId]) {
      chartInstances[canvasId] = new InteractiveChart(canvasId, tooltipId, opts);
    }
    return chartInstances[canvasId];
  }

  function redrawAllVisibleCharts() {
    Object.values(chartInstances).forEach(ch => ch.draw());
  }

  // --------------------------------------------------------------------------
  // Zeitreihen-Aggregation im Browser (Gruppen-Mittelwerte & Gesamtmittelwert)
  // --------------------------------------------------------------------------
  function unpackFlatPoints(apiResp) {
    const bySlot = {};
    if (!apiResp || !Array.isArray(apiResp.points)) return bySlot;
    for (const row of apiResp.points) {
      const [slot, ts, avg, min, max] = row;
      if (!bySlot[slot]) bySlot[slot] = [];
      bySlot[slot].push({ ts, avg, min, max });
    }
    return bySlot;
  }

  function computeAverageSeries(slotIds, bySlot, bucketSec = 10) {
    const bSec = Math.max(1, bucketSec || 10);
    const map = new Map();
    for (const slot of slotIds) {
      const pts = bySlot[slot] || [];
      for (const p of pts) {
        const key = Math.round(p.ts / bSec) * bSec;
        let acc = map.get(key);
        if (!acc) {
          acc = { ts: key, sum: 0, cnt: 0, min: Infinity, max: -Infinity };
          map.set(key, acc);
        }
        acc.sum += p.avg;
        acc.cnt += 1;
        const lo = p.min ?? p.avg;
        const hi = p.max ?? p.avg;
        if (lo < acc.min) acc.min = lo;
        if (hi > acc.max) acc.max = hi;
      }
    }
    const res = [];
    for (const acc of map.values()) {
      res.push({
        ts: acc.ts,
        avg: acc.sum / acc.cnt,
        min: acc.min,
        max: acc.max
      });
    }
    res.sort((a, b) => a.ts - b.ts);
    return res;
  }

  // --------------------------------------------------------------------------
  // API-Kommunikation & Live-State-Polling
  // --------------------------------------------------------------------------
  async function fetchState() {
    try {
      const nowSec = Math.floor(Date.now() / 1000);
      const r = await fetch(`/api/state?browserTs=${nowSec}`);
      if (!r.ok) throw new Error('HTTP ' + r.status);
      const data = await r.json();

      state.sensors = data.sensors || [];
      state.groups = data.groups || [];
      applyOrdering();
      state.pairs = (data.pairs || []).slice().sort((a, b) => a.id - b.id);
      state.network = data.network || {};
      state.storage = data.storage || {};
      state.alarm = data.alarm || {};
      const inputSig = JSON.stringify((data.inputs || []).map(x => x.on));
      const inputsChanged = state.inputs && inputSig !== JSON.stringify(state.inputs.map(x => x.on));
      state.inputs = data.inputs || [];
      if (inputsChanged && state.activeTab === 'overview' && chartInstances['main-canvas']) {
        chartInstances['main-canvas'].setLanes(switchLanes());
        chartInstances['main-canvas'].draw();
      }
      renderAlarmBadge();
      if (state.activeTab === 'alarms') loadAlarms();
      const fwEl = document.getElementById('fw-version');
      if (fwEl && data.firmware) fwEl.textContent = data.firmware;

      // Beim allerersten Laden alle sichtbaren Sensoren im Hauptgraphen auswählen,
      // danach jeden neu angeschlossenen Sensor sofort einblenden.
      let newSensorSelected = false;
      for (const s of state.sensors) {
        if (state.knownSlots.has(s.slot)) continue;
        state.knownSlots.add(s.slot);
        if (!s.hidden) {
          state.selectedSlots.add(s.slot);
          if (state.selectionInitialized) newSensorSelected = true;
        }
      }
      if (state.sensors.length > 0) state.selectionInitialized = true;
      // Entfernte Sensoren vergessen, damit sie bei Wiederanschluss erneut erscheinen
      const currentSlots = new Set(state.sensors.map(s => s.slot));
      for (const slot of state.knownSlots) {
        if (!currentSlots.has(slot)) {
          state.knownSlots.delete(slot);
          state.selectedSlots.delete(slot);
        }
      }

      renderTopStatus();
      renderAlertBanner();
      renderOverviewKpisAndFilters();
      renderSettingsLive();

      // Kurve des neuen Sensors direkt laden statt auf den 10-s-Takt zu warten
      if (newSensorSelected && state.activeTab === 'overview') loadMainSeries(false);
    } catch (err) {
      const hdr = document.getElementById('hdr-status');
      if (hdr) hdr.textContent = 'Verbindung getrennt – versuche erneut…';
    }
  }

  // Einheitliche Reihenfolge für alle Ansichten: Sensoren und Gruppen nach sortOrder,
  // die Gruppen-Tags eines Sensors in Gruppenreihenfolge.
  function applyOrdering() {
    const po = state.pendingOrder;
    if (po.sensors) {
      const pos = new Map(po.sensors.map((slot, i) => [slot, i]));
      for (const s of state.sensors) if (pos.has(s.slot)) s.sortOrder = pos.get(s.slot);
    }
    if (po.groups) {
      const pos = new Map(po.groups.map((id, i) => [id, i]));
      for (const g of state.groups) if (pos.has(g.id)) g.sortOrder = pos.get(g.id);
    }
    state.sensors.sort((a, b) => ((a.sortOrder ?? a.slot) - (b.sortOrder ?? b.slot)) || (a.slot - b.slot));
    state.groups.sort((a, b) => ((a.sortOrder ?? 0) - (b.sortOrder ?? 0)) || (a.id - b.id));
    const gIdx = new Map(state.groups.map((g, i) => [g.id, i]));
    for (const s of state.sensors) {
      if (s.groupIds) s.groupIds.sort((a, b) => (gIdx.get(a) ?? 1e9) - (gIdx.get(b) ?? 1e9));
    }
  }

  function renderTopStatus() {
    const hdr = document.getElementById('hdr-status');
    if (!hdr) return;
    const onlineCnt = state.sensors.filter(s => s.online).length;
    const sdTxt = state.storage.sdMounted ? 'SD aktiv' : 'RAM-Modus (keine SD)';
    const ipTxt = state.network.hasIp ? state.network.ip : 'LAN…';
    hdr.textContent = `${onlineCnt}/${state.sensors.length} Sensoren online · ${sdTxt} · ${ipTxt}`;
  }

  function renderAlertBanner() {
    const banner = document.getElementById('alert-banner');
    if (!banner) return;
    const highs = state.sensors.filter(s => !s.hidden && s.alert === 'high');
    const lows = state.sensors.filter(s => !s.hidden && s.alert === 'low');
    if (!highs.length && !lows.length) {
      banner.classList.add('hidden');
      return;
    }
    const msgs = [];
    highs.forEach(s => msgs.push(`🔴 Übertemperatur: ${escHtml(s.name)} (${fmtTemp(s.tempC)} > ${fmtTemp(s.maxWarnC, 1)})`));
    lows.forEach(s => msgs.push(`🔵 Untertemperatur: ${escHtml(s.name)} (${fmtTemp(s.tempC)} < ${fmtTemp(s.minWarnC, 1)})`));
    const al = state.alarm || {};
    const buzzerHtml = al.buzzing
      ? `<button class="btn btn-sm btn-secondary banner-btn" onclick="App.muteAlarm()" title="Pieper aus, bis ein weiterer Sensor in den Alarm geht (auch per Taster BUT1 am Gerät)">🔇 Pieper aus</button>`
      : (al.muted ? `<span class="muted text-sm">🔇 Pieper stumm</span>` : '');
    banner.innerHTML = `<span>${msgs.join(' &nbsp;·&nbsp; ')}</span>${buzzerHtml}`;
    banner.classList.remove('hidden');
  }

  // --------------------------------------------------------------------------
  // SEITE 1: ÜBERSICHT (KPIs, Filter & Hauptgraph)
  // --------------------------------------------------------------------------
  function renderOverviewKpisAndFilters() {
    const visibleSensors = state.sensors.filter(s => !s.hidden);
    const grpById = Object.fromEntries(state.groups.map(g => [g.id, g]));

    // 1. KPI-Kacheln
    const kpiGrid = document.getElementById('kpi-grid');
    if (kpiGrid) {
      if (visibleSensors.length === 0) {
        kpiGrid.innerHTML = `<div class="card"><span class="muted">Noch keine Sensoren am 1-Wire-Bus erkannt (GPIO 4). Sobald ein DS18B20 angeschlossen ist, erscheint er automatisch hier.</span></div>`;
      } else {
        kpiGrid.innerHTML = visibleSensors.map(s => {
          const isSel = state.selectedSlots.has(s.slot);
          const alertCls = s.alert === 'high' ? 'alert-high' : (s.alert === 'low' ? 'alert-low' : '');
          const trendArrow = s.trendPerHourC > 0.15 ? '↗' : (s.trendPerHourC < -0.15 ? '↘' : '→');
          const tags = (s.groupIds || [])
            .map(gid => grpById[gid])
            .filter(Boolean)
            .map(groupTagHtml)
            .join('');
          const warnBadge = s.alert === 'high'
            ? `<span class="tag-badge badge-warn-high">▲ Zu heiß</span>`
            : (s.alert === 'low' ? `<span class="tag-badge badge-warn-low">▼ Zu kalt</span>` : '');
          const warmBadge = s.warming ? `<span class="tag-badge badge-warm">🔥 Steigt</span>` : '';

          return `<div class="kpi-card ${isSel ? '' : 'muted-sensor'} ${alertCls}"
                       style="--sensor-color:${s.color}"
                       onclick="App.toggleSensorSlot(${s.slot})"
                       title="Klicken zum Ein-/Ausblenden im Hauptgraphen">
            <div class="kpi-top">
              <span class="kpi-name">${escHtml(s.name)}</span>
              <span class="muted text-sm">${s.online ? '●' : '○ offline'}</span>
            </div>
            <div class="kpi-val-row">
              <span class="kpi-temp">${s.online ? fmtTemp(s.tempC) : '—'}</span>
              <span class="kpi-trend">${s.online ? `${trendArrow} ${fmtSigned(s.trendPerHourC, 1, '°/h')}` : ''}</span>
            </div>
            <div class="kpi-tags">${warnBadge}${warmBadge}${tags}</div>
          </div>`;
        }).join('') + renderPairTiles() + renderSwitchTiles();
      }
    }

    // 2. Gruppen-Filterleiste
    const grpRow = document.getElementById('main-group-filters');
    if (grpRow) {
      if (state.groups.length === 0) {
        grpRow.innerHTML = `<span class="filter-label">Gruppen:</span><span class="muted text-sm">Noch keine Gruppen angelegt (im Modus „Mittelwerte“ wird der Gesamtmittelwert aller Sensoren gezeigt).</span>`;
      } else {
        let html = `<span class="filter-label">Gruppen:</span>`;
        for (const g of state.groups) {
          const rel = groupRelevantMembers(g.id);
          const selCnt = rel.filter(s => state.selectedSlots.has(s.slot)).length;
          const active = isGroupActive(g.id);
          const cls = active ? 'on' : (selCnt > 0 ? 'partial' : '');
          const empty = rel.length === 0;
          const title = empty ? 'Dieser Gruppe sind keine sichtbaren Sensoren zugeordnet'
                      : active ? 'Gruppe aktiv – klicken zum Ausblenden'
                      : 'Klicken, um alle Sensoren der Gruppe einzublenden';
          html += `<button class="chip ${cls}" style="--chip-color:${escHtml(g.color)}"
                           ${empty ? 'disabled' : ''} title="${title}"
                           onclick="App.toggleGroupInMain(${g.id})">
            <span class="chip-dot"></span>
            <span>${escHtml(g.name)} (${selCnt}/${rel.length})</span>
          </button>`;
        }
        grpRow.innerHTML = html;
      }
    }

    // 3. Einzel-Sensor-Filterleiste
    const senRow = document.getElementById('main-sensor-filters');
    if (senRow) {
      let html = `<span class="filter-label">Sensoren:</span>
        <button class="chip" onclick="App.selectAllMain(true)">Alle</button>
        <button class="chip" onclick="App.selectAllMain(false)">Keine</button>`;
      for (const s of visibleSensors) {
        const on = state.selectedSlots.has(s.slot);
        html += `<button class="chip ${on ? 'on' : ''}" style="--chip-color:${s.color}"
                         onclick="App.toggleSensorSlot(${s.slot})">
          <span class="chip-dot"></span>
          <span>${escHtml(s.name)}</span>
        </button>`;
      }
      senRow.innerHTML = html;
    }
  }

  // --- Operanden eines ΔT-Paars: Sensor ("s") oder Gruppen-Mittelwert ("g") ---
  function operandMembers(kind, id) {
    if (kind === 'g') return groupMembers(id);
    const s = state.sensors.find(x => x.slot === id);
    return s ? [s] : [];
  }

  function operandLabel(kind, id) {
    if (kind === 'g') {
      const g = state.groups.find(x => x.id === id);
      return g ? `Ø ${g.name}` : '?';
    }
    return state.sensors.find(x => x.slot === id)?.name || '?';
  }

  // Aktueller Wert: Sensorwert bzw. Mittelwert der online Gruppenmitglieder
  function operandLiveValue(kind, id) {
    const vals = operandMembers(kind, id)
      .filter(s => s.online && s.tempC !== null && s.tempC !== undefined)
      .map(s => Number(s.tempC));
    return vals.length ? vals.reduce((a, v) => a + v, 0) / vals.length : null;
  }

  function operandPoints(kind, id, bySlot, bucketSec) {
    const slots = operandMembers(kind, id).map(s => s.slot);
    if (kind === 's') return bySlot[slots[0]] || [];
    return computeAverageSeries(slots, bySlot, bucketSec);
  }

  // Live-Kacheln für ΔT-Paare (A − B)
  const SWITCH_COLORS = ['#f59e0b', '#a855f7', '#10b981', '#ec4899'];  // Ersatz, falls das Gerät keine Farbe liefert
  function switchColor(s, i) {
    const live = (state.inputs || []).find(x => x.id === s.id);
    return live?.color || s.color || SWITCH_COLORS[i % SWITCH_COLORS.length];
  }

  // Schalter-Verlauf als Spuren für den Hauptgraphen; der Live-Zustand ergänzt
  // Änderungen, die nach dem letzten Laden passiert sind.
  function switchLanes() {
    const sw = state.mainSwitches;
    if (!sw || !Array.isArray(sw.switches)) return [];
    return sw.switches.map((s, i) => {
      const changes = (s.changes || []).map(([ts, on]) => ({ ts, on: Boolean(on) }));
      const live = (state.inputs || []).find(x => x.id === s.id);
      const last = changes.length ? changes[changes.length - 1].on : s.initial;
      if (live && last !== live.on) changes.push({ ts: Math.floor(Date.now() / 1000), on: live.on });
      return {
        label: s.name,
        short: `S${i + 1}`,
        color: switchColor(s, i),
        initial: s.initial,
        changes
      };
    });
  }

  function renderSwitchTiles() {
    return (state.inputs || []).map((s, i) => {
      const color = switchColor(s, i);
      return `<div class="kpi-card kpi-switch ${s.on ? 'switch-on' : ''}" style="--sensor-color:${color}"
                   title="Eingang ${escHtml(s.name)} – Verlauf als Spur unter dem Hauptgraphen">
        <div class="kpi-top">
          <span class="kpi-name">${escHtml(s.name)}</span>
          <span class="muted text-sm">Eingang</span>
        </div>
        <div class="kpi-val-row">
          <span class="kpi-temp switch-state">${s.on ? 'EIN' : 'AUS'}</span>
        </div>
      </div>`;
    }).join('');
  }

  function renderPairTiles() {
    return state.pairs.map(pr => {
      const kA = pr.kindA || 's', kB = pr.kindB || 's';
      const va = operandLiveValue(kA, pr.slotA);
      const vb = operandLiveValue(kB, pr.slotB);
      const d = (va !== null && vb !== null) ? va - vb : null;
      const a = { name: operandLabel(kA, pr.slotA) };
      const b = { name: operandLabel(kB, pr.slotB) };
      const hidden = state.hiddenPairs.has(pr.id);
      return `<div class="kpi-card kpi-pair ${hidden ? 'muted-sensor' : ''}"
                   style="--sensor-color:${escHtml(pr.color)}"
                   onclick="App.togglePairCurve(${pr.id})"
                   title="ΔT = ${escHtml(a.name)} − ${escHtml(b.name)} · Klicken zum Ein-/Ausblenden im ΔT-Graphen">
        <div class="kpi-top">
          <span class="kpi-name">${escHtml(pr.name)}</span>
          <span class="muted text-sm">ΔT</span>
        </div>
        <div class="kpi-val-row">
          <span class="kpi-temp">${d !== null ? fmtKelvin(d) : '—'}</span>
        </div>
        <div class="kpi-tags"><span class="muted text-sm">${escHtml(a.name)} − ${escHtml(b.name)}</span></div>
      </div>`;
    }).join('');
  }

  function togglePairCurve(id) {
    if (state.hiddenPairs.has(id)) state.hiddenPairs.delete(id);
    else state.hiddenPairs.add(id);
    localStorage.setItem('tu_hidden_pairs', JSON.stringify([...state.hiddenPairs]));
    renderOverviewKpisAndFilters();
    redrawMainChart();
  }

  // ΔT-Kurve aus zwei Sensorkurven (gleiche Zeit-Buckets)
  function computeDiffSeries(ptsA, ptsB, bucketSec) {
    const bSec = Math.max(1, bucketSec || 10);
    const mapB = new Map((ptsB || []).map(p => [Math.round(p.ts / bSec), p.avg]));
    const res = [];
    for (const pa of ptsA || []) {
      const k = Math.round(pa.ts / bSec);
      const vb = mapB.get(k) ?? mapB.get(k - 1) ?? mapB.get(k + 1);
      if (vb === undefined) continue;
      const d = pa.avg - vb;
      res.push({ ts: pa.ts, avg: d, min: d, max: d });
    }
    return res;
  }

  // --- Bereichs-Statistik (Shift + Ziehen im Haupt- oder ΔT-Graphen) ---
  function onMainSelect(from, to) {
    state.mainSelection = (from === null) ? null : { from, to };
    for (const id of ['main-canvas', 'pair-canvas']) {
      chartInstances[id]?.setSelection(from, to);
    }
    renderSelectionStats();
  }

  function clearMainSelection() {
    onMainSelect(null, null);
  }

  function seriesStats(points, from, to) {
    const pts = points.filter(p => p.ts >= from && p.ts <= to && Number.isFinite(p.avg));
    if (!pts.length) return null;
    let sum = 0, min = Infinity, max = -Infinity;
    for (const p of pts) {
      sum += p.avg;
      const lo = p.min ?? p.avg;
      const hi = p.max ?? p.avg;
      if (lo < min) min = lo;
      if (hi > max) max = hi;
    }
    return { n: pts.length, mean: sum / pts.length, min, max, delta: pts[pts.length - 1].avg - pts[0].avg };
  }

  function renderSelectionStats() {
    const box = document.getElementById('sel-stats');
    if (!box) return;
    const sel = state.mainSelection;
    if (!sel) {
      box.classList.add('hidden');
      box.innerHTML = '';
      return;
    }
    const sources = [
      { chart: chartInstances['main-canvas'], fmt: v => fmtTemp(v), fmtD: v => fmtSigned(v, 2, ' K') },
      { chart: chartInstances['pair-canvas'], fmt: fmtKelvin, fmtD: v => fmtSigned(v, 2, ' K') }
    ];
    const rows = [];
    for (const src of sources) {
      if (!src.chart || !src.chart.isVisible()) continue;
      for (const s of src.chart.seriesList) {
        const st = seriesStats(s.points, sel.from, sel.to);
        rows.push(st
          ? `<tr>
              <td><span style="color:${escHtml(s.color)}">●</span> <strong>${escHtml(s.label)}</strong></td>
              <td><strong>${src.fmt(st.mean)}</strong></td>
              <td>${src.fmt(st.min)}</td>
              <td>${src.fmt(st.max)}</td>
              <td>${src.fmtD(st.delta)}</td>
              <td class="muted">${st.n}</td>
            </tr>`
          : `<tr><td><span style="color:${escHtml(s.color)}">●</span> <strong>${escHtml(s.label)}</strong></td>
              <td colspan="5" class="muted">Keine Messpunkte im markierten Bereich</td></tr>`);
      }
    }
    box.classList.remove('hidden');
    box.innerHTML = `
      <div class="flex-between mb-2">
        <div><strong>Markierter Bereich:</strong> ${fmtDateTime(sel.from)} – ${fmtDateTime(sel.to)}
          <span class="muted">(${fmtDuration(sel.to - sel.from)})</span></div>
        <button class="btn btn-ghost btn-sm" onclick="App.clearMainSelection()">✕ Markierung aufheben</button>
      </div>
      <div class="table-wrap">
        <table class="data-table">
          <thead><tr><th>Kurve</th><th>Mittelwert (Ø)</th><th>Minimum</th><th>Maximum</th><th>Änderung</th><th>Punkte</th></tr></thead>
          <tbody>${rows.join('') || '<tr><td colspan="6" class="muted">Keine Kurven sichtbar</td></tr>'}</tbody>
        </table>
      </div>`;
  }

  function toggleSensorSlot(slot) {
    if (state.selectedSlots.has(slot)) state.selectedSlots.delete(slot);
    else state.selectedSlots.add(slot);
    renderOverviewKpisAndFilters();
    redrawMainChart();
  }

  function selectAllMain(all) {
    state.selectedSlots.clear();
    if (all) {
      state.sensors.filter(s => !s.hidden).forEach(s => state.selectedSlots.add(s.slot));
    }
    renderOverviewKpisAndFilters();
    redrawMainChart();
  }

  // Sichtbare (nicht ausgeblendete) Mitglieder einer Gruppe
  function groupMembers(groupId) {
    return state.sensors.filter(s => !s.hidden && (s.groupIds || []).includes(groupId));
  }

  // Sensoren, die für den Status "Gruppe aktiv" zählen: offline Sensoren werden ignoriert,
  // außer die ganze Gruppe ist offline (dann zählen alle Mitglieder).
  function groupRelevantMembers(groupId) {
    const members = groupMembers(groupId);
    const online = members.filter(s => s.online);
    return online.length > 0 ? online : members;
  }

  // Eine Gruppe ist aktiv, wenn alle ihre (online) Sensoren ausgewählt sind
  function isGroupActive(groupId) {
    const rel = groupRelevantMembers(groupId);
    return rel.length > 0 && rel.every(s => state.selectedSlots.has(s.slot));
  }

  function toggleGroupInMain(groupId) {
    const members = groupMembers(groupId);
    if (members.length === 0) return;

    if (!isGroupActive(groupId)) {
      // Einschalten: alle Sensoren der Gruppe auswählen
      for (const m of members) state.selectedSlots.add(m.slot);
    } else {
      // Ausschalten: Sensoren bleiben an, solange eine ihrer anderen Gruppen aktiv ist
      const otherActive = state.groups
        .filter(g => g.id !== groupId && isGroupActive(g.id))
        .map(g => g.id);
      for (const m of members) {
        const keep = (m.groupIds || []).some(id => otherActive.includes(id));
        if (!keep) state.selectedSlots.delete(m.slot);
      }
    }
    renderOverviewKpisAndFilters();
    redrawMainChart();
  }

  function setMainMode(mode) {
    state.mainMode = mode;
    document.querySelectorAll('[data-mode]').forEach(b => {
      b.classList.toggle('active', b.getAttribute('data-mode') === mode);
    });
    redrawMainChart();
  }

  function setMainRange(r) {
    state.mainRangeSec = r;
    state.mainCustomLive = false;
    clearMainSelection();
    document.querySelectorAll('#main-range-btns .seg-btn').forEach(b => {
      b.classList.toggle('active', b.getAttribute('data-range') === String(r));
    });
    const customBox = document.getElementById('main-custom-range');
    if (r === 'custom') {
      customBox.classList.remove('hidden');
      const now = Math.floor(Date.now() / 1000);
      if (!document.getElementById('main-to').value) {
        document.getElementById('main-to').value = toLocalInputValue(now);
        document.getElementById('main-from').value = toLocalInputValue(now - 86400);
      }
      return;
    }
    customBox.classList.add('hidden');
    loadMainSeries(true);
  }

  function applyMainCustomRange() {
    state.mainCustomFrom = fromLocalInputValue(document.getElementById('main-from').value);
    state.mainCustomTo = fromLocalInputValue(document.getElementById('main-to').value);
    state.mainCustomLive = false;
    loadMainSeries(true);
  }

  // Zeitraum-Leiste auf "Zeitraum…" mit den aktuellen Grenzen umstellen
  function showCustomRangeUi() {
    document.querySelectorAll('#main-range-btns .seg-btn').forEach(b => {
      b.classList.toggle('active', b.getAttribute('data-range') === 'custom');
    });
    document.getElementById('main-custom-range')?.classList.remove('hidden');
    document.getElementById('main-from').value = toLocalInputValue(state.mainCustomFrom);
    document.getElementById('main-to').value = toLocalInputValue(state.mainCustomTo);
  }

  // Nach Zoomen/Verschieben (entprellt): sichtbaren Bereich neu laden, wenn er über die
  // geladenen Daten hinausgeht (Rauszoomen/Verschieben) oder deutlich feiner ist (Reinzoomen)
  let viewLoadTimer = null;
  function scheduleViewLoad(minTs, maxTs) {
    clearTimeout(viewLoadTimer);
    if (minTs === null || maxTs === null) return; // Doppelklick-Reset: Daten passen bereits
    viewLoadTimer = setTimeout(() => loadVisibleRange(minTs, maxTs), 450);
  }

  function loadVisibleRange(minTs, maxTs) {
    const raw = state.mainSeriesRaw;
    if (!raw) return;
    const now = state.network.unixTime || Math.floor(Date.now() / 1000);
    const from = Math.max(1700000000, Math.floor(minTs));
    const to = Math.min(now, Math.ceil(maxTs));
    const span = to - from;
    if (span < 60) return;

    const loadedSpan = Math.max(1, raw.to - raw.from);
    const reachesNow = raw.to >= now - 30;
    const beyondLeft = from < raw.from - span * 0.02;
    const beyondRight = to > raw.to + span * 0.02 && !reachesNow;
    const zoomedIn = span < loadedSpan / 2.5;
    if (!beyondLeft && !beyondRight && !zoomedIn) return;

    state.mainRangeSec = 'custom';
    state.mainCustomFrom = from;
    state.mainCustomTo = to;
    state.mainCustomLive = to >= now - 30;
    showCustomRangeUi();
    // Geladener Bereich entspricht dem sichtbaren -> Ansicht ohne Sprung auf die neuen Daten setzen
    loadMainSeries(true);
  }

  async function loadMainSeries(resetZoom = false) {
    const now = state.network.unixTime || Math.floor(Date.now() / 1000);
    let fromTs, toTs;
    if (state.mainRangeSec === 'custom') {
      if (state.mainCustomLive && state.mainCustomTo && state.mainCustomFrom) {
        // Eigener Zeitraum bis "jetzt": Fenster gleicher Länge mitlaufen lassen
        const span = state.mainCustomTo - state.mainCustomFrom;
        state.mainCustomTo = now;
        state.mainCustomFrom = now - span;
        showCustomRangeUi();
      }
      fromTs = state.mainCustomFrom || (now - 86400);
      toTs = state.mainCustomTo || now;
    } else {
      toTs = now;
      fromTs = now - Number(state.mainRangeSec || 3600);
    }

    const seq = ++state.mainLoadSeq;
    try {
      const swReq = fetch(`/api/switches?from=${fromTs}&to=${toTs}`)
        .then(x => (x.ok ? x.json() : null)).catch(() => null);
      const r = await fetch(`/api/series?from=${fromTs}&to=${toTs}&maxPts=420`);
      if (!r.ok || seq !== state.mainLoadSeq) return;
      const data = await r.json();
      const sw = await swReq;
      if (seq !== state.mainLoadSeq) return;
      state.mainSeriesRaw = data;
      if (sw) state.mainSwitches = sw;
      redrawMainChart(resetZoom);
    } catch (_) {}
  }

  // Haupt- und ΔT-Graph teilen Zoom/Verschiebung und den markierten Bereich
  function linkedChartOpts(otherId, extra = {}) {
    return Object.assign({
      onSelect: onMainSelect,
      onViewChange: (minTs, maxTs) => {
        chartInstances[otherId]?.setView(minTs, maxTs);
        scheduleViewLoad(minTs, maxTs);
      }
    }, extra);
  }

  function redrawPairChart(raw, bySlot, resetZoom) {
    const card = document.getElementById('pair-chart-wrap');
    const visiblePairs = state.pairs.filter(p => !state.hiddenPairs.has(p.id));
    if (card) card.classList.toggle('hidden', state.pairs.length === 0);
    if (state.pairs.length === 0) return;
    const ch = getOrCreateChart('pair-canvas', 'pair-tooltip',
      linkedChartOpts('main-canvas', { yUnit: ' K', showZeroLine: true, fmtValue: fmtKelvin }));
    if (!raw) { ch.setData([], 0, 0, resetZoom); return; }
    const series = visiblePairs.map(p => ({
      label: p.name,
      color: p.color,
      width: 2.3,
      showBand: false,
      points: computeDiffSeries(
        operandPoints(p.kindA || 's', p.slotA, bySlot, raw.bucketSec),
        operandPoints(p.kindB || 's', p.slotB, bySlot, raw.bucketSec),
        raw.bucketSec)
    }));
    ch.setData(series, raw.from, raw.to, resetZoom);
    // Zoom des Hauptgraphen übernehmen
    const main = chartInstances['main-canvas'];
    if (main && !resetZoom) ch.setView(main.viewMinTs, main.viewMaxTs);
    ch.setSelection(state.mainSelection?.from ?? null, state.mainSelection?.to ?? null);
  }

  function redrawMainChart(resetZoom = false) {
    const raw = state.mainSeriesRaw;
    const chart = getOrCreateChart('main-canvas', 'main-tooltip', linkedChartOpts('pair-canvas'));
    if (!raw) {
      chart.setData([], 0, 0, resetZoom);
      return;
    }

    const bySlot = unpackFlatPoints(raw);
    const showBand = document.getElementById('chk-minmax')?.checked ?? true;
    const visibleSensors = state.sensors.filter(s => !s.hidden && state.selectedSlots.has(s.slot));
    const series = [];

    if (state.mainMode === 'individual' || state.mainMode === 'both') {
      for (const s of visibleSensors) {
        series.push({
          label: s.name,
          color: s.color,
          width: state.mainMode === 'both' ? 1.4 : 2.3,
          alpha: state.mainMode === 'both' ? 0.55 : 1.0,
          dashed: state.mainMode === 'both',
          showBand: showBand && state.mainMode === 'individual',
          points: bySlot[s.slot] || []
        });
      }
    }

    if (state.mainMode === 'average' || state.mainMode === 'both') {
      if (state.groups.length > 0) {
        // Mittelwert pro Gruppe – nur für aktive Gruppen (alle online Sensoren ausgewählt)
        const groupIdSet = new Set(state.groups.map(g => g.id));
        for (const g of state.groups) {
          if (!isGroupActive(g.id)) continue;
          const memberSlots = visibleSensors
            .filter(s => (s.groupIds || []).includes(g.id))
            .map(s => s.slot);
          if (memberSlots.length === 0) continue;
          series.push({
            label: `Ø ${g.name}`,
            color: g.color,
            width: 3.1,
            showBand,
            points: computeAverageSeries(memberSlots, bySlot, raw.bucketSec)
          });
        }
        // Ausgewählte Sensoren ohne Gruppe nicht verschwinden lassen
        const ungroupedSlots = visibleSensors
          .filter(s => !(s.groupIds || []).some(id => groupIdSet.has(id)))
          .map(s => s.slot);
        if (ungroupedSlots.length > 0) {
          series.push({
            label: 'Ø Ohne Gruppe',
            color: '#64748b',
            width: 3.1,
            showBand,
            points: computeAverageSeries(ungroupedSlots, bySlot, raw.bucketSec)
          });
        }
      } else if (visibleSensors.length > 0) {
        // Keine Gruppen angelegt -> Gesamtmittelwert aller ausgewählten Sensoren!
        const allSlots = visibleSensors.map(s => s.slot);
        series.push({
          label: 'Ø Gesamtmittelwert (alle Sensoren)',
          color: '#3b82f6',
          width: 3.1,
          showBand,
          points: computeAverageSeries(allSlots, bySlot, raw.bucketSec)
        });
      }
    }

    const meta = document.getElementById('main-chart-meta');
    if (meta) {
      const tierMap = { raw: 'Rohdaten', '1m': '1-Minuten-Daten', '1h': 'Stunden-Daten', '1d': 'Tages-Archiv' };
      meta.textContent = `Datenstufe: ${tierMap[raw.tier] || raw.tier} · ${fmtDateTime(raw.from)} bis ${fmtDateTime(raw.to)}`;
    }

    chart.setLanes(switchLanes());
    chart.setData(series, raw.from, raw.to, resetZoom);
    redrawPairChart(raw, bySlot, resetZoom);
    renderSelectionStats();
  }

  // --------------------------------------------------------------------------
  // SEITE 2: GRUPPEN-UNTERSEITE
  // --------------------------------------------------------------------------
  function setGroupsRange(sec) {
    state.groupsRangeSec = sec;
    document.querySelectorAll('#grp-range-btns .seg-btn').forEach(b => {
      b.classList.toggle('active', Number(b.getAttribute('data-grange')) === sec);
    });
    loadGroupsSeries(true);
  }

  async function loadGroupsSeries(resetZoom = false) {
    const now = state.network.unixTime || Math.floor(Date.now() / 1000);
    const fromTs = now - state.groupsRangeSec;
    try {
      const r = await fetch(`/api/series?from=${fromTs}&to=${now}&maxPts=360`);
      if (!r.ok) return;
      state.groupsSeriesRaw = await r.json();
      renderGroupsView(resetZoom);
    } catch (_) {}
  }

  function toggleSlotInGroupCard(groupId, slot) {
    if (!state.groupHiddenSlots[groupId]) state.groupHiddenSlots[groupId] = new Set();
    const set = state.groupHiddenSlots[groupId];
    if (set.has(slot)) set.delete(slot);
    else set.add(slot);
    renderGroupsView(false);
  }

  function renderGroupsView(resetZoom = false) {
    const container = document.getElementById('groups-charts-container');
    if (!container) return;

    const visibleSensors = state.sensors.filter(s => !s.hidden);
    const blocks = [];

    for (const g of state.groups) {
      const members = visibleSensors.filter(s => (s.groupIds || []).includes(g.id));
      blocks.push({ id: g.id, name: g.name, color: g.color, members });
    }

    const ungrouped = visibleSensors.filter(s => !(s.groupIds && s.groupIds.length));
    if (ungrouped.length > 0) {
      blocks.push({ id: 0, name: 'Ungruppierte Sensoren', color: '#64748b', members: ungrouped });
    }

    if (blocks.length === 0) {
      container.innerHTML = `<div class="card"><p class="muted">Noch keine Gruppen oder Sensoren vorhanden. Lege unter <strong>Einstellungen</strong> Gruppen an und weise Sensoren zu.</p></div>`;
      return;
    }

    // DOM-Karten aufbauen
    container.innerHTML = blocks.map(b => {
      const onlineVals = b.members.filter(m => m.online && m.tempC !== null).map(m => Number(m.tempC));
      const avgNow = onlineVals.length ? (onlineVals.reduce((a, c) => a + c, 0) / onlineVals.length) : null;
      const spreadNow = onlineVals.length >= 2 ? (Math.max(...onlineVals) - Math.min(...onlineVals)) : null;
      const hiddenSet = state.groupHiddenSlots[b.id] || new Set();

      const chips = b.members.map(m => {
        const on = !hiddenSet.has(m.slot);
        return `<button class="chip ${on ? 'on' : ''}" style="--chip-color:${m.color}"
                        onclick="App.toggleSlotInGroupCard(${b.id}, ${m.slot})">
          <span class="chip-dot"></span>
          <span>${escHtml(m.name)} (${m.online ? fmtTemp(m.tempC, 1) : '—'})</span>
        </button>`;
      }).join('');

      return `<div class="card">
        <div class="card-header">
          <div>
            <h3 class="card-title"><span style="color:${b.color}">●</span> ${escHtml(b.name)}</h3>
            <p class="card-subtitle">${b.members.length} Sensor(en) zugeordnet</p>
          </div>
          <div class="group-stat-pills">
            <div class="stat-pill">Aktuell Ø: <strong>${fmtTemp(avgNow)}</strong></div>
            <div class="stat-pill">Spreizung: <strong>${spreadNow !== null ? fmtTemp(spreadNow) : '—'}</strong></div>
          </div>
        </div>
        <div class="filter-row mb-2">${chips || '<span class="muted text-sm">Keine Sensoren in dieser Gruppe.</span>'}</div>
        <div class="chart-stage chart-stage-md">
          <canvas id="grp-cv-${b.id}"></canvas>
          <div id="grp-tt-${b.id}" class="chart-tooltip hidden"></div>
        </div>
      </div>`;
    }).join('');

    // Jetzt alle Gruppen-Charts zeichnen
    const raw = state.groupsSeriesRaw;
    if (!raw) return;
    const bySlot = unpackFlatPoints(raw);

    for (const b of blocks) {
      const cvId = `grp-cv-${b.id}`;
      const ttId = `grp-tt-${b.id}`;
      // Immer frische Instanz binden, da Canvas neu gerendert wurde
      delete chartInstances[cvId];
      const ch = getOrCreateChart(cvId, ttId);
      const hiddenSet = state.groupHiddenSlots[b.id] || new Set();

      const allMemberSlots = b.members.map(m => m.slot);
      const series = [];
      if (allMemberSlots.length > 0) {
        series.push({
          label: `Ø ${b.name} (Mittelwert)`,
          color: b.color,
          width: 3.2,
          showBand: true,
          points: computeAverageSeries(allMemberSlots, bySlot, raw.bucketSec)
        });
      }
      for (const m of b.members) {
        if (hiddenSet.has(m.slot)) continue;
        series.push({
          label: m.name,
          color: m.color,
          width: 1.7,
          alpha: 0.82,
          dashed: true,
          showBand: false,
          points: bySlot[m.slot] || []
        });
      }
      ch.setData(series, raw.from, raw.to, resetZoom);
    }
  }

  // --------------------------------------------------------------------------
  // SEITE 3: AUSWERTUNG, DELTA-T & EXPORT
  // --------------------------------------------------------------------------
  function setAnalyticsPreset(preset, btnEl) {
    if (btnEl) {
      document.querySelectorAll('#ana-preset-btns .seg-btn').forEach(b => b.classList.remove('active'));
      btnEl.classList.add('active');
    }
    const now = state.network.unixTime || Math.floor(Date.now() / 1000);
    let from = now - 86400;
    let to = now;
    const dNow = new Date(now * 1000);

    if (preset === '1h') from = now - 3600;
    else if (preset === '24h') from = now - 86400;
    else if (preset === '7d') from = now - 7 * 86400;
    else if (preset === '30d') from = now - 30 * 86400;
    else if (preset === '365d') from = now - 365 * 86400;
    else if (preset === 'today') {
      const startOfToday = new Date(dNow.getFullYear(), dNow.getMonth(), dNow.getDate(), 0, 0, 0);
      from = Math.floor(startOfToday.getTime() / 1000);
    } else if (preset === 'yesterday') {
      const startOfToday = new Date(dNow.getFullYear(), dNow.getMonth(), dNow.getDate(), 0, 0, 0);
      to = Math.floor(startOfToday.getTime() / 1000) - 1;
      from = to - 86399;
    }

    document.getElementById('ana-from').value = toLocalInputValue(from);
    document.getElementById('ana-to').value = toLocalInputValue(to);
    loadAnalytics();
  }

  async function loadAnalytics() {
    const fromTs = fromLocalInputValue(document.getElementById('ana-from').value);
    const toTs = fromLocalInputValue(document.getElementById('ana-to').value);
    const tier = document.getElementById('ana-tier').value || 'auto';
    if (!fromTs || !toTs || toTs <= fromTs) {
      toast('Bitte gültigen Start- und Endzeitpunkt wählen.');
      return;
    }

    try {
      const [rStats, rSeries] = await Promise.all([
        fetch(`/api/stats?from=${fromTs}&to=${toTs}&tier=${tier}`),
        fetch(`/api/series?from=${fromTs}&to=${toTs}&tier=${tier}&maxPts=420`)
      ]);
      if (rStats.ok) state.anaStats = await rStats.json();
      if (rSeries.ok) state.anaSeries = await rSeries.json();

      populateDeltaTSelectors();
      renderAnalyticsTables();
      computeDeltaT();
    } catch (_) {
      toast('Auswertung konnte nicht geladen werden.');
    }
  }

  function renderAnalyticsTables() {
    const statsList = state.anaStats?.sensorStats || [];
    const statBySlot = Object.fromEntries(statsList.map(st => [st.slot, st]));
    const grpById = Object.fromEntries(state.groups.map(g => [g.id, g]));
    const bySlot = unpackFlatPoints(state.anaSeries);
    const bucketSec = state.anaSeries?.bucketSec || 60;

    // 1. Gruppen-Tabelle
    const grpCard = document.getElementById('ana-groups-card');
    const grpTbody = document.querySelector('#ana-groups-table tbody');
    if (grpTbody && grpCard) {
      if (state.groups.length === 0) {
        grpCard.classList.add('hidden');
      } else {
        grpCard.classList.remove('hidden');
        grpTbody.innerHTML = state.groups.map(g => {
          const members = state.sensors.filter(s => !s.hidden && (s.groupIds || []).includes(g.id));
          const slots = members.map(m => m.slot);
          const curve = computeAverageSeries(slots, bySlot, bucketSec);
          if (!curve.length) {
            return `<tr><td><span style="color:${g.color}">●</span> <strong>${escHtml(g.name)}</strong></td><td>${members.length}</td><td colspan="5" class="muted">Keine Daten im Zeitraum</td></tr>`;
          }
          const avg = curve.reduce((a, p) => a + p.avg, 0) / curve.length;
          const minV = Math.min(...curve.map(p => p.min ?? p.avg));
          const maxV = Math.max(...curve.map(p => p.max ?? p.avg));
          const delta = curve[curve.length - 1].avg - curve[0].avg;
          return `<tr>
            <td><span style="color:${g.color}">●</span> <strong>${escHtml(g.name)}</strong></td>
            <td>${members.length}</td>
            <td><strong>${fmtTemp(avg)}</strong></td>
            <td>${fmtTemp(minV)}</td>
            <td>${fmtTemp(maxV)}</td>
            <td>${fmtTemp(maxV - minV)}</td>
            <td>${fmtSigned(delta)}</td>
          </tr>`;
        }).join('');
      }
    }

    // 2. Sensor-Tabelle
    const q = (document.getElementById('ana-search')?.value || '').trim().toLowerCase();
    const senTbody = document.querySelector('#ana-sensors-table tbody');
    if (senTbody) {
      const rows = state.sensors.filter(s => {
        if (!q) return true;
        const gNames = (s.groupIds || []).map(id => grpById[id]?.name || '').join(' ').toLowerCase();
        return s.name.toLowerCase().includes(q) || s.id.toLowerCase().includes(q) || gNames.includes(q);
      });

      senTbody.innerHTML = rows.map(s => {
        const st = statBySlot[s.slot];
        const gBadges = (s.groupIds || [])
          .map(id => grpById[id])
          .filter(Boolean)
          .map(groupTagHtml)
          .join(' ');
        if (!st) {
          return `<tr>
            <td><span style="color:${s.color}">●</span> <strong>${escHtml(s.name)}</strong></td>
            <td>${gBadges || '—'}</td>
            <td colspan="6" class="muted">Keine Messpunkte im gewählten Zeitraum</td>
          </tr>`;
        }
        return `<tr>
          <td><span style="color:${s.color}">●</span> <strong>${escHtml(s.name)}</strong></td>
          <td>${gBadges || '—'}</td>
          <td><strong>${fmtTemp(st.avgC)}</strong></td>
          <td>${fmtTemp(st.minC)} <span class="muted text-sm">(${fmtDateTime(st.minTs)})</span></td>
          <td>${fmtTemp(st.maxC)} <span class="muted text-sm">(${fmtDateTime(st.maxTs)})</span></td>
          <td>${fmtSigned(st.deltaTotalC)}</td>
          <td>${fmtSigned(st.trendPerHourC, 2, ' °C/h')}</td>
          <td>${st.count}</td>
        </tr>`;
      }).join('');
    }
  }

  function populateDeltaTSelectors() {
    const selA = document.getElementById('dt-sel-a');
    const selB = document.getElementById('dt-sel-b');
    if (!selA || !selB) return;

    const prevA = selA.value;
    const prevB = selB.value;

    const opts = [];
    for (const g of state.groups) {
      opts.push({ val: `g:${g.id}`, label: `Gruppe: ${g.name}` });
    }
    for (const s of state.sensors.filter(x => !x.hidden)) {
      opts.push({ val: `s:${s.slot}`, label: `Sensor: ${s.name}` });
    }

    const html = opts.map(o => `<option value="${o.val}">${escHtml(o.label)}</option>`).join('');
    selA.innerHTML = html;
    selB.innerHTML = html;

    if (opts.some(o => o.val === prevA)) selA.value = prevA;
    else if (opts[0]) selA.value = opts[0].val;

    if (opts.some(o => o.val === prevB)) selB.value = prevB;
    else if (opts[1]) selB.value = opts[1].val;
    else if (opts[0]) selB.value = opts[0].val;
  }

  function resolveSourcePoints(spec, bySlot, bucketSec) {
    if (!spec) return { label: '—', points: [] };
    const [kind, idStr] = spec.split(':');
    const id = Number(idStr);
    if (kind === 'g') {
      const grp = state.groups.find(g => g.id === id);
      const slots = state.sensors.filter(s => !s.hidden && (s.groupIds || []).includes(id)).map(s => s.slot);
      return {
        label: grp ? `Ø ${grp.name}` : 'Gruppe',
        points: computeAverageSeries(slots, bySlot, bucketSec)
      };
    }
    const sen = state.sensors.find(s => s.slot === id);
    return {
      label: sen ? sen.name : 'Sensor',
      points: computeAverageSeries([id], bySlot, bucketSec)
    };
  }

  function computeDeltaT() {
    const raw = state.anaSeries;
    const ch = getOrCreateChart('dt-canvas', 'dt-tooltip', { yUnit: ' K', showZeroLine: true, fmtValue: fmtKelvin });
    const kpiBox = document.getElementById('dt-kpis');
    if (!raw || !kpiBox) return;

    const bySlot = unpackFlatPoints(raw);
    const bSec = Math.max(1, raw.bucketSec || 10);
    const srcA = resolveSourcePoints(document.getElementById('dt-sel-a')?.value, bySlot, bSec);
    const srcB = resolveSourcePoints(document.getElementById('dt-sel-b')?.value, bySlot, bSec);

    const mapB = new Map(srcB.points.map(p => [Math.round(p.ts / bSec) * bSec, p.avg]));
    const diffPts = [];
    for (const pa of srcA.points) {
      const k = Math.round(pa.ts / bSec) * bSec;
      // Nächstliegenden B-Bucket (Toleranz +-1 Bucket) suchen
      const vb = mapB.get(k) ?? mapB.get(k - bSec) ?? mapB.get(k + bSec);
      if (vb !== undefined) {
        const d = pa.avg - vb;
        diffPts.push({ ts: pa.ts, avg: d, min: d, max: d });
      }
    }

    if (!diffPts.length) {
      kpiBox.innerHTML = `<div class="stat-pill muted">Keine überlappenden Messpunkte für ΔT</div>`;
      ch.setData([], raw.from, raw.to, true);
      return;
    }

    const avgD = diffPts.reduce((a, p) => a + p.avg, 0) / diffPts.length;
    const minD = Math.min(...diffPts.map(p => p.avg));
    const maxD = Math.max(...diffPts.map(p => p.avg));

    kpiBox.innerHTML = `
      <div class="stat-pill">Ø ΔT: <strong>${fmtSigned(avgD, 2, ' K')}</strong></div>
      <div class="stat-pill">Min ΔT: <strong>${fmtSigned(minD, 2, ' K')}</strong></div>
      <div class="stat-pill">Max ΔT: <strong>${fmtSigned(maxD, 2, ' K')}</strong></div>
    `;

    ch.setData([{
      label: `ΔT (${srcA.label} − ${srcB.label})`,
      color: '#f59e0b',
      width: 2.6,
      showBand: false,
      points: diffPts
    }], raw.from, raw.to, true);
  }

  function triggerExport(format) {
    const fromTs = fromLocalInputValue(document.getElementById('ana-from').value) || 0;
    const toTs = fromLocalInputValue(document.getElementById('ana-to').value) || Math.floor(Date.now() / 1000);
    const tier = document.getElementById('ana-tier').value || 'auto';
    const slots = Array.from(state.selectedSlots).join(',');
    const url = `/api/export?format=${encodeURIComponent(format)}&from=${fromTs}&to=${toTs}&tier=${encodeURIComponent(tier)}&slots=${encodeURIComponent(slots)}`;
    window.location.href = url;
  }

  function exportCanvasPng(canvasId, filename) {
    const cv = document.getElementById(canvasId);
    if (!cv) return;
    const a = document.createElement('a');
    a.download = filename;
    a.href = cv.toDataURL('image/png');
    a.click();
  }

  // --------------------------------------------------------------------------
  // SEITE 4: EINSTELLUNGEN (Sensoren, Gruppen, SD-Rechner, LAN)
  // --------------------------------------------------------------------------
  function renderSettingsLive() {
    // Signatur der Struktur (Sensoren + Gruppen), damit wir Formulare NICHT mitten beim Tippen überschreiben!
    const sig = JSON.stringify({
      s: state.sensors.map(x => [x.slot, x.id, x.name, x.color, x.groupIds, x.hasMinWarn, x.minWarnC, x.hasMaxWarn, x.maxWarnC, x.offsetC, x.hidden]),
      g: state.groups.map(x => [x.id, x.name, x.color]),
      p: state.pairs.map(x => [x.id, x.name, x.color, x.kindA, x.slotA, x.kindB, x.slotB]),
      i: (state.inputs || []).map(x => [x.id, x.name, x.color])
    });

    if (sig !== state.settingsStructSig) {
      state.settingsStructSig = sig;
      renderSettingsStructure();
    }

    // Live-Werte & Fingerwärme-Indikator gezielt aktualisieren (ohne Fokus-Verlust!)
    for (const s of state.sensors) {
      const liveEl = document.getElementById(`scfg-live-${s.slot}`);
      if (liveEl) {
        liveEl.textContent = s.online ? fmtTemp(s.tempC) : 'offline';
      }
      const cardEl = document.getElementById(`scfg-card-${s.slot}`);
      const warmEl = document.getElementById(`scfg-warm-${s.slot}`);
      if (cardEl) cardEl.classList.toggle('warming-highlight', Boolean(s.warming));
      if (warmEl) {
        warmEl.classList.toggle('hidden', !s.warming);
        if (s.warming) warmEl.textContent = `🔥 Erwärmt sich (${fmtSigned(s.delta15sC, 2)})`;
      }
    }

    for (const s of state.inputs || []) {
      const el = document.getElementById(`swcfg-state-${s.id}`);
      if (el) el.textContent = s.on ? 'EIN' : 'AUS';
    }

    // Speicher-Formular beim ersten Laden befüllen
    if (!state.storageFormLoaded && state.storage.settings) {
      const st = state.storage.settings;
      document.getElementById('cfg-save-sec').value = st.saveIntervalSec;
      document.getElementById('cfg-flush-sec').value = st.flushIntervalSec;
      document.getElementById('cfg-ret-raw').value = st.rawRetentionDays;
      document.getElementById('cfg-ret-1m').value = st.min1RetentionDays;
      state.storageFormLoaded = true;
    }
    recalcStoragePreview();

    // Netzwerk-Statuszeile immer live, Formularfelder einmalig initialisieren
    const netSum = document.getElementById('net-live-summary');
    if (netSum && state.network) {
      const n = state.network;
      netSum.textContent = `LAN: ${n.linkUp ? `${n.speedMbps} Mbit/s` : 'getrennt'} · IP: ${n.ip || '—'} · MAC: ${n.mac || '—'} · Systemzeit: ${fmtDateTime(n.unixTime)} (${n.timeSource || '—'})`;
    }
    if (!state.netFormLoaded && state.network.hostname) {
      const n = state.network;
      document.getElementById('net-mode').value = n.useStaticIp ? 'static' : 'dhcp';
      document.getElementById('net-host').value = n.hostname || 'tempuebersicht';
      document.getElementById('net-ntp').value = n.ntpServer || 'pool.ntp.org';
      document.getElementById('net-ip').value = n.staticIp || '';
      document.getElementById('net-mask').value = n.staticSubnet || '255.255.255.0';
      document.getElementById('net-gw').value = n.staticGateway || '';
      document.getElementById('net-dns').value = n.staticDns1 || '';
      toggleStaticIpFields();
      state.netFormLoaded = true;
    }
  }

  function renderSettingsStructure() {
    // Fokus & Cursor merken: das Neuzeichnen darf das Tippen nicht unterbrechen
    const act = document.activeElement;
    const focus = act && act.id ? {
      id: act.id,
      value: act.type === 'text' ? act.value : null,
      start: act.selectionStart ?? null,
      end: act.selectionEnd ?? null
    } : null;
    renderSettingsStructureInner();
    if (focus) {
      const el = document.getElementById(focus.id);
      if (el && el !== document.activeElement) {
        if (focus.value !== null && el.type === 'text') el.value = focus.value;
        el.focus();
        if (focus.start !== null && typeof el.setSelectionRange === 'function') {
          try { el.setSelectionRange(focus.start, focus.end); } catch (_) { /* z. B. type=number */ }
        }
      }
    }
  }

  function renderSettingsStructureInner() {
    // Gruppenliste
    const grpList = document.getElementById('settings-groups-list');
    if (grpList) {
      if (state.groups.length === 0) {
        grpList.innerHTML = `<div class="muted text-sm">Noch keine Gruppen erstellt.</div>`;
      } else {
        grpList.innerHTML = state.groups.map((g, i) => `
          <div class="grp-row" id="grp-row-${g.id}">
            ${moveButtonsHtml('groups', g.id, i, state.groups.length)}
            <div class="inline-form" style="flex:1">
              <input type="color" id="edit-gcol-${g.id}" value="${escHtml(g.color)}" class="color-picker"
                     title="Gruppenfarbe – wird sofort gespeichert" onchange="App.saveGroup(${g.id})" />
              <input type="text" id="edit-gname-${g.id}" value="${escHtml(g.name)}" class="input" maxlength="64"
                     title="Name – wird automatisch gespeichert"
                     oninput="App.saveGroupLive(${g.id})" onchange="App.saveGroup(${g.id})" onkeydown="if (event.key === 'Enter') this.blur()" />
            </div>
            <div class="btn-row">
              <button class="btn btn-danger btn-sm" onclick="App.deleteGroup(${g.id})">Löschen</button>
            </div>
          </div>
        `).join('');
      }
    }

    // Schalter-Eingänge
    const swList = document.getElementById('settings-switch-list');
    if (swList) {
      const inputs = state.inputs || [];
      swList.innerHTML = inputs.length === 0
        ? `<div class="muted text-sm">Keine Schalter-Eingänge vorhanden.</div>`
        : inputs.map((s, i) => `
          <div class="grp-row">
            <div class="inline-form" style="flex:1">
              <input type="color" id="edit-swcol-${s.id}" value="${escHtml(switchColor(s, i))}" class="color-picker"
                     title="Farbe für Kachel und Verlaufsspur – wird sofort gespeichert" onchange="App.saveSwitchName(${s.id})" />
              <input type="text" id="edit-swname-${s.id}" value="${escHtml(s.name)}" class="input" maxlength="64"
                     title="Name – wird automatisch gespeichert"
                     oninput="App.saveSwitchNameLive(${s.id})" onchange="App.saveSwitchName(${s.id})" onkeydown="if (event.key === 'Enter') this.blur()" />
            </div>
            <span class="muted text-sm" id="swcfg-state-${s.id}">${s.on ? 'EIN' : 'AUS'}</span>
          </div>`).join('');
    }

    // ΔT-Paare
    // Auswahl: Gruppen-Mittelwerte und Sensoren, Wert "g:<id>" bzw. "s:<slot>"
    const operandOpts = sel => {
      const grp = state.groups.map(g =>
        `<option value="g:${g.id}" ${sel === `g:${g.id}` ? 'selected' : ''}>Ø ${escHtml(g.name)}</option>`).join('');
      const sen = state.sensors.map(s =>
        `<option value="s:${s.slot}" ${sel === `s:${s.slot}` ? 'selected' : ''}>${escHtml(s.name)}</option>`).join('');
      return (grp ? `<optgroup label="Gruppen-Mittelwert">${grp}</optgroup>` : '') +
             `<optgroup label="Sensoren">${sen}</optgroup>`;
    };
    for (const [id, def] of [['new-pair-a', 0], ['new-pair-b', 1]]) {
      const el = document.getElementById(id);
      if (!el) continue;
      const fallback = state.sensors[def] ?? state.sensors[0];
      const prev = el.value !== '' ? el.value : (fallback ? `s:${fallback.slot}` : '');
      el.innerHTML = operandOpts(prev);
    }
    const pairList = document.getElementById('settings-pairs-list');
    if (pairList) {
      if (state.pairs.length === 0) {
        pairList.innerHTML = `<div class="muted text-sm">Noch keine ΔT-Paare angelegt.</div>`;
      } else {
        pairList.innerHTML = state.pairs.map(pr => `
          <div class="grp-row">
            <div class="inline-form" style="flex:1">
              <input type="color" id="edit-pcol-${pr.id}" value="${escHtml(pr.color)}" class="color-picker"
                     title="Kurvenfarbe – wird sofort gespeichert" onchange="App.savePair(${pr.id})" />
              <input type="text" id="edit-pname-${pr.id}" value="${escHtml(pr.name)}" class="input" maxlength="64"
                     title="Name – wird automatisch gespeichert" oninput="App.savePairLive(${pr.id})" onchange="App.savePair(${pr.id})" onkeydown="if (event.key === 'Enter') this.blur()" />
              <select id="edit-pa-${pr.id}" class="input" onchange="App.savePair(${pr.id})">${operandOpts(`${pr.kindA || 's'}:${pr.slotA}`)}</select>
              <span class="pair-minus">−</span>
              <select id="edit-pb-${pr.id}" class="input" onchange="App.savePair(${pr.id})">${operandOpts(`${pr.kindB || 's'}:${pr.slotB}`)}</select>
            </div>
            <div class="btn-row">
              <button class="btn btn-danger btn-sm" onclick="App.deletePair(${pr.id})">Löschen</button>
            </div>
          </div>`).join('');
      }
    }

    // Sensorliste
    const senList = document.getElementById('settings-sensors-list');
    if (senList) {
      // Ungespeicherte Eingaben (z. B. Gruppen-Chips) vor dem Neuaufbau sichern
      const pending = snapshotDirtySensorCards(senList);
      if (!senList.dataset.dirtyTracking) {
        senList.dataset.dirtyTracking = '1';
        // Jede Änderung in einer Sensor-Karte wird automatisch gespeichert:
        // der Name kurz nach dem Tippen, alles andere sofort bei Änderung.
        const autoSave = e => {
          const card = e.target.closest('.sensor-cfg-card');
          if (!card) return;
          const slot = Number(card.id.replace('scfg-card-', ''));
          state.dirtySensorSlots.add(slot);
          state.sensorEditSeq[slot] = (state.sensorEditSeq[slot] || 0) + 1;
          if (e.type === 'input' && e.target.type === 'text') {
            debounce(`sensor-${slot}`, () => saveSensor(slot, true), 400);
          } else if (e.type === 'change') {
            debounce(`sensor-${slot}`, () => saveSensor(slot, false), 0);
          }
        };
        senList.addEventListener('input', autoSave);
        senList.addEventListener('change', autoSave);
      }
      if (state.sensors.length === 0) {
        senList.innerHTML = `<div class="muted text-sm">Noch keine Sensoren erkannt.</div>`;
      } else {
        senList.innerHTML = state.sensors.map((s, idx) => {
          const grpChips = state.groups.map(g => {
            const active = (s.groupIds || []).includes(g.id);
            return `<label class="chip chip-tag ${active ? 'on' : ''}" style="--chip-color:${escHtml(g.color)}">
              <input type="checkbox" class="scfg-grp-${s.slot}" value="${g.id}" ${active ? 'checked' : ''}
                     onchange="this.parentElement.classList.toggle('on', this.checked)" style="display:none" />
              <span class="chip-dot"></span>
              <span>${escHtml(g.name)}</span>
            </label>`;
          }).join('');

          return `<div class="sensor-cfg-card ${s.warming ? 'warming-highlight' : ''}" id="scfg-card-${s.slot}">
            <div class="sensor-cfg-top">
              <div class="scfg-title">
                ${moveButtonsHtml('sensors', s.slot, idx, state.sensors.length)}
                <strong>Slot #${s.slot + 1}</strong> · <code class="muted">${escHtml(s.id)}</code>
                &nbsp;·&nbsp; Aktuell: <strong id="scfg-live-${s.slot}">${s.online ? fmtTemp(s.tempC) : 'offline'}</strong>
                <span id="scfg-warm-${s.slot}" class="tag-badge badge-warm ${s.warming ? '' : 'hidden'}">🔥 Erwärmt sich</span>
              </div>
              <div class="btn-row">
                <label class="chk-pill">
                  <input type="checkbox" id="scfg-hide-${s.slot}" ${s.hidden ? 'checked' : ''} />
                  <span>Ausblenden</span>
                </label>
                ${!s.online ? `<button class="btn btn-danger btn-sm" onclick="App.deleteSensor(${s.slot})">Entfernen</button>` : ''}
                <span id="scfg-status-${s.slot}" class="muted text-sm" title="Änderungen werden automatisch gespeichert">Automatisch gespeichert</span>
              </div>
            </div>

            <div class="sensor-cfg-grid">
              <div class="field">
                <label>Anzeigename &amp; Kurvenfarbe</label>
                <div class="inline-form">
                  <input type="color" id="scfg-col-${s.slot}" value="${escHtml(s.color)}" class="color-picker" />
                  <input type="text" id="scfg-name-${s.slot}" value="${escHtml(s.name)}" class="input" maxlength="64" />
                </div>
              </div>
              <div class="field">
                <label>Warnung Untergrenze (°C)</label>
                <div class="inline-form">
                  <input type="checkbox" id="scfg-min-on-${s.slot}" ${s.hasMinWarn ? 'checked' : ''} title="Untergrenze aktivieren" />
                  <input type="number" step="0.5" id="scfg-min-v-${s.slot}" value="${s.minWarnC}" class="input" />
                </div>
              </div>
              <div class="field">
                <label>Warnung Obergrenze (°C)</label>
                <div class="inline-form">
                  <input type="checkbox" id="scfg-max-on-${s.slot}" ${s.hasMaxWarn ? 'checked' : ''} title="Obergrenze aktivieren" />
                  <input type="number" step="0.5" id="scfg-max-v-${s.slot}" value="${s.maxWarnC}" class="input" />
                </div>
              </div>
              <div class="field">
                <label>Kalibrier-Offset (°C)</label>
                <input type="number" step="0.05" id="scfg-off-${s.slot}" value="${s.offsetC}" class="input" />
              </div>
            </div>

            <div class="filter-row mt-2">
              <span class="filter-label">Gruppen:</span>
              ${grpChips || '<span class="muted text-sm">Erst oben eine Gruppe anlegen, um Tags zuzuweisen.</span>'}
            </div>
          </div>`;
        }).join('');
      }
      restoreDirtySensorCards(senList, pending);
    }
  }

  // --------------------------------------------------------------------------
  // Reihenfolge per ▲▼-Buttons
  // --------------------------------------------------------------------------
  function moveButtonsHtml(kind, id, index, count) {
    return `<span class="move-btns">
      <button type="button" class="move-btn" title="Nach oben" ${index === 0 ? 'disabled' : ''}
              onclick="App.moveItem('${kind}', ${id}, -1, this)">▲</button>
      <button type="button" class="move-btn" title="Nach unten" ${index === count - 1 ? 'disabled' : ''}
              onclick="App.moveItem('${kind}', ${id}, 1, this)">▼</button>
    </span>`;
  }

  function moveItem(kind, id, dir, btn) {
    const list = kind === 'sensors' ? state.sensors.map(s => s.slot) : state.groups.map(g => g.id);
    const i = list.indexOf(id);
    const j = i + dir;
    if (i < 0 || j < 0 || j >= list.length) return;
    [list[i], list[j]] = [list[j], list[i]];

    // Das verschobene Element bleibt an derselben Bildschirmposition, die Liste läuft darunter weg
    const elId = kind === 'sensors' ? `scfg-card-${id}` : `grp-row-${id}`;
    const topBefore = document.getElementById(elId)?.getBoundingClientRect().top;
    saveOrder(kind, list);
    const el = document.getElementById(elId);
    if (el && topBefore !== undefined) window.scrollBy(0, el.getBoundingClientRect().top - topBefore);
    // Fokus auf denselben Button legen, damit man mehrfach hintereinander klicken kann
    const sel = `#${elId} .move-btn[title="${btn?.title}"]`;
    const again = document.querySelector(sel);
    if (again && !again.disabled) again.focus();
  }

  async function saveOrder(kind, order) {
    state.pendingOrder[kind] = order;
    applyOrdering();
    renderOverviewKpisAndFilters();
    renderSettingsLive();
    try {
      const r = await fetch(kind === 'sensors' ? '/api/sensor' : '/api/group', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ action: 'reorder', order })
      });
      if (!r.ok) throw new Error('HTTP ' + r.status);
    } catch (_) {
      toast('Reihenfolge konnte nicht gespeichert werden.');
    }
    // Nur zurücksetzen, wenn inzwischen nicht schon erneut verschoben wurde
    if (state.pendingOrder[kind] === order) state.pendingOrder[kind] = null;
    await fetchState();
    redrawMainChart();
  }

  function snapshotDirtySensorCards(senList) {
    const snap = {};
    for (const slot of state.dirtySensorSlots) {
      const card = document.getElementById(`scfg-card-${slot}`);
      if (!card || !senList.contains(card)) continue;
      const fields = {};
      card.querySelectorAll('input[id]').forEach(el => {
        fields[el.id] = el.type === 'checkbox' ? el.checked : el.value;
      });
      const groups = Array.from(card.querySelectorAll(`.scfg-grp-${slot}:checked`)).map(el => el.value);
      snap[slot] = { fields, groups };
    }
    return snap;
  }

  function restoreDirtySensorCards(senList, snap) {
    for (const [slot, data] of Object.entries(snap)) {
      const card = document.getElementById(`scfg-card-${slot}`);
      if (!card) { state.dirtySensorSlots.delete(Number(slot)); continue; }
      for (const [id, val] of Object.entries(data.fields)) {
        const el = document.getElementById(id);
        if (!el || !card.contains(el)) continue;
        if (el.type === 'checkbox') el.checked = val; else el.value = val;
      }
      card.querySelectorAll(`.scfg-grp-${slot}`).forEach(el => {
        el.checked = data.groups.includes(el.value);
        el.parentElement.classList.toggle('on', el.checked);
      });
    }
  }

  // Gruppen-/Paarnamen beim Tippen automatisch übernehmen
  function saveSwitchNameLive(id) { debounce(`switch-${id}`, () => saveSwitchName(id, true), 400); }

  async function saveSwitchName(id, live = false) {
    if (!live) clearTimeout(debounceTimers[`switch-${id}`]);
    const el = document.getElementById(`edit-swname-${id}`);
    const sw = (state.inputs || []).find(x => x.id === id);
    const color = document.getElementById(`edit-swcol-${id}`)?.value || '';
    const name = (el?.value || '').trim();
    if (!name) {
      if (live) return;
      toast('Bitte einen Namen eingeben.');
      if (sw && el) el.value = sw.name;
      return;
    }
    if (sw && sw.name === name && sw.color === color) return;
    const r = await fetch('/api/switch', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ id, name, color })
    }).catch(() => null);
    if (!r || !r.ok) { toast('Fehler beim Speichern.'); return; }
    if (sw) { sw.name = name; sw.color = color; }
    const msw = state.mainSwitches?.switches?.[id];
    if (msw) { msw.name = name; msw.color = color; }
    if (!live) toast(`„${name}“ gespeichert.`);
    await fetchState();
    renderOverviewKpisAndFilters();
    const main = chartInstances['main-canvas'];
    if (main) { main.setLanes(switchLanes()); main.draw(); }
  }

  function saveGroupLive(id) { debounce(`group-${id}`, () => saveGroup(id, true), 400); }
  function savePairLive(id) { debounce(`pair-${id}`, () => savePair(id, true), 400); }

  async function saveGroup(existingId, live = false) {
    if (!live) clearTimeout(debounceTimers[`group-${existingId}`]);
    const nameEl = existingId === 0
      ? document.getElementById('new-grp-name')
      : document.getElementById(`edit-gname-${existingId}`);
    const colEl = existingId === 0
      ? document.getElementById('new-grp-color')
      : document.getElementById(`edit-gcol-${existingId}`);

    const name = (nameEl?.value || '').trim();
    if (!name) {
      if (live) return;
      toast('Bitte einen Gruppennamen eingeben.');
      // Leeren Namen bei bestehender Gruppe nicht stehen lassen
      const g = state.groups.find(x => x.id === existingId);
      if (g && nameEl) nameEl.value = g.name;
      return;
    }
    if (existingId !== 0) {
      const g = state.groups.find(x => x.id === existingId);
      if (g && g.name === name && g.color === colEl?.value) return;
    }

    const r = await fetch('/api/group', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'save', id: existingId, name, color: colEl?.value || '#10b981' })
    });
    if (r.ok) {
      if (existingId === 0 && nameEl) nameEl.value = '';
      state.settingsStructSig = '';
      if (!live) toast(`Gruppe „${name}“ gespeichert.`);
      await fetchState();
      redrawMainChart();
    } else {
      toast('Fehler beim Speichern der Gruppe.');
    }
  }

  async function savePair(existingId, live = false) {
    if (!live) clearTimeout(debounceTimers[`pair-${existingId}`]);
    const get = (newId, editId) => document.getElementById(existingId === 0 ? newId : `${editId}-${existingId}`);
    const nameEl = get('new-pair-name', 'edit-pname');
    const colEl = get('new-pair-color', 'edit-pcol');
    const aEl = get('new-pair-a', 'edit-pa');
    const bEl = get('new-pair-b', 'edit-pb');
    const name = (nameEl?.value || '').trim();
    const old = state.pairs.find(p => p.id === existingId);
    const parseOp = v => {
      const [kind, idStr] = String(v || '').split(':');
      return { kind: kind === 'g' ? 'g' : 's', id: Number(idStr) };
    };
    const opA = parseOp(aEl?.value);
    const opB = parseOp(bEl?.value);
    const restoreSelects = () => {
      if (!old) return;
      aEl.value = `${old.kindA || 's'}:${old.slotA}`;
      bEl.value = `${old.kindB || 's'}:${old.slotB}`;
    };

    if (!name) {
      if (live) return;
      toast('Bitte einen Namen für das ΔT-Paar eingeben.');
      if (old && nameEl) nameEl.value = old.name;
      return;
    }
    if (!Number.isFinite(opA.id) || !Number.isFinite(opB.id) || (opA.kind === opB.kind && opA.id === opB.id)) {
      toast('Bitte zwei verschiedene Werte für A und B wählen.');
      restoreSelects();
      return;
    }
    if (old && old.name === name && old.color === colEl?.value &&
        (old.kindA || 's') === opA.kind && old.slotA === opA.id &&
        (old.kindB || 's') === opB.kind && old.slotB === opB.id) return;

    try {
      const r = await fetch('/api/pair', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          action: 'save', id: existingId, name, color: colEl?.value || '',
          kindA: opA.kind, slotA: opA.id, kindB: opB.kind, slotB: opB.id
        })
      });
      if (!r.ok) throw new Error('HTTP ' + r.status);
      if (existingId === 0 && nameEl) nameEl.value = '';
      state.settingsStructSig = '';
      if (!live) toast(`ΔT-Paar „${name}“ gespeichert.`);
      await fetchState();
      redrawMainChart();
    } catch (_) {
      toast('Fehler beim Speichern des ΔT-Paars.');
    }
  }

  async function deletePair(id) {
    const pr = state.pairs.find(p => p.id === id);
    if (!confirm(`ΔT-Paar „${pr?.name || id}“ löschen? (Messdaten bleiben erhalten.)`)) return;
    const r = await fetch('/api/pair', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'delete', id })
    });
    if (r.ok) {
      state.settingsStructSig = '';
      toast('ΔT-Paar gelöscht.');
      await fetchState();
      redrawMainChart();
    }
  }

  async function deleteGroup(id) {
    if (!confirm('Diese Gruppe wirklich löschen? (Die Sensoren und Messdaten bleiben erhalten.)')) return;
    const r = await fetch('/api/group', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'delete', id })
    });
    if (r.ok) {
      state.settingsStructSig = '';
      toast('Gruppe gelöscht.');
      await fetchState();
    }
  }

  // Alle Felder einer Sensor-Karte speichern (wird automatisch bei jeder Änderung aufgerufen).
  // live = true: Aufruf während des Tippens – leeren Namen noch nicht übernehmen.
  async function saveSensor(slot, live = false) {
    const s = state.sensors.find(x => x.slot === slot);
    if (!s) return;
    const card = document.getElementById(`scfg-card-${slot}`);
    if (!card) return;
    const statusEl = () => document.getElementById(`scfg-status-${slot}`);
    const num = (id, fallback) => {
      const v = parseFloat(document.getElementById(id)?.value);
      return Number.isFinite(v) ? v : Number(fallback);
    };

    const nameEl = document.getElementById(`scfg-name-${slot}`);
    let name = (nameEl?.value || '').trim();
    if (!name) {
      if (live) return;               // Benutzer tippt noch
      name = s.name;                  // leeren Namen nicht speichern
      if (nameEl) nameEl.value = s.name;
    }

    const payload = {
      action: 'save',
      slot,
      name,
      color: document.getElementById(`scfg-col-${slot}`)?.value || s.color,
      hasMinWarn: document.getElementById(`scfg-min-on-${slot}`)?.checked || false,
      minWarnC: num(`scfg-min-v-${slot}`, s.minWarnC),
      hasMaxWarn: document.getElementById(`scfg-max-on-${slot}`)?.checked || false,
      maxWarnC: num(`scfg-max-v-${slot}`, s.maxWarnC),
      offsetC: num(`scfg-off-${slot}`, s.offsetC),
      hidden: document.getElementById(`scfg-hide-${slot}`)?.checked || false,
      groupIds: Array.from(card.querySelectorAll(`.scfg-grp-${slot}:checked`)).map(el => Number(el.value))
    };

    const seq = state.sensorEditSeq[slot] || 0;
    if (statusEl()) statusEl().textContent = 'Speichert…';
    try {
      const r = await fetch('/api/sensor', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload)
      });
      if (!r.ok) throw new Error('HTTP ' + r.status);
      // Nur als gespeichert markieren, wenn seitdem nicht weiter getippt wurde
      if ((state.sensorEditSeq[slot] || 0) === seq) state.dirtySensorSlots.delete(slot);
      await fetchState();
      redrawMainChart();
      if (statusEl()) statusEl().textContent = '✓ Gespeichert';
    } catch (_) {
      if (statusEl()) statusEl().textContent = '⚠ Nicht gespeichert';
      toast('Fehler beim Speichern des Sensors.');
    }
  }

  async function deleteSensor(slot) {
    if (!confirm('Diesen inaktiven Sensor aus der Liste entfernen?')) return;
    const r = await fetch('/api/sensor', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'delete', slot })
    });
    if (r.ok) {
      state.dirtySensorSlots.delete(slot);
      state.settingsStructSig = '';
      toast('Inaktiver Sensor entfernt.');
      await fetchState();
    }
  }

  // Live-Berechnung der SD-Karten-Speicherreichweite bei jeder Eingabe!
  function recalcStoragePreview() {
    const box = document.getElementById('sd-meter-box');
    if (!box) return;

    const saveSec = Math.max(2, Number(document.getElementById('cfg-save-sec')?.value || 10));
    const flushSec = Math.max(10, Number(document.getElementById('cfg-flush-sec')?.value || 10));
    const retRaw = Math.max(0, Number(document.getElementById('cfg-ret-raw')?.value || 0));
    const ret1m = Math.max(0, Number(document.getElementById('cfg-ret-1m')?.value || 0));

    const nSens = Math.max(1, state.sensors.length);
    const recSize = 12 * 1.15; // 12 Byte Binärrecord + 15% Dateisystem-Reserve
    const rawPerDay = 86400 / saveSec;

    let plateauBytes = 0;
    let growthPerYear = 0;

    if (retRaw > 0) plateauBytes += nSens * rawPerDay * retRaw * recSize;
    else growthPerYear += nSens * rawPerDay * 365.25 * recSize;

    if (ret1m > 0) plateauBytes += nSens * 1440 * ret1m * recSize;
    else growthPerYear += nSens * 1440 * 365.25 * recSize;

    // Stunden- und Tageswerte werden immer dauerhaft aufbewahrt
    growthPerYear += nSens * 24 * 365.25 * recSize;
    growthPerYear += nSens * 1 * 365.25 * recSize;

    const mounted = Boolean(state.storage.sdMounted);
    const totalB = mounted ? Number(state.storage.totalBytes) : (32 * 1024 ** 3);
    const usedB = mounted ? Number(state.storage.usedBytes) : 0;
    const freeB = mounted ? Number(state.storage.freeBytes) : (29.8 * 1024 ** 3);
    const pct = totalB > 0 ? Math.min(100, (usedB / totalB) * 100) : 0;

    const usable = freeB * 0.92;
    let reachTxt = '> 100 Jahre';
    if (usable <= plateauBytes) {
      const days = usable / Math.max(1, nSens * rawPerDay * recSize);
      reachTxt = days >= 365 ? `~${(days / 365.25).toFixed(1).replace('.', ',')} Jahre` : `~${Math.round(days)} Tage`;
    } else if (growthPerYear > 0) {
      const yrs = (usable - plateauBytes) / growthPerYear;
      reachTxt = yrs > 150 ? '> 150 Jahre' : `~${yrs.toFixed(1).replace('.', ',')} Jahre`;
    }

    const flushesPerDay = Math.round(86400 / flushSec);

    box.innerHTML = `
      <div class="flex-between">
        <div>
          <strong>${mounted ? `🟢 microSD verbunden (${fmtBytes(totalB)})` : '🟡 Keine SD-Karte erkannt (Vorschau für 32-GB-Karte)'}</strong>
          <span class="muted text-sm"> · Berechnung für aktuell ${nSens} Sensor(en)</span>
        </div>
        <div class="text-sm">
          ${mounted ? `${fmtBytes(usedB)} belegt von ${fmtBytes(totalB)} (${fmtBytes(freeB)} frei)` : 'Aktuell im RAM-Puffer'}
        </div>
      </div>
      <div class="meter-track"><div class="meter-fill" style="width:${Math.max(1, pct)}%"></div></div>
      <div class="sd-stats-row">
        <div class="sd-stat-item">
          <div class="sd-stat-label">Rollierendes Daten-Plateau</div>
          <div class="sd-stat-val">${fmtBytes(plateauBytes)}</div>
        </div>
        <div class="sd-stat-item">
          <div class="sd-stat-label">Langzeit-Zuwachs / Jahr</div>
          <div class="sd-stat-val">${fmtBytes(growthPerYear)}/Jahr</div>
        </div>
        <div class="sd-stat-item">
          <div class="sd-stat-label">Geschätzte Speicherreichweite</div>
          <div class="sd-stat-val" style="color:var(--success)">${reachTxt}</div>
        </div>
        <div class="sd-stat-item">
          <div class="sd-stat-label">SD-Schreibvorgänge (Schonung)</div>
          <div class="sd-stat-val">${flushesPerDay}×/Tag <span class="muted text-sm">(${state.storage.bufferedRecords || 0} im RAM)</span></div>
        </div>
      </div>
    `;
  }

  async function saveStorageSettings() {
    const payload = {
      action: 'save',
      saveIntervalSec: Number(document.getElementById('cfg-save-sec').value || 10),
      flushIntervalSec: Number(document.getElementById('cfg-flush-sec').value || 10),
      rawRetentionDays: Number(document.getElementById('cfg-ret-raw').value || 7),
      min1RetentionDays: Number(document.getElementById('cfg-ret-1m').value || 90)
    };
    const r = await fetch('/api/storage', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    if (r.ok) {
      toast('Speicher- und Reduktionsregeln übernommen.');
      await fetchState();
    }
  }

  async function flushSdNow() {
    const r = await fetch('/api/storage', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'flush' })
    });
    const d = await r.json().catch(() => ({}));
    toast(d.ok ? 'RAM-Puffer erfolgreich auf SD-Karte gesichert!' : 'Keine SD-Karte eingebunden.');
    await fetchState();
  }

  async function postAlarm(action) {
    const r = await fetch('/api/alarm', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action })
    }).catch(() => null);
    return Boolean(r && r.ok);
  }
  async function muteAlarm() {
    if (await postAlarm('mute')) { await fetchState(); if (state.activeTab === 'alarms') await loadAlarms(); }
    else toast('Pieper konnte nicht stummgeschaltet werden.');
  }
  async function testAlarm() {
    if (await postAlarm('test')) toast('Test läuft: beide LEDs und der Pieper sind jetzt 3 Sekunden an.');
    else toast('Test konnte nicht gestartet werden.');
  }

  // --------------------------------------------------------------------------
  // SEITE: FEHLERÜBERSICHT
  // --------------------------------------------------------------------------
  function renderAlarmBadge() {
    const el = document.getElementById('nav-alarm-badge');
    if (!el) return;
    const al = state.alarm || {};
    const n = (al.active || 0) + (al.unacked || 0);
    el.textContent = n;
    el.classList.toggle('hidden', n === 0);
    el.classList.toggle('nav-badge-active', (al.active || 0) > 0);
  }

  let alarmsLoading = false;
  async function loadAlarms() {
    if (alarmsLoading) return;
    alarmsLoading = true;
    try {
      const r = await fetch('/api/alarms');
      if (!r.ok) throw new Error('HTTP ' + r.status);
      state.alarmLog = await r.json();
      renderAlarms();
    } catch (_) {
      /* nächster Versuch beim nächsten Abruf */
    } finally {
      alarmsLoading = false;
    }
  }

  function renderAlarms() {
    const data = state.alarmLog || { events: [], summary: {} };
    const sum = data.summary || {};
    const events = data.events || [];
    const now = data.now || Math.floor(Date.now() / 1000);
    const validTs = ts => ts > 1000000000;  // vor gesetzter Uhrzeit: unbekannt

    const out = document.getElementById('alarm-outputs');
    if (out) {
      const lamp = (on, cls, label) => `<span class="alarm-lamp ${on ? `on ${cls}` : ''}"><span class="alarm-lamp-dot"></span>${label}: <strong>${on ? 'an' : 'aus'}</strong></span>`;
      out.innerHTML = lamp(sum.ledHigh, 'lamp-high', 'LED zu warm') +
        lamp(sum.ledLow, 'lamp-low', 'LED zu kalt') +
        `<span class="alarm-lamp ${sum.buzzing ? 'on lamp-high' : ''}"><span class="alarm-lamp-dot"></span>Pieper: <strong>${sum.buzzing ? 'piept' : (sum.muted ? 'stumm' : 'aus')}</strong></span>` +
        (sum.buzzing ? `<button class="btn btn-secondary btn-sm" onclick="App.muteAlarm()">🔇 Pieper aus</button>` : '');
    }
    const ackAll = document.getElementById('alarm-ack-all');
    if (ackAll) {
      ackAll.disabled = !(sum.unacked > 0);
      ackAll.title = sum.active > 0
        ? 'Laufende Fehler lassen sich erst zurücksetzen, wenn der Wert wieder im Normalbereich ist'
        : 'Schaltet die Alarm-LEDs aus';
    }
    const clr = document.getElementById('alarm-clear');
    if (clr) clr.disabled = !events.some(e => e.acked);

    const tbody = document.querySelector('#alarm-table tbody');
    if (!tbody) return;
    if (events.length === 0) {
      tbody.innerHTML = `<tr><td colspan="10" class="muted">Keine Fehler aufgezeichnet.</td></tr>`;
      return;
    }
    tbody.innerHTML = events.map(e => {
      const high = e.type === 'high';
      const running = !e.end;
      const status = running
        ? `<span class="tag-badge ${high ? 'badge-warn-high' : 'badge-warn-low'}">● läuft</span>`
        : (e.acked ? `<span class="tag-badge">✓ zurückgesetzt</span>` : `<span class="tag-badge badge-warm">offen</span>`);
      const art = high
        ? `<span class="tag-badge badge-warn-high">▲ zu warm</span>`
        : `<span class="tag-badge badge-warn-low">▼ zu kalt</span>`;
      const endTs = running ? now : e.end;
      const dur = validTs(e.start) && validTs(endTs) ? fmtDuration(endTs - e.start) : '—';
      const dev = high ? e.peakC - e.thresholdC : e.thresholdC - e.peakC;
      const action = (!running && !e.acked)
        ? `<button class="btn btn-ghost btn-sm" onclick="App.ackAlarms(${e.id})">Zurücksetzen</button>` : '';
      return `<tr class="${e.acked ? 'row-acked' : ''}">
        <td>${status}</td>
        <td><strong>${escHtml(e.name)}</strong></td>
        <td>${art}</td>
        <td>${validTs(e.start) ? fmtDateTime(e.start) : '—'}</td>
        <td>${running ? '<span class="muted">läuft noch</span>' : (validTs(e.end) ? fmtDateTime(e.end) : '—')}</td>
        <td>${dur}${running ? ' <span class="muted text-sm">bisher</span>' : ''}</td>
        <td>${fmtTemp(e.thresholdC, 1)}</td>
        <td><strong>${fmtTemp(e.peakC)}</strong></td>
        <td>${high ? '+' : '−'}${fmtTemp(Math.max(0, dev)).replace(' °C', ' K')} ${high ? 'zu warm' : 'zu kalt'}</td>
        <td>${action}</td>
      </tr>`;
    }).join('');
  }

  async function ackAlarms(id) {
    const r = await fetch('/api/alarm', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'ack', id })
    }).catch(() => null);
    if (!r || !r.ok) { toast('Zurücksetzen fehlgeschlagen.'); return; }
    const res = await r.json().catch(() => ({}));
    if (id === 0) toast(res.count ? `${res.count} Fehler zurückgesetzt.` : 'Keine beendeten Fehler zum Zurücksetzen.');
    await fetchState();
    await loadAlarms();
  }

  async function clearAlarms() {
    if (!confirm('Alle zurückgesetzten Einträge endgültig aus der Liste löschen?')) return;
    const ok = await postAlarm('clear');
    if (!ok) toast('Löschen fehlgeschlagen.');
    await loadAlarms();
  }

  async function restartDevice() {
    if (!confirm('Gerät neu starten? Alle Messwerte werden vorher auf die SD-Karte gesichert. Die Seite verbindet sich danach automatisch neu.')) return;
    try {
      const r = await fetch('/api/system', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ action: 'restart' })
      });
      const d = await r.json().catch(() => ({}));
      toast(d.flushed ? 'Messwerte gesichert – Gerät startet neu…' : 'Gerät startet neu… (keine SD-Karte zum Sichern)');
    } catch (_) {
      toast('Neustart konnte nicht ausgelöst werden.');
      return;
    }
    await waitForDeviceAndReload();
  }

  // Warten, bis das Gerät nach einem Neustart wieder antwortet, dann Seite neu laden
  async function waitForDeviceAndReload() {
    const started = Date.now();
    await new Promise(res => setTimeout(res, 4000));
    while (Date.now() - started < 120000) {
      try {
        const r = await fetch('/api/state', { cache: 'no-store' });
        if (r.ok) { location.reload(); return; }
      } catch (_) { /* noch offline */ }
      await new Promise(res => setTimeout(res, 2000));
    }
    toast('Gerät antwortet nicht – bitte Seite manuell neu laden.');
  }

  function uploadFirmware() {
    const input = document.getElementById('fw-file');
    const file = input?.files?.[0];
    if (!file) { toast('Bitte zuerst die Update-Datei (…-update.bin) auswählen.'); return; }
    if (/komplett/i.test(file.name)) {
      toast('Das ist die Datei für die Erstinstallation. Bitte die Datei „…-update.bin“ wählen.');
      return;
    }
    if (!confirm(`Firmware „${file.name}“ installieren? Das Gerät startet danach neu.`)) return;

    const box = document.getElementById('fw-progress');
    const fill = document.getElementById('fw-progress-fill');
    const text = document.getElementById('fw-progress-text');
    const btn = document.getElementById('fw-btn');
    box.classList.remove('hidden');
    btn.disabled = true;
    const setProgress = (pct, msg) => { fill.style.width = `${pct}%`; text.textContent = msg; };
    setProgress(0, 'Übertrage Update…');

    const form = new FormData();
    form.append('firmware', file, file.name);
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/update');
    xhr.upload.onprogress = e => {
      if (e.lengthComputable) {
        const pct = Math.round((e.loaded / e.total) * 100);
        setProgress(pct, pct < 100 ? `Übertrage Update… ${pct} %` : 'Prüfe und installiere…');
      }
    };
    xhr.onload = () => {
      let d = {};
      try { d = JSON.parse(xhr.responseText); } catch (_) { /* leer */ }
      if (xhr.status === 200 && d.ok) {
        setProgress(100, 'Update installiert – Gerät startet neu, die Seite lädt gleich automatisch neu…');
        waitForDeviceAndReload();
      } else {
        setProgress(0, `Update fehlgeschlagen: ${d.error || 'Unbekannter Fehler'} (die bisherige Firmware läuft weiter)`);
        btn.disabled = false;
      }
    };
    xhr.onerror = () => {
      setProgress(0, 'Verbindung unterbrochen – Update fehlgeschlagen (die bisherige Firmware läuft weiter).');
      btn.disabled = false;
    };
    xhr.send(form);
  }

  async function remountSd() {
    const r = await fetch('/api/storage', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'remount' })
    });
    const d = await r.json().catch(() => ({}));
    toast(d.sdMounted ? 'SD-Karte erfolgreich eingebunden!' : 'Keine FAT32-SD-Karte erkannt.');
    await fetchState();
  }

  function toggleStaticIpFields() {
    const isStatic = document.getElementById('net-mode')?.value === 'static';
    document.getElementById('net-static-fields')?.classList.toggle('hidden', !isStatic);
  }

  async function saveNetworkSettings() {
    const payload = {
      action: 'save',
      useStaticIp: document.getElementById('net-mode').value === 'static',
      hostname: document.getElementById('net-host').value.trim(),
      ntpServer: document.getElementById('net-ntp').value.trim(),
      staticIp: document.getElementById('net-ip').value.trim(),
      subnet: document.getElementById('net-mask').value.trim(),
      gateway: document.getElementById('net-gw').value.trim(),
      dns1: document.getElementById('net-dns').value.trim()
    };
    const r = await fetch('/api/network', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    if (r.ok) {
      toast('Netzwerk-Konfiguration gespeichert.');
      await fetchState();
    }
  }

  async function syncBrowserTime() {
    const unixTime = Math.floor(Date.now() / 1000);
    const r = await fetch('/api/network', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ action: 'sync_time', unixTime })
    });
    if (r.ok) {
      toast('Systemzeit erfolgreich mit deinem Browser synchronisiert!');
      await fetchState();
    }
  }

  // --------------------------------------------------------------------------
  // Tab-Wechsel & Initialisierung
  // --------------------------------------------------------------------------
  function switchTab(tab) {
    state.activeTab = tab;
    document.querySelectorAll('.nav-tab').forEach(b => {
      b.classList.toggle('active', b.getAttribute('data-tab') === tab);
    });
    document.querySelectorAll('.view').forEach(v => {
      v.classList.toggle('active', v.id === `view-${tab}`);
    });

    if (tab === 'overview') {
      loadMainSeries(false);
    } else if (tab === 'groups') {
      loadGroupsSeries(false);
    } else if (tab === 'analytics') {
      if (!document.getElementById('ana-from').value) {
        setAnalyticsPreset('24h');
      } else {
        loadAnalytics();
      }
    } else if (tab === 'alarms') {
      loadAlarms();
    } else if (tab === 'settings') {
      renderSettingsLive();
    }
    requestAnimationFrame(redrawAllVisibleCharts);
  }

  function init() {
    applyScaleAndTheme();

    // Tastenkürzel für schnelle Gesamt-Skalierung (Alt + / Alt - / Alt 0)
    window.addEventListener('keydown', e => {
      if (!e.altKey) return;
      if (e.key === '+' || e.key === '=') { e.preventDefault(); stepScale(0.1); }
      else if (e.key === '-') { e.preventDefault(); stepScale(-0.1); }
      else if (e.key === '0') { e.preventDefault(); setScale(1.0); }
    });

    window.addEventListener('resize', () => requestAnimationFrame(redrawAllVisibleCharts));

    fetchState().then(() => {
      loadMainSeries(true);
    });

    // Live-Status alle 3 Sekunden, aktiver Graph alle 10 Sekunden aktualisieren
    setInterval(fetchState, 3000);
    setInterval(() => {
      if (state.activeTab === 'overview' && (state.mainRangeSec !== 'custom' || state.mainCustomLive)) {
        loadMainSeries(false);
      } else if (state.activeTab === 'groups') {
        loadGroupsSeries(false);
      }
    }, 10000);
  }

  document.addEventListener('DOMContentLoaded', init);

  return {
    switchTab,
    setScale,
    previewScale,
    stepScale,
    toggleTheme,
    toggleSensorSlot,
    selectAllMain,
    toggleGroupInMain,
    setMainMode,
    setMainRange,
    applyMainCustomRange,
    redrawMainChart,
    setGroupsRange,
    toggleSlotInGroupCard,
    setAnalyticsPreset,
    loadAnalytics,
    renderAnalyticsTables,
    computeDeltaT,
    triggerExport,
    exportCanvasPng,
    saveGroup,
    saveGroupLive,
    saveSwitchName,
    saveSwitchNameLive,
    moveItem,
    savePairLive,
    deleteGroup,
    togglePairCurve,
    restartDevice,
    muteAlarm,
    testAlarm,
    ackAlarms,
    clearAlarms,
    uploadFirmware,
    clearMainSelection,
    savePair,
    deletePair,
    saveSensor,
    deleteSensor,
    recalcStoragePreview,
    saveStorageSettings,
    flushSdNow,
    remountSd,
    toggleStaticIpFields,
    saveNetworkSettings,
    syncBrowserTime
  };
})();
