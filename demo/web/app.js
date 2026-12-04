(() => {
  "use strict";

  const KHMER_DIGITS = "០១២៣៤៥៦៧៨៩";
  const MAX_POINTS = 120;
  const DEFAULT_CLASSES = ["standing", "walking", "running"];
  const AXIS_FIELD = {
    ax: "ax_ms2",
    ay: "ay_ms2",
    az: "az_ms2",
    gx: "gx_dps",
    gy: "gy_dps",
    gz: "gz_dps",
  };
  const ACTIVITY_LABEL = {
    standing: "កំពុងឈរ",
    walking: "កំពុងដើរ",
    running: "កំពុងរត់",
    unknown: "មិនដឹង",
  };
  const ACTIVITY_SHORT = {
    standing: "ឈរ",
    walking: "ដើរ",
    running: "រត់",
  };

  const API_BASE = window.location.host ? "" : "http://127.0.0.1:8000";
  const WS_HOST = window.location.host || "127.0.0.1:8000";

  const state = {
    classes: DEFAULT_CLASSES.slice(),
    probs: {},
    label: "unknown",
    temperature: null,
    weight: null,
    connected: false,
    wsOpen: false,
    lastFrameAt: null,
    staleAfter: 10,
    stale: true,
    lastEventId: null,
    ws: null,
    retry: 0,
    history: { ax: [], ay: [], az: [], gx: [], gy: [], gz: [] },
  };

  const el = {
    connectionPill: document.getElementById("connection-pill"),
    connectionText: document.getElementById("connection-text"),
    dataPill: document.getElementById("data-pill"),
    dataText: document.getElementById("data-text"),
    staleBanner: document.getElementById("stale-banner"),
    staleBannerSub: document.getElementById("stale-banner-sub"),
    activityLabel: document.getElementById("activity-label"),
    activityBar: document.getElementById("activity-bar"),
    activityLegend: document.getElementById("activity-legend"),
    temperatureValue: document.getElementById("temperature-value"),
    temperatureNtc: document.getElementById("temperature-ntc"),
    weightValue: document.getElementById("weight-value"),
    lastUpdated: document.getElementById("last-updated"),
    sparks: {},
    values: {},
  };

  document.querySelectorAll(".spark").forEach((canvas) => {
    el.sparks[canvas.dataset.axis] = canvas;
  });
  document.querySelectorAll(".axis-value").forEach((node) => {
    el.values[node.dataset.value] = node;
  });

  function toKhmer(value, digits = 1) {
    if (value === null || value === undefined || Number.isNaN(Number(value))) {
      return "--";
    }
    return Number(value)
      .toFixed(digits)
      .replace(/\d/g, (digit) => KHMER_DIGITS[Number(digit)]);
  }

  function setText(node, value) {
    if (node) node.textContent = value;
  }

  function updateConnection() {
    const ok = state.wsOpen && state.connected && !state.stale;
    const starting = !state.wsOpen && state.lastFrameAt === null;
    el.connectionPill.className =
      `pill ${starting ? "pill-gray" : ok ? "pill-green" : "pill-red"}`;
    if (starting) {
      setText(el.connectionText, "កំពុងភ្ជាប់");
    } else {
      setText(el.connectionText, ok ? "បានភ្ជាប់" : "ដាច់សេវា");
    }
  }

  function updateDataPill() {
    el.dataPill.className = `pill ${state.stale ? "pill-yellow" : "pill-blue"}`;
    setText(
      el.dataText,
      state.stale ? "ទិន្នន័យមិនធ្វើបច្ចុប្បន្នភាព" : "ទិន្នន័យទាន់សម័យ"
    );
  }

  function ageText(age) {
    return age === null ? "មិនមានទិន្នន័យ" : `${toKhmer(age, 1)} វិនាទីមុន`;
  }

  function updateFreshness() {
    const age =
      state.lastFrameAt === null
        ? null
        : Math.max(0, (Date.now() - state.lastFrameAt) / 1000);
    state.stale = age === null || age > state.staleAfter;
    updateConnection();
    el.staleBanner.hidden = !state.stale;
    const text = ageText(age);
    setText(el.lastUpdated, `ធ្វើបច្ចុប្បន្នភាពចុងក្រោយ ${text}`);
    if (state.stale) {
      setText(el.staleBannerSub, `ធ្វើបច្ចុប្បន្នភាពចុងក្រោយ ${text}`);
    }
    updateDataPill();
  }

  function renderActivity() {
    const classes = state.classes.length ? state.classes : DEFAULT_CLASSES;
    const label = state.label || "unknown";
    setText(el.activityLabel, ACTIVITY_LABEL[label] || label);
    el.activityBar.style.gridTemplateColumns = `repeat(${classes.length}, 1fr)`;
    el.activityLegend.style.gridTemplateColumns = `repeat(${classes.length}, 1fr)`;
    el.activityBar.innerHTML = classes
      .map(
        (name) =>
          `<div class="segment ${name === label ? "active" : ""}" data-class="${name}"><span class="fill"></span></div>`
      )
      .join("");
    el.activityLegend.innerHTML = classes
      .map(
        (name) =>
          `<span class="${name === label ? "active" : ""}">${ACTIVITY_SHORT[name] || name}</span>`
      )
      .join("");
  }

  function renderTemperature() {
    const value = state.temperature;
    setText(el.temperatureValue, value === null ? "--" : toKhmer(value, 1));
    setText(el.temperatureNtc, value === null ? "--" : `${toKhmer(value, 1)} °C`);
  }

  function renderWeight() {
    const value = state.weight;
    if (value === null) {
      setText(el.weightValue, "--");
    } else {
      setText(el.weightValue, toKhmer(value, Math.abs(value) >= 100 ? 0 : 1));
    }
  }

  function setAxisValues(source) {
    if (!source) return;
    Object.entries(AXIS_FIELD).forEach(([axis, field]) => {
      const value = source[field];
      setText(el.values[axis], value === undefined ? "--" : toKhmer(value, 2));
    });
  }

  function pushImu(rows) {
    if (!Array.isArray(rows) || rows.length === 0) return;
    Object.entries(AXIS_FIELD).forEach(([axis, field]) => {
      const history = state.history[axis];
      for (const row of rows) {
        const value = row[field];
        if (value !== null && value !== undefined && !Number.isNaN(Number(value))) {
          history.push(Number(value));
        }
      }
      if (history.length > MAX_POINTS) {
        history.splice(0, history.length - MAX_POINTS);
      }
    });
    setAxisValues(rows[rows.length - 1]);
    drawAllSparks();
  }

  function drawSpark(canvas, values, color) {
    if (!canvas) return;
    const rect = canvas.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return;
    const dpr = window.devicePixelRatio || 1;
    const width = Math.round(rect.width * dpr);
    const height = Math.round(rect.height * dpr);
    if (canvas.width !== width || canvas.height !== height) {
      canvas.width = width;
      canvas.height = height;
    }
    const ctx = canvas.getContext("2d");
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const w = rect.width;
    const h = rect.height;
    ctx.clearRect(0, 0, w, h);
    if (values.length === 0) {
      ctx.strokeStyle = "#e7e9ee";
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(0, h / 2);
      ctx.lineTo(w, h / 2);
      ctx.stroke();
      return;
    }

    let min = values[0];
    let max = values[0];
    for (const value of values) {
      if (value < min) min = value;
      if (value > max) max = value;
    }
    const span = max - min || 1;
    const padX = 3;
    const padY = 4;
    const points = values.map((value, index) => ({
      x: padX + (index / Math.max(1, values.length - 1)) * (w - padX * 2),
      y: h - padY - ((value - min) / span) * (h - padY * 2),
    }));

    ctx.strokeStyle = color;
    ctx.lineWidth = 1.5;
    ctx.lineJoin = "round";
    ctx.lineCap = "round";
    ctx.beginPath();
    points.forEach((point, index) => {
      if (index === 0) ctx.moveTo(point.x, point.y);
      else ctx.lineTo(point.x, point.y);
    });
    ctx.stroke();

    const last = points[points.length - 1];
    ctx.fillStyle = color;
    ctx.beginPath();
    ctx.arc(last.x, last.y, 2.5, 0, Math.PI * 2);
    ctx.fill();
  }

  function drawAllSparks() {
    const styles = getComputedStyle(document.documentElement);
    const navy = styles.getPropertyValue("--navy").trim() || "#0b1f5e";
    const teal = styles.getPropertyValue("--teal").trim() || "#0f766e";
    ["ax", "ay", "az"].forEach((axis) => {
      drawSpark(el.sparks[axis], state.history[axis], navy);
    });
    ["gx", "gy", "gz"].forEach((axis) => {
      drawSpark(el.sparks[axis], state.history[axis], teal);
    });
  }

  function applySnapshot(snapshot) {
    if (!snapshot) return;
    const activity = snapshot.activity || {};
    state.label = activity.label || "unknown";
    state.classes =
      Array.isArray(activity.classes) && activity.classes.length
        ? activity.classes
        : DEFAULT_CLASSES.slice();
    state.probs = activity.probs || {};
    state.temperature =
      snapshot.temperature && snapshot.temperature.c !== undefined
        ? snapshot.temperature.c
        : null;
    state.weight =
      snapshot.weight && snapshot.weight.weight_kg !== undefined
        ? snapshot.weight.weight_kg
        : null;
    state.connected = Boolean(snapshot.connected);
    state.staleAfter = Number(snapshot.freshness?.stale_after_s ?? 10);
    const age = snapshot.freshness?.last_frame_age_s;
    state.lastFrameAt =
      age === null || age === undefined ? null : Date.now() - Number(age) * 1000;
    setAxisValues(snapshot.motion || null);
    renderActivity();
    renderTemperature();
    renderWeight();
    updateConnection();
    updateFreshness();
  }

  function handleMessage(message) {
    if (!message || typeof message !== "object") return;
    if (message.id !== undefined && message.id !== null) {
      state.lastEventId = message.id;
    }
    switch (message.type) {
      case "hello": {
        applySnapshot(message.status);
        break;
      }
      case "frame": {
        state.lastFrameAt = Date.now();
        if (message.kind === "imu") {
          pushImu(message.frame?.rows || []);
        } else if (message.kind === "temperature") {
          state.temperature = message.frame?.temperature_c ?? null;
          renderTemperature();
        } else if (message.kind === "weight") {
          state.weight = message.frame?.weight_kg ?? null;
          renderWeight();
        }
        updateFreshness();
        break;
      }
      case "activity": {
        const activity = message.activity || {};
        state.label = activity.label || "unknown";
        state.classes =
          Array.isArray(activity.classes) && activity.classes.length
            ? activity.classes
            : DEFAULT_CLASSES.slice();
        state.probs = activity.probs || {};
        renderActivity();
        break;
      }
      case "link": {
        state.connected = message.state === "connected";
        updateConnection();
        break;
      }
      case "status": {
        if (message.status) applySnapshot(message.status);
        break;
      }
      case "drop":
      case "pong":
        break;
      default:
        break;
    }
  }

  function connect() {
    const protocol = window.location.protocol === "https:" ? "wss" : "ws";
    const params = new URLSearchParams({
      kinds: "imu,temperature,status,weight",
      status_interval: "2",
    });
    if (state.lastEventId !== null) {
      params.set("since", String(state.lastEventId));
    } else {
      params.set("replay", "240");
    }
    const socket = new WebSocket(
      `${protocol}://${WS_HOST}/ws/live?${params.toString()}`
    );
    state.ws = socket;

    socket.addEventListener("open", () => {
      state.wsOpen = true;
      state.retry = 0;
      updateConnection();
    });

    socket.addEventListener("message", (event) => {
      try {
        handleMessage(JSON.parse(event.data));
      } catch (error) {
        console.warn("Ignoring malformed live event", error);
      }
    });

    socket.addEventListener("close", () => {
      state.wsOpen = false;
      state.connected = false;
      state.lastFrameAt = null;
      // The API process may have restarted, so its event ids can start over.
      state.lastEventId = null;
      Object.keys(state.history).forEach((axis) => {
        state.history[axis] = [];
      });
      drawAllSparks();
      updateConnection();
      updateFreshness();
      const delay = Math.min(10000, 500 * 2 ** state.retry);
      state.retry += 1;
      window.setTimeout(connect, delay);
    });

    socket.addEventListener("error", () => {
      socket.close();
    });
  }

  async function loadSnapshot() {
    try {
      const response = await fetch(`${API_BASE}/api/live`, {
        headers: { Accept: "application/json" },
      });
      if (response.ok) applySnapshot(await response.json());
    } catch (error) {
      console.warn("Live snapshot unavailable", error);
    }
  }

  renderActivity();
  renderTemperature();
  renderWeight();
  updateConnection();
  updateFreshness();
  window.requestAnimationFrame(() => {
    drawAllSparks();
    loadSnapshot().finally(connect);
  });
  window.setInterval(updateFreshness, 250);
  window.addEventListener("resize", () => {
    window.requestAnimationFrame(drawAllSparks);
  });
  window.addEventListener("beforeunload", () => {
    if (state.ws) state.ws.close();
  });
})();
