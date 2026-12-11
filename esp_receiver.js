const CARD_TYPE = "esp-receiver-card";
const MAX_SENSORS = 32;
const DEFAULT_ALERT = "Обнаружена вода";
const HA_AUTOMATIONS = "/config/automation/dashboard";
const DEFAULT_TITLE = "Датчики воды";
const RADIO_ENTITY = /^(?:binary_sensor|sensor)\.esp_receiver_([a-f0-9]{1,6})_(\d{1,3})_(?:water|connection|battery|temperature|humidity|status)$/;
const GATEWAY_ENTITY = /^binary_sensor\.esp_receiver_([a-f0-9]{1,6})_gateway$/;
const VIEWS = { hud: "Неоновый индикатор", number: "Крупное значение", bar: "Шкала", graph: "График", gauge: "Спидометр", level: "Вертикальный уровень" };
const METRICS = { auto: "Автоматически", water: "Вода", temperature: "Температура", humidity: "Влажность", battery: "Заряд батареи", entity: "Другая сущность HA" };
const SENSOR_METRICS = ["temperature", "humidity", "water", "battery"];
const METRIC_ICONS = { temperature: "mdi:thermometer", humidity: "mdi:water-percent", battery: "mdi:battery", water: "mdi:water-outline" };
const HUD_COLORS = { accent_color: "#27eff2", value_color: "#e9fdff", label_color: "#92dee4", panel_color: "#061822" };
const HUD_SIZES = { normal: "1.34rem", large: "1.65rem", huge: "1.95rem" };
const FONTS = {
  system: ["Системный", "var(--paper-font-body1_-_font-family, system-ui, sans-serif)"],
  rounded: ["Округлый", "ui-rounded, 'Trebuchet MS', system-ui, sans-serif"],
  serif: ["С засечками", "Georgia, 'Times New Roman', serif"],
  mono: ["Моноширинный", "ui-monospace, Consolas, monospace"],
};
const SIZES = { normal: ["Крупный", "2.5rem"], large: ["Очень крупный", "3.5rem"], huge: ["Максимальный", "4.5rem"] };
const HISTORY_OPTIONS = { 1: "1 час", 6: "6 часов", 12: "12 часов", 24: "24 часа" };
const COLOR = /^#[0-9a-f]{6}$/i;
const HISTORY_REFRESH = 60000;
const METRIC_FORMAT = new Intl.NumberFormat("ru", { maximumFractionDigits: 1 });
const ALERT_SOUNDS = {
  silent: { label: "Без звука", notes: [] },
  chime: { label: "Мягкий звонок", notes: [523, 659, 784], duration: 0.16, wave: "sine" },
  double: { label: "Двойной сигнал", notes: [880, 880], duration: 0.22, wave: "sine" },
  alarm: { label: "Тревога", notes: [660, 940, 660, 940], duration: 0.14, wave: "triangle" },
};
const LIMITS = {
  low: { label: "Нижний порог", compare: "Ниже", sound: "chime", icon: "mdi:arrow-down-bold-circle-outline" },
  high: { label: "Верхний порог", compare: "Выше", sound: "alarm", icon: "mdi:arrow-up-bold-circle-outline" },
};

function element(tag, text = "", className = "") {
  const node = document.createElement(tag);
  if (text) node.textContent = text;
  if (className) node.className = className;
  return node;
}

function icon(name) {
  const node = element("ha-icon");
  node.setAttribute("icon", name);
  node.setAttribute("aria-hidden", "true");
  return node;
}

function iconButton(name, label, handler) {
  const button = element("button", "", "icon-button");
  button.type = "button";
  button.title = label;
  button.setAttribute("aria-label", label);
  button.append(icon(name));
  button.addEventListener("click", handler);
  return button;
}

function sensorId(value) {
  const id = Number(value);
  return /^\d{1,3}$/.test(String(value)) && id >= 1 && id <= 255 ? id : undefined;
}

function normalizeConfig(config) {
  const gatewayId = String(config.gateway_id ?? "").trim().toLowerCase();
  if (gatewayId && !/^[a-f0-9]{1,6}$/.test(gatewayId)) {
    throw Error("ID шлюза должен содержать до 6 шестнадцатеричных символов.");
  }
  const entries = config.sensors ?? [];
  if (!Array.isArray(entries) || entries.length > MAX_SENSORS) {
    throw Error("Добавьте до 32 датчиков.");
  }
  const ids = new Set();
  const sensors = entries.map(entry => {
    const row = typeof entry === "object" && entry !== null ? entry : { id: entry };
    const id = sensorId(row.id);
    if (id === undefined || ids.has(id)) throw Error("У каждого датчика должен быть уникальный ID от 1 до 255.");
    ids.add(id);
    const normalized = { ...row, id };
    for (const side of Object.keys(LIMITS)) {
      const key = `${side}_threshold`;
      const raw = row[key];
      const threshold = typeof raw === "number" || typeof raw === "string" ? metricNumber(raw, false) : undefined;
      if (threshold === undefined && raw != null && raw !== "") {
        throw Error(`Датчик №${id}: укажите числовое значение порога.`);
      }
      if (threshold === undefined) delete normalized[key];
      else normalized[key] = threshold;
    }
    if (normalized.low_threshold !== undefined && normalized.high_threshold !== undefined &&
        normalized.low_threshold >= normalized.high_threshold) {
      throw Error(`Датчик №${id}: нижний порог должен быть меньше верхнего.`);
    }
    return normalized;
  });
  return { ...config, gateway_id: gatewayId, sensors };
}

function discoveredSensors(hass, gatewayId) {
  const ids = Object.keys(hass?.states ?? {}).map(entity => RADIO_ENTITY.exec(entity))
    .filter(match => match && match[1] === gatewayId && sensorId(match[2]) !== undefined)
    .map(match => Number(match[2]));
  return [...new Set(ids)].sort((a, b) => a - b);
}

function entityIds(gatewayId, sensor) {
  const base = gatewayId && `esp_receiver_${gatewayId}_${sensor.id}`;
  return {
    water: sensor.water_entity || (base && `binary_sensor.${base}_water`),
    connection: sensor.connection_entity || (base && `binary_sensor.${base}_connection`),
    battery: sensor.battery_entity || (base && `sensor.${base}_battery`),
    temperature: sensor.temperature_entity || (base && `sensor.${base}_temperature`),
    humidity: sensor.humidity_entity || (base && `sensor.${base}_humidity`),
    status: sensor.status_entity || (base && `sensor.${base}_status`),
  };
}

function readSensor(config, sensor, hass) {
  const states = hass?.states ?? {};
  const ids = entityIds(config.gateway_id, sensor);
  const registry = hass?.entities;
  const device = registry?.[ids.connection]?.device_id || registry?.[ids.water]?.device_id || registry?.[ids.battery]?.device_id;
  if (device) {
    for (const metric of ["temperature", "humidity"]) {
      if (sensor[`${metric}_entity`] || states[ids[metric]]) continue;
      const match = Object.keys(registry).find(id => id.startsWith("sensor.") &&
        registry[id].device_id === device && states[id]?.attributes?.device_class === metric);
      if (match) ids[metric] = match;
    }
  }
  const water = states[ids.water];
  const connection = states[ids.connection]?.state;
  const gatewayId = config.gateway_entity || (config.gateway_id && `binary_sensor.esp_receiver_${config.gateway_id}_gateway`);
  const gatewayOffline = ["off", "unavailable"].includes(states[gatewayId]?.state);
  const health = gatewayOffline ? "gateway_offline" : states[ids.status]?.state;
  const battery = states[ids.battery]?.state;
  const percent = battery === undefined || battery === "" ? NaN : Number(battery);
  const result = {
    ids,
    health,
    name: sensor.name || water?.attributes?.friendly_name?.replace(/ Water$/, "") ||
      states[ids.temperature]?.attributes?.friendly_name?.replace(/ Temperature$/, "") || `Датчик №${sensor.id}`,
    connection: gatewayOffline ? "offline" : connection === "on" ? "online" :
      ["off", "unavailable"].includes(connection) ? "offline" : "unknown",
    water: ["on", "off"].includes(water?.state) ? water.state : "unknown",
    battery: Number.isFinite(percent) && percent >= 0 && percent <= 100 ? Math.round(percent) : undefined,
  };
  result.metric = readMetric(sensor, ids, states);
  result.metrics = [result.metric];
  if (sensor.show_all !== false) {
    for (const type of SENSOR_METRICS) {
      if (!ids[type] || !states[ids[type]] || result.metrics.some(metric => metric.id === ids[type])) continue;
      result.metrics.push(readMetric({ metric: type }, ids, states));
    }
  }
  for (const metric of result.metrics) {
    const key = metric.key !== "entity" ? metric.key : SENSOR_METRICS.find(type => metric.id && metric.id === ids[type]);
    metric.stale = Boolean(key) && (result.connection === "offline" ||
      (["temperature", "humidity"].includes(key) && ["waiting", "no_reading", "sensor_not_responding", "radio_offline"].includes(health)));
  }
  return result;
}

function metricNumber(state, binary) {
  if (binary) return state === "on" ? 1 : state === "off" ? 0 : undefined;
  if (state === undefined || state === null || String(state).trim() === "") return undefined;
  const n = Number(state);
  return Number.isFinite(n) ? n : undefined;
}

function readMetric(sensor, ids, states) {
  let key = sensor.metric || "auto";
  if (key === "auto") key = states[ids.temperature] ? "temperature" : states[ids.humidity] ? "humidity" : "water";
  if (!Object.hasOwn(METRICS, key)) key = "water";
  const candidate = key === "entity" ? sensor.metric_entity : ids[key];
  const id = typeof candidate === "string" ? candidate : "";
  const entity = states[id];
  const binary = key === "water" || id?.startsWith("binary_sensor.");
  const defaultUnit = { battery: "%", humidity: "%", temperature: "°C" }[key] || "";
  const unit = sensor.unit || entity?.attributes?.unit_of_measurement || defaultUnit;
  const label = sensor.metric_label || (key === "entity" ? entity?.attributes?.friendly_name || "Показатель" : METRICS[key]);
  const raw = metricNumber(entity?.state, binary);
  const value = key === "battery" && (raw < 0 || raw > 100) ? undefined : raw;
  const text = value === undefined ? "—" : binary
    ? (key === "water" ? (value ? "Вода" : "Сухо") : (value ? "Вкл." : "Выкл."))
    : METRIC_FORMAT.format(value);
  const defaultRange = binary ? [0, 1] : key === "temperature" ? (unit === "°F" ? [-4, 140] : [-20, 60]) : [0, 100];
  const min = binary ? 0 : metricNumber(sensor.min, false) ?? defaultRange[0];
  const max = binary ? 1 : metricNumber(sensor.max, false) ?? defaultRange[1];
  return { id, key, label, value, text, unit: binary ? "" : unit, binary, min, max };
}

function batteryIcon(percent) {
  if (percent === undefined) return "mdi:battery-unknown";
  if (percent < 10) return "mdi:battery-alert-variant-outline";
  if (percent === 100) return "mdi:battery";
  return `mdi:battery-${Math.floor(percent / 10) * 10}`;
}

function thresholdState(sensor, data) {
  const { metric, connection } = data;
  if (metric.binary || metric.value === undefined || metric.stale || (connection === "offline" && metric.key !== "entity")) return undefined;
  if (sensor.low_threshold !== undefined && metric.value < sensor.low_threshold) return "low";
  if (sensor.high_threshold !== undefined && metric.value > sensor.high_threshold) return "high";
  return "normal";
}

function soundFor(sensor, side) {
  const selected = sensor[`${side}_sound`];
  return Object.hasOwn(ALERT_SOUNDS, selected) ? selected : LIMITS[side].sound;
}

function thresholdMessage(side, sensor, metric) {
  const boundary = String(sensor[`${side}_threshold`]).replace(".", ",");
  const unit = metric.unit ? ` ${metric.unit}` : "";
  return `${LIMITS[side].compare} порога: ${boundary}${unit}`;
}

async function openAudio() {
  const Context = window.AudioContext || window.webkitAudioContext;
  if (!Context) throw Error("Браузер не поддерживает звук.");
  const context = new Context();
  try {
    await context.resume();
    return context;
  } catch (error) {
    await context.close();
    throw error;
  }
}

function playAlertSound(context, sound, start = context.currentTime + 0.025) {
  const { notes, duration, wave } = ALERT_SOUNDS[sound];
  notes.forEach((frequency, index) => {
    const time = start + index * (duration + 0.07);
    const oscillator = context.createOscillator();
    const volume = context.createGain();
    oscillator.type = wave;
    oscillator.frequency.value = frequency;
    volume.gain.setValueAtTime(0.001, time);
    volume.gain.exponentialRampToValueAtTime(0.14, time + 0.025);
    volume.gain.exponentialRampToValueAtTime(0.001, time + duration);
    oscillator.connect(volume);
    volume.connect(context.destination);
    oscillator.onended = () => {
      oscillator.disconnect();
      volume.disconnect();
    };
    oscillator.start(time);
    oscillator.stop(time + duration);
  });
  return start + notes.length * ((duration || 0) + 0.07);
}

function historyHours(sensor) {
  const hours = Number(sensor.history_hours);
  return Object.hasOwn(HISTORY_OPTIONS, hours) ? hours : 6;
}

function svgPart(tag, attrs) {
  const node = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [name, value] of Object.entries(attrs)) node.setAttribute(name, value);
  return node;
}

function historyPath(records, metric, start, end) {
  const binary = metric.binary;
  const x = time => 4 + 292 * Math.max(0, Math.min(1, (time - start) / (end - start)));
  const y = value => 70 - 64 * Math.max(0, Math.min(1, (value - metric.min) / (metric.max - metric.min)));
  const commands = [];
  let previous;
  let lastPoint;
  for (const item of records) {
    const time = Date.parse(item.last_changed ?? item.last_updated);
    if (!Number.isFinite(time) || time > end) continue;
    const value = metricNumber(item.state, binary);
    if (previous !== undefined) commands.push(`H${x(time).toFixed(1)}`);
    if (value !== undefined) {
      const px = x(time).toFixed(1), py = y(value).toFixed(1);
      commands.push(previous === undefined ? `M${px},${py}` : `V${py}`);
      lastPoint = { cx: px, cy: py };
    }
    previous = value;
  }
  if (previous !== undefined) commands.push("H296");
  return { path: commands.join(" "), lastPoint };
}

function rangeLabels(metric) {
  const bounds = element("div", "", "range-labels");
  const water = metric.key === "water";
  bounds.append(element("span", metric.binary ? (water ? "Сухо" : "Выкл.") : String(metric.min)),
    element("span", metric.binary ? (water ? "Вода" : "Вкл.") : String(metric.max)));
  return bounds;
}

function metricVisual(view, metric, history, hours) {
  if (view === "number") return null;
  const graphic = element("div", "", `visual visual-${view}`);
  if (metric.max <= metric.min) return element("p", "Укажите максимум больше минимума.", "visual-note");
  if (view !== "graph" && metric.value === undefined) return null;
  if (view === "graph") {
    if (!metric.id) return element("p", "Выберите сущность для графика.", "visual-note");
    if (!history) return element("p", "Загрузка истории…", "visual-note");
    if (history.error) return element("p", "История Home Assistant недоступна.", "visual-note");
    const { path, lastPoint } = historyPath(history.records, metric, history.start, history.end);
    if (!path) return element("p", "Нет показаний за выбранный период.", "visual-note");
    const chart = svgPart("svg", { viewBox: "0 0 300 76", role: "img", "aria-label": `История: ${metric.label}` });
    for (const y of [6, 38, 70]) chart.append(svgPart("line", { x1: 4, x2: 296, y1: y, y2: y, class: "graph-grid" }));
    chart.append(svgPart("path", { d: path, class: "graph-line" }));
    if (lastPoint) chart.append(svgPart("circle", { ...lastPoint, r: 2.8, class: "graph-point" }));
    graphic.append(chart, rangeLabels(metric), element("div", HISTORY_OPTIONS[hours], "visual-note"));
    return graphic;
  }
  const ratio = Math.max(0, Math.min(1, (metric.value - metric.min) / (metric.max - metric.min)));
  if (view === "gauge") {
    const gauge = svgPart("svg", { viewBox: "0 0 160 92", role: "img", "aria-label": `${metric.label}: ${metric.text} ${metric.unit}` });
    const arc = {d: "M16 77 A64 64 0 0 1 144 77", pathLength: 100};
    gauge.append(svgPart("path", { ...arc, class: "gauge-track" }));
    if (ratio > 0) gauge.append(svgPart("path", { ...arc, class: "gauge-fill", "stroke-dasharray": `${ratio * 100} 100` }));
    const angle = Math.PI * (1 - ratio);
    gauge.append(svgPart("line", { x1: 80, y1: 77, x2: 80 + 51 * Math.cos(angle), y2: 77 - 51 * Math.sin(angle), class: "gauge-needle" }),
      svgPart("circle", { cx: 80, cy: 77, r: 4, class: "graph-point" }));
    graphic.append(gauge);
  } else {
    const track = element("div", "", view === "level" ? "level-track" : "bar-track");
    const fill = element("div", "", "track-fill");
    fill.style.setProperty("--fill", `${ratio * 100}%`);
    track.append(fill);
    track.setAttribute("aria-hidden", "true");
    graphic.append(track);
  }
  graphic.append(rangeLabels(metric));
  return graphic;
}

function setMetricStyle(node, sensor, metric) {
  const style = sensor.metric_styles?.[metric.key];
  const size = style?.font_size || sensor.font_size || "normal";
  node.style.setProperty("--reading-size", SIZES[size]?.[1] || SIZES.normal[1]);
  node.style.setProperty("--hud-number-size", HUD_SIZES[size] || HUD_SIZES.normal);
  for (const [key, variable] of [["accent_color", "--hud-accent"], ["value_color", "--value-color"], ["label_color", "--label-color"]]) {
    if (COLOR.test(style?.[key] || "")) node.style.setProperty(variable, style[key]);
  }
  if (metric.key === "battery" && metric.value !== undefined && metric.value < 30) {
    node.classList.add("battery-warning");
    node.style.setProperty("--hud-accent", metric.value < 20 ? "var(--error-color,#ff7189)" : "var(--warning-color,#f6bf64)");
  }
}

function hudReadout(metric) {
  const reading = element("div", "", "metric-module hud-readout");
  const known = metric.value !== undefined;
  const hasRange = metric.max > metric.min;
  const ratio = known && hasRange ? Math.max(0, Math.min(1, (metric.value - metric.min) / (metric.max - metric.min))) : 0;
  const dial = element("div", "", "hud-dial");
  const svg = svgPart("svg", { viewBox: "0 0 112 112", "aria-hidden": "true" });
  const center = { cx: 56, cy: 56, fill: "none" };
  svg.append(svgPart("circle", { ...center, r: 52, class: "hud-outline" }),
    svgPart("circle", { ...center, r: 45, class: "hud-ticks" }),
    svgPart("circle", { ...center, r: 39, class: "hud-inner" }));
  if (ratio > 0) svg.append(svgPart("circle", { ...center, r: 49, class: "hud-arc",
    pathLength: 100, transform: "rotate(-90 56 56)", "stroke-dasharray": `${ratio * 100} 100` }));
  const value = element("div", "", "hud-value");
  value.append(element("span", metric.text, `hud-number${metric.binary || metric.text.length > 4 ? " hud-text-value" : ""}`));
  if (known && metric.unit) value.append(element("span", metric.unit, "hud-unit"));
  dial.append(svg, value);
  const info = element("div", "", "hud-info");
  const label = element("div", metric.label, "hud-label");
  label.prepend(icon(METRIC_ICONS[metric.key] || "mdi:gauge"));
  const segments = element("div", "", "hud-segments");
  segments.setAttribute("aria-hidden", "true");
  for (let i = 1; i <= 12; i++) {
    segments.append(element("i", "", i <= Math.round(ratio * 12) ? "filled" : ""));
  }
  info.append(label, segments);
  if (metric.stale && known) info.append(element("span", "Последнее показание", "hud-note"));
  else if (!known) info.append(element("span", "Нет показаний", "hud-note"));
  else if (!hasRange) info.append(element("span", "Проверьте минимум и максимум", "hud-note"));
  else if (!metric.binary) info.append(rangeLabels(metric));
  if (!hasRange || !known) reading.classList.add("hud-idle");
  if (metric.stale) reading.classList.add("hud-stale");
  reading.append(dial, info);
  return reading;
}

function automationYaml(trigger, data, sensor) {
  const quote = value => JSON.stringify(String(value));
  const details = {
    water: [data.ids.water, "Вода", sensor.alert_text || DEFAULT_ALERT, "state", 'to: "on"'],
    connection: [data.ids.connection, "Связь потеряна", "Датчик не в сети", "state", 'to: ["off", "unavailable"]'],
    battery: [data.ids.battery, "Низкий заряд", "Заряд батареи ниже 20%", "numeric_state", "below: 20"],
  };
  if (Object.hasOwn(LIMITS, trigger)) {
    details[trigger] = [data.metric.id, LIMITS[trigger].label, thresholdMessage(trigger, sensor, data.metric),
      "numeric_state", `${trigger === "low" ? "below" : "above"}: ${sensor[`${trigger}_threshold`]}`];
  }
  const [entityId, title, message, type, condition] = details[trigger];
  return [
    `alias: ${quote(`${title} · ${data.name}`)}`,
    "triggers:",
    `  - trigger: ${type}`,
    `    entity_id: ${quote(entityId)}`,
    ...(trigger === "connection" ? ['    from: "on"'] : []),
    `    ${condition}`,
    "actions:",
    "  - action: persistent_notification.create",
    "    data:",
    `      title: ${quote(data.name)}`,
    `      message: ${quote(message)}`,
    `      notification_id: ${quote(`esp_receiver_${trigger}_${entityId}`)}`,
    "mode: single",
  ].join("\n");
}

const CARD_STYLE = `
:host { display:block; color:var(--primary-text-color); }
ha-card { overflow:hidden; background:#050f18; color:#effcff; --primary-text-color:#effcff; --secondary-text-color:#9abac6; --secondary-background-color:#0d202a; --divider-color:#23414d; --primary-color:#27eff2; --success-color:#52e0ad; --error-color:#ff7189; --warning-color:#f6bf64; }
header { display:flex; justify-content:space-between; align-items:center; gap:12px; padding:18px 18px 14px; }
.header-status { display:flex; flex-wrap:wrap; align-items:center; justify-content:flex-end; gap:4px 8px; }
h2 { font-size:19px; font-weight:650; margin:0; overflow-wrap:anywhere; }
.badge { display:inline-flex; gap:5px; align-items:center; font-size:12px; color:var(--secondary-text-color); }
.badge ha-icon { --mdc-icon-size:17px; }
.online { color:var(--success-color,#19885d); }
.offline,.critical { color:var(--error-color,#c33545); }
.low { color:var(--warning-color,#a96b00); }
.rows { list-style:none; padding:0 16px; margin:0; }
.row { --hud-accent:#27eff2; --hud-panel:#061822; --value-color:#e9fdff; --label-color:#92dee4; border-top:1px solid var(--divider-color,#d4d9da); display:grid; grid-template-columns:36px minmax(0,1fr) auto 36px; align-items:center; gap:8px 10px; padding:13px 0 15px; }
.sensor-icon { display:grid; place-items:center; width:36px; height:36px; border-radius:10px; background:var(--secondary-background-color,#f1f4f7); color:var(--primary-color,#2374a4); }
.name { font-weight:600; overflow-wrap:anywhere; }
.water { display:block; font-size:12px; color:var(--secondary-text-color); }
.measurements { grid-column:1/-1; display:grid; gap:8px; grid-template-columns:repeat(auto-fit,minmax(min(100%,228px),1fr)); }
.metric-module { min-width:0; font-family:var(--reading-font,inherit); }
.reading { padding:8px 12px; border:1px solid var(--divider-color); border-radius:8px; background:var(--hud-panel); }
.reading-label { color:var(--label-color,var(--secondary-text-color)); font-size:.86rem; }
.name { color:var(--label-color,var(--primary-text-color)); font-family:var(--reading-font,inherit); }
.reading-value { display:flex; flex-wrap:wrap; align-items:baseline; column-gap:8px; line-height:1.1; color:var(--value-color,var(--primary-text-color)); }
.reading-number { font-size:var(--reading-size,2.5rem); font-weight:690; font-variant-numeric:tabular-nums; overflow-wrap:anywhere; }
.reading-unit { font-size:1rem; }
.visual { color:var(--value-color,var(--primary-color,#2374a4)); margin-top:8px; }
.visual svg { display:block; width:100%; overflow:visible; }
.visual-gauge { max-width:235px; }
.bar-track,.level-track { overflow:hidden; background:var(--secondary-background-color,#e8edf1); border:1px solid var(--divider-color,#d4d9da); border-radius:8px; }
.bar-track { height:13px; }
.visual-level { display:flex; align-items:stretch; gap:8px; }
.level-track { width:38px; height:100px; display:flex; align-items:flex-end; }
.track-fill { background:currentColor; width:var(--fill); height:100%; }
.level-track .track-fill { width:100%; height:var(--fill); }
.range-labels { display:flex; justify-content:space-between; margin-top:4px; color:var(--secondary-text-color); font-size:.75rem; }
.visual-level .range-labels { flex-direction:column-reverse; margin:0; }
.visual-note { margin:4px 0 0; color:var(--secondary-text-color); font-size:.75rem; }
.graph-grid { stroke:var(--divider-color,#d4d9da); }
.graph-line,.gauge-track,.gauge-fill,.gauge-needle { fill:none; stroke:currentColor; stroke-linecap:round; stroke-linejoin:round; }
.graph-line { stroke-width:2.2px; }.graph-point { fill:currentColor; }
.gauge-track { stroke:var(--divider-color,#d4d9da); }.gauge-track,.gauge-fill { stroke-width:9px; }.gauge-needle { stroke-width:2.5px; }
.hud-readout { --cut:13px; min-height:103px; position:relative; isolation:isolate; display:grid; grid-template-columns:clamp(83px,29%,112px) minmax(0,1fr); align-items:center; gap:10px; padding:8px 13px 8px 9px; color:var(--hud-accent); }
.hud-readout::before,.hud-readout::after { content:""; position:absolute; pointer-events:none; clip-path:polygon(var(--cut) 0,calc(100% - var(--cut)) 0,100% var(--cut),100% calc(100% - var(--cut)),calc(100% - var(--cut)) 100%,0 100%,0 var(--cut)); }
.hud-readout::before { inset:0; z-index:-2; background:currentColor; opacity:.8; }
.hud-readout::after { --cut:12px; inset:1px; z-index:-1; background:linear-gradient(145deg,transparent 40%,#0004),var(--hud-panel); }
.hud-dial { position:relative; width:100%; aspect-ratio:1; display:grid; place-items:center; }
.hud-dial svg { position:absolute; inset:0; width:100%; height:100%; }
.hud-outline,.hud-inner,.hud-ticks,.hud-arc { stroke:currentColor; }
.hud-outline { stroke-width:1.2; }.hud-inner { stroke-width:1; opacity:.48; }
.hud-ticks { stroke-width:4; stroke-dasharray:3.8 3.5; opacity:.46; }
.hud-arc { stroke-width:2; filter:drop-shadow(0 0 3px currentColor); }
.hud-value { position:relative; display:grid; justify-items:center; line-height:1; color:var(--value-color); }
.hud-number { font-size:var(--hud-number-size,1.34rem); font-weight:700; font-variant-numeric:tabular-nums; }
.hud-text-value { font-size:min(var(--hud-number-size,1.34rem),1.2rem); }
.hud-unit { font-size:.69rem; margin-top:4px; color:var(--label-color); }
.hud-info { min-width:0; display:grid; gap:6px; }
.hud-info::before { content:""; margin-left:auto; width:24px; height:4px; background:repeating-linear-gradient(55deg,currentColor 0 2px,transparent 2px 5px); opacity:.55; }
.hud-label { display:flex; align-items:center; gap:5px; color:var(--label-color); font-weight:630; font-size:.77rem; letter-spacing:.065em; text-transform:uppercase; overflow-wrap:anywhere; }
.hud-label ha-icon { color:var(--hud-accent); flex:none; --mdc-icon-size:16px; }
.hud-segments { display:grid; grid-template-columns:repeat(12,minmax(0,1fr)); gap:3px; height:14px; padding:2px 0; border-block:1px solid currentColor; }
.hud-segments i { background:currentColor; opacity:.18; }.hud-segments i.filled { opacity:.88; box-shadow:0 0 5px -1px currentColor; }
.hud-readout .range-labels { color:var(--label-color); margin:0; opacity:.78; }
.hud-note { color:var(--label-color); font-size:.71rem; }
.battery-warning .hud-value,.battery-warning .reading-value { color:var(--hud-accent); }
.hud-idle .hud-arc,.hud-stale .hud-arc { filter:none; }.hud-stale .hud-segments { opacity:.56; }
.metrics { display:flex; align-items:center; justify-content:flex-end; gap:9px; }
.battery { min-width:47px; justify-content:flex-end; white-space:nowrap; }
.link-text { white-space:nowrap; }
@media (max-width:450px) { .link-text { display:none; } }
.icon-button { color:var(--primary-text-color); display:grid; place-items:center; width:36px; height:36px; padding:0; background:transparent; border:0; border-radius:8px; cursor:pointer; }
.icon-button:hover,.icon-button:focus-visible { background:var(--secondary-background-color,#f1f4f7); }
.alert { grid-column:2/-1; display:flex; align-items:center; gap:7px; color:var(--error-color,#c33545); font-size:13px; font-weight:650; }
.alert ha-icon { --mdc-icon-size:17px; flex:none; animation:blink 1s alternate infinite; }
.threshold-alert { color:var(--error-color,#c33545); background:var(--secondary-background-color,#f1f4f7); padding:6px 9px; border-radius:6px; }
.threshold-alert ha-icon { animation:none; }
@keyframes blink { to { opacity:.35; } }
@media (prefers-reduced-motion:reduce) { .alert ha-icon { animation:none; } }
.empty { margin:0; padding:10px 18px 20px; color:var(--secondary-text-color); }
dialog { box-sizing:border-box; width:min(490px,calc(100% - 24px)); border:1px solid var(--divider-color,#d4d9da); border-radius:15px; padding:20px; background:var(--card-background-color,#fff); color:var(--primary-text-color,#142c38); }
dialog::backdrop { background:#0b223782; }
dialog p { font-size:13px; }
select,textarea { box-sizing:border-box; width:100%; margin:8px 0; padding:8px; color:inherit; background:var(--secondary-background-color,#f1f4f7); border:1px solid var(--divider-color,#d4d9da); border-radius:5px; }
textarea { min-height:180px; resize:vertical; }
.actions { display:flex; align-items:center; flex-wrap:wrap; gap:9px; margin-top:8px; }
.actions button,.actions a { cursor:pointer; border:1px solid var(--divider-color,#d4d9da); border-radius:6px; padding:7px 10px; background:var(--secondary-background-color,#f1f4f7); color:inherit; font:inherit; text-decoration:none; }
.copy-status { margin-bottom:0; }
`;

class EspReceiverCard extends HTMLElement {
  constructor() {
    super();
    const root = this.attachShadow({ mode: "open" });
    const style = element("style", CARD_STYLE);
    this.card = element("ha-card");
    this.dialog = element("dialog");
    this.history = new Map();
    this.thresholdStates = new Map();
    root.append(style, this.card, this.dialog);
  }

  connectedCallback() {
    this.render();
    this.loadHistory();
    this.historyTimer = setInterval(() => this.loadHistory(), HISTORY_REFRESH);
  }

  disconnectedCallback() {
    clearInterval(this.historyTimer);
    this.historyRequest = undefined;
    this.closeAudio();
  }

  static getConfigElement() {
    return element("esp-receiver-card-editor");
  }

  static getStubConfig(hass) {
    const gateway = Object.keys(hass?.states ?? {}).map(id => GATEWAY_ENTITY.exec(id) || RADIO_ENTITY.exec(id)).find(Boolean);
    return { gateway_id: gateway?.[1] || "", sensors: [] };
  }

  setConfig(config) {
    this.config = normalizeConfig(config);
    this.history.clear();
    this.historyRequest = undefined;
    this.lastView = undefined;
    this.render();
    this.loadHistory();
  }

  set hass(value) {
    this._hass = value;
    this.render();
    this.loadHistory();
  }

  closeAudio() {
    const context = this.audio;
    this.audio = undefined;
    this.lastView = undefined;
    context?.close().catch(() => {});
  }

  async toggleSound() {
    this.audioError = "";
    if (this.audio) {
      this.closeAudio();
      this.render();
      return;
    }
    if (this.audioStarting) return;
    this.audioStarting = true;
    try {
      const context = await openAudio();
      if (!this.isConnected) {
        await context.close();
        return;
      }
      this.audio = context;
      this.audioUntil = 0;
      this.thresholdStates.clear();
    } catch {
      this.audioError = "Не удалось включить звук в браузере.";
    } finally {
      this.audioStarting = false;
      this.lastView = undefined;
      this.render();
    }
  }

  updateThresholdSounds(sensors, readings) {
    if (this.audio?.state !== "running" || !this.isConnected) return;
    const next = new Map();
    const sounds = new Set();
    sensors.forEach((sensor, index) => {
      if (sensor.low_threshold === undefined && sensor.high_threshold === undefined) return;
      const data = readings[index];
      if (data.metric.binary) return;
      const current = thresholdState(sensor, data);
      const key = JSON.stringify([data.metric.id, sensor.low_threshold, sensor.high_threshold]);
      const previous = this.thresholdStates.get(sensor.id);
      const oldState = previous?.key === key ? previous.state : undefined;
      if (Object.hasOwn(LIMITS, current) && current !== oldState) sounds.add(soundFor(sensor, current));
      next.set(sensor.id, { key, state: current ?? oldState });
    });
    this.thresholdStates = next;
    for (const sound of sounds) {
      if (sound === "silent") continue;
      this.audioUntil = playAlertSound(this.audio, sound, Math.max(this.audio.currentTime + 0.025, this.audioUntil));
    }
  }

  getCardSize() {
    return Math.max(2, 1 + (this.config?.sensors.reduce((size, sensor) =>
      size + (sensor.presentation && sensor.presentation !== "number" ? 5 : 3), 0) || 0));
  }

  async loadHistory() {
    if (!this.isConnected || !this.config || !this._hass?.callApi) return;
    const groups = new Map();
    for (const sensor of this.config.sensors) {
      if (sensor.presentation !== "graph") continue;
      const { id } = readSensor(this.config, sensor, this._hass).metric;
      if (!id) continue;
      const hours = historyHours(sensor);
      if (!groups.has(hours)) groups.set(hours, new Set());
      groups.get(hours).add(id);
    }
    if (!groups.size) return;
    const key = JSON.stringify([...groups].map(([hours, ids]) => [hours, [...ids]]));
    const now = Date.now();
    if (this.historyRequest?.key === key && now - this.historyRequest.now < HISTORY_REFRESH) return;
    const request = { key, now };
    this.historyRequest = request;
    await Promise.all([...groups].map(async ([hours, requested]) => {
      const start = now - hours * 3600000;
      const params = new URLSearchParams({
        filter_entity_id: [...requested].join(","),
        end_time: new Date(now).toISOString(), minimal_response: "", no_attributes: "",
      });
      let byId;
      let error = false;
      try {
        const series = await this._hass.callApi("GET", `history/period/${new Date(start).toISOString()}?${params}`);
        byId = new Map(series.filter(history => history.length).map(history => [history[0].entity_id, history]));
      } catch {
        error = true;
      }
      if (this.historyRequest !== request || !this.isConnected) return;
      for (const id of requested) this.history.set(`${hours}/${id}`, { records: byId?.get(id) || [], start, end: now, error });
    }));
    if (this.historyRequest === request && this.isConnected) {
      this.lastView = undefined;
      this.render();
    }
  }

  showAutomation(sensor, data) {
    const body = element("div");
    body.append(element("h2", `Автоматизация · ${data.name}`));
    const select = element("select");
    select.setAttribute("aria-label", "Событие автоматизации");
    const events = [["water", "Обнаружена вода"], ["connection", "Датчик не в сети"], ["battery", "Заряд ниже 20%"]]
      .filter(([value]) => data.ids[value]);
    if (data.metric.id && !data.metric.binary) {
      for (const [side, limit] of Object.entries(LIMITS)) {
        if (sensor[`${side}_threshold`] !== undefined) events.push([side, limit.label]);
      }
    }
    for (const [value, label] of events) {
      const option = element("option", label);
      option.value = value;
      select.append(option);
    }
    if (!select.options.length) return;
    const output = element("textarea");
    output.readOnly = true;
    output.setAttribute("aria-label", "YAML автоматизации");
    const update = () => { output.value = automationYaml(select.value, data, sensor); };
    select.addEventListener("change", update);
    update();
    const actions = element("div", "", "actions");
    const copy = element("button", "Копировать YAML");
    const status = element("p", "", "copy-status");
    status.setAttribute("role", "status");
    copy.onclick = async () => {
      try {
        await navigator.clipboard.writeText(output.value);
        status.textContent = "YAML скопирован.";
      } catch {
        output.focus();
        output.select();
        status.textContent = "Текст выделен. Скопируйте его вручную.";
      }
    };
    const link = element("a", "Автоматизации HA");
    link.href = HA_AUTOMATIONS;
    link.target = "_blank";
    link.rel = "noopener";
    const close = element("button", "Закрыть");
    close.onclick = () => this.dialog.close();
    actions.append(copy, link, close);
    body.append(select, element("p", "В новой автоматизации выберите «Редактировать в YAML», вставьте код и сохраните."), output, actions, status);
    this.dialog.replaceChildren(body);
    this.dialog.showModal();
  }

  render() {
    if (!this.config) return;
    const states = this._hass?.states ?? {};
    const { gateway_id: gateway, sensors } = this.config;
    const gatewayEntity = this.config.gateway_entity || (gateway && `binary_sensor.esp_receiver_${gateway}_gateway`);
    const gatewayState = states[gatewayEntity]?.state;
    const readings = sensors.map(sensor => readSensor(this.config, sensor, this._hass));
    this.updateThresholdSounds(sensors, readings);
    const signature = JSON.stringify([gatewayState, readings]);
    if (this.lastView === signature) return;
    this.lastView = signature;
    const header = element("header");
    header.append(element("h2", this.config.title || DEFAULT_TITLE));
    const headerStatus = element("div", "", "header-status");
    if (gatewayEntity) {
      const state = gatewayState === "on" ? "online" : ["off", "unavailable"].includes(gatewayState) ? "offline" : "";
      const badge = element("span", state === "online" ? "Шлюз в сети" : state === "offline" ? "Шлюз не в сети" : "Шлюз · нет данных", `badge ${state}`);
      badge.prepend(icon("mdi:access-point"));
      headerStatus.append(badge);
    }
    const hasSound = sensors.some((sensor, i) => !readings[i].metric.binary &&
      Object.keys(LIMITS).some(side => sensor[`${side}_threshold`] !== undefined && soundFor(sensor, side) !== "silent"));
    if (hasSound || this.audio) {
      const active = Boolean(this.audio);
      const sound = iconButton(active ? "mdi:volume-high" : "mdi:volume-off",
        active ? "Выключить звук оповещений" : "Включить звук оповещений",
        () => this.toggleSound());
      sound.setAttribute("aria-pressed", String(active));
      sound.classList.add("threshold-sound-toggle");
      headerStatus.append(sound);
    }
    if (this.audioError) headerStatus.append(element("span", this.audioError, "badge critical"));
    header.append(headerStatus);
    const rows = element("ul", "", "rows");
    sensors.forEach((sensor, index) => rows.append(this.sensorRow(sensor, readings[index])));
    this.card.replaceChildren(header, sensors.length ? rows : element("p", "Добавьте датчики в настройках карточки.", "empty"));
  }

  sensorRow(sensor, data) {
    const row = element("li", "", "row");
    row.style.setProperty("--reading-font", FONTS[sensor.font]?.[1] || FONTS.system[1]);
    if (COLOR.test(sensor.accent_color || "")) row.style.setProperty("--hud-accent", sensor.accent_color);
    if (COLOR.test(sensor.panel_color || "")) row.style.setProperty("--hud-panel", sensor.panel_color);
    if (COLOR.test(sensor.value_color || "")) row.style.setProperty("--value-color", sensor.value_color);
    if (COLOR.test(sensor.label_color || "")) row.style.setProperty("--label-color", sensor.label_color);
    const mark = element("div", "", "sensor-icon");
    const metric = data.metric;
    mark.append(icon(sensor.icon || METRIC_ICONS[metric.key] || "mdi:gauge"));
    const title = element("div", data.name, "name");
    const healthLabel = {
      gateway_offline: "Шлюз не в сети",
      waiting: "Ожидаем показания",
      no_reading: "Нет свежих показаний",
      sensor_not_responding: "Датчик DHT не отвечает",
      radio_unknown: "Связь неизвестна",
    }[data.health];
    if (healthLabel) title.append(element("span", healthLabel, "water"));
    if (!data.metrics.some(reading => reading.id === data.ids.water) && data.water !== "unknown") {
      title.append(element("span", data.water === "on" ? "Вода" : "Сухо", "water"));
    }
    const metrics = element("div", "", "metrics");
    const link = element("span", "", `badge ${data.connection}`);
    link.title = { online: "В сети", offline: "Не в сети", unknown: "Связь неизвестна" }[data.connection];
    link.setAttribute("role", "img");
    link.setAttribute("aria-label", link.title);
    link.append(icon({ online: "mdi:signal", offline: "mdi:signal-off", unknown: "mdi:help-circle-outline" }[data.connection]));
    link.append(element("span", link.title, "link-text"));
    const charge = data.battery;
    const battery = element("span", charge === undefined ? "—" : `${charge}%`,
      `badge battery ${charge < 20 ? "critical" : charge < 30 ? "low" : ""}`);
    battery.title = charge === undefined ? "Заряд неизвестен" : `Заряд около ${charge}%`;
    battery.prepend(icon(batteryIcon(charge)));
    metrics.append(link);
    if (!data.metrics.some(reading => reading.key === "battery" || (reading.id && reading.id === data.ids.battery))) metrics.append(battery);
    const automation = iconButton("mdi:robot-outline", `Автоматизация · ${data.name}`, () => this.showAutomation(sensor, data));
    automation.disabled = !data.metric.id && !Object.values(data.ids).some(Boolean);
    row.append(mark, title, metrics, automation);
    const readings = element("div", "", "measurements");
    const hours = historyHours(sensor);
    for (const [index, item] of data.metrics.entries()) {
      const view = index === 0 && Object.hasOwn(VIEWS, sensor.presentation) ? sensor.presentation : "hud";
      const reading = view === "hud" ? hudReadout(item) : element("div", "", "metric-module reading");
      setMetricStyle(reading, sensor, item);
      if (view !== "hud") {
        const value = element("div", "", "reading-value");
        value.append(element("span", item.text, "reading-number"));
        if (item.unit && item.value !== undefined) value.append(element("span", item.unit, "reading-unit"));
        reading.append(element("div", item.label, "reading-label"), value);
        if (item.stale && item.value !== undefined) reading.append(element("div", "Последнее показание", "visual-note"));
        const visual = metricVisual(view, item, this.history.get(`${hours}/${item.id}`), hours);
        if (visual) reading.append(visual);
      }
      reading.dataset.metric = item.key;
      readings.append(reading);
    }
    row.append(readings);
    const exceeded = thresholdState(sensor, data);
    if (Object.hasOwn(LIMITS, exceeded)) {
      const alert = element("div", thresholdMessage(exceeded, sensor, metric), "alert threshold-alert");
      alert.prepend(icon(LIMITS[exceeded].icon));
      row.append(alert);
    }
    if (data.water === "on" && data.connection !== "offline") {
      const alert = element("div", sensor.alert_text || DEFAULT_ALERT, "alert");
      alert.prepend(icon("mdi:water-alert"));
      row.append(alert);
    }
    return row;
  }
}

const EDITOR_STYLE = `
:host { display:block; padding:8px 0; color:var(--primary-text-color); }
label { display:block; margin:8px 0; font-size:13px; }
input,select { display:block; box-sizing:border-box; width:100%; margin-top:4px; padding:8px; font:inherit; background:var(--secondary-background-color,#f1f4f7); color:var(--primary-text-color); border:1px solid var(--divider-color,#d4d9da); border-radius:5px; }
input[type=color] { height:36px; padding:3px; }
.editor-grid { display:grid; gap:0 10px; grid-template-columns:repeat(auto-fit,minmax(min(100%,145px),1fr)); }
.icon-field { display:flex; align-items:flex-end; gap:8px; }.icon-field label { flex:1; }.icon-field ha-icon { margin-bottom:13px; }
fieldset { margin:12px 0; padding:4px 10px 10px; border:1px solid var(--divider-color,#d4d9da); border-radius:7px; }
legend { padding:0 5px; font-weight:600; }
.sound-picker { display:flex; gap:6px; align-items:flex-end; }.sound-picker label { flex:1; }.sound-picker button { margin-bottom:8px; }
details { margin-top:8px; padding:9px; border:1px solid var(--divider-color,#d4d9da); border-radius:7px; }
summary { cursor:pointer; font-weight:600; }
.controls { display:flex; gap:8px; align-items:flex-end; flex-wrap:wrap; margin-top:8px; }
.controls label { margin:0; min-width:6em; }
button { border:1px solid var(--divider-color,#d4d9da); padding:8px; border-radius:5px; background:var(--secondary-background-color,#f1f4f7); color:inherit; cursor:pointer; }
.hint { color:var(--secondary-text-color); font-size:12px; }
.error { color:var(--error-color,#c33545); }
`;

function inputField(label, value, placeholder = "", onChange) {
  const wrapper = element("label", label);
  const input = element("input");
  input.value = value ?? "";
  input.placeholder = placeholder;
  if (onChange) input.addEventListener("change", () => onChange(input.value.trim()));
  wrapper.append(input);
  return { wrapper, input };
}

function selectField(label, value, choices, onChange) {
  const wrapper = element("label", label);
  const select = element("select");
  for (const [key, name] of choices) {
    const option = element("option", name);
    option.value = key;
    select.append(option);
  }
  if ([...select.options].some(option => option.value === String(value))) select.value = value;
  if (onChange) select.addEventListener("change", () => onChange(select.value));
  wrapper.append(select);
  return { wrapper, select };
}

function colorField(label, value, fallback, onChange) {
  const field = inputField(label, COLOR.test(value || "") ? value : fallback, "", onChange);
  field.input.type = "color";
  const reset = element("button", "По умолчанию");
  reset.type = "button";
  reset.addEventListener("click", () => onChange(""));
  const group = element("div");
  group.append(field.wrapper, reset);
  return group;
}

class EspReceiverCardEditor extends HTMLElement {
  constructor() {
    super();
    const root = this.attachShadow({ mode: "open" });
    this.content = element("div");
    this.metricStyleSelection = new Map();
    root.append(element("style", EDITOR_STYLE), this.content);
  }

  setConfig(config) {
    this.config = normalizeConfig(config);
    this.render();
  }

  set hass(value) {
    this._hass = value;
    if (!this.config) return;
    const signature = discoveredSensors(value, this.config.gateway_id).join(",");
    if (signature !== this.availableIds) {
      this.availableIds = signature;
      this.render();
    }
  }

  disconnectedCallback() {
    this.previewAudio?.close().catch(() => {});
    this.previewAudio = undefined;
  }

  async previewSound(sound, status) {
    if (sound === "silent") return;
    this.previewAudio?.close().catch(() => {});
    this.previewAudio = undefined;
    try {
      const context = await openAudio();
      if (!this.isConnected) {
        await context.close();
        return;
      }
      this.previewAudio = context;
      const end = playAlertSound(context, sound);
      status.textContent = ALERT_SOUNDS[sound].label;
      setTimeout(() => {
        if (this.previewAudio !== context) return;
        this.previewAudio = undefined;
        context.close().catch(() => {});
      }, 1000 * (end - context.currentTime) + 100);
    } catch {
      status.textContent = "Не удалось воспроизвести звук.";
    }
  }

  thresholdEditor(sensor, set) {
    const fields = element("fieldset");
    fields.append(element("legend", "Пороги и звук"));
    const grid = element("div", "", "editor-grid");
    const status = element("p", "", "hint");
    status.setAttribute("role", "status");
    for (const [side, limit] of Object.entries(LIMITS)) {
      const group = element("div");
      const key = `${side}_threshold`;
      const threshold = inputField(limit.label, sensor[key], "Выключен", value => set(key, value));
      threshold.input.type = "number";
      threshold.input.step = "any";
      const sound = selectField("Звук", soundFor(sensor, side),
        Object.entries(ALERT_SOUNDS).map(([id, item]) => [id, item.label]), value => set(`${side}_sound`, value));
      const trySound = element("button", "Прослушать");
      trySound.type = "button";
      trySound.disabled = sound.select.value === "silent";
      trySound.addEventListener("click", () => this.previewSound(sound.select.value, status));
      const picker = element("div", "", "sound-picker");
      picker.append(sound.wrapper, trySound);
      group.append(threshold.wrapper, picker);
      grid.append(group);
    }
    fields.append(grid, element("p", "Пороги относятся к числовому показателю. Пустое поле выключает порог.", "hint"), status);
    return fields;
  }

  update(patch) {
    try {
      this.config = normalizeConfig({ ...this.config, ...patch });
      this.render();
      this.dispatchEvent(new CustomEvent("config-changed", {
        detail: { config: this.config }, bubbles: true, composed: true,
      }));
    } catch (error) {
      this.error.textContent = error.message;
    }
  }

  render() {
    const opened = new Set([...this.content.querySelectorAll("details[open]")].map(node => node.dataset.id));
    if (this.openNext) opened.add(this.openNext);
    this.openNext = undefined;
    const { sensors, gateway_id: gateway, title } = this.config;
    const titleField = inputField("Заголовок", title, DEFAULT_TITLE, value => this.update({ title: value }));
    const gatewayField = inputField("ID шлюза", gateway, "49341f", value => this.update({ gateway_id: value }));
    const gatewayEntity = inputField("Сущность связи шлюза (при необходимости)", this.config.gateway_entity,
      gateway ? `binary_sensor.esp_receiver_${gateway}_gateway` : "", value => this.update({ gateway_entity: value }));
    const entries = sensors.map((sensor, index) => {
      const details = element("details");
      details.dataset.id = String(sensor.id);
      details.open = opened.has(String(sensor.id));
      details.append(element("summary", `№${sensor.id} · ${sensor.name || "Датчик"}`));
      const ids = entityIds(gateway, sensor);
      const set = (key, value) => this.update({
        sensors: sensors.map((row, i) => i === index ? { ...row, [key]: value } : row),
      });
      const appearance = element("div", "", "editor-grid");
      for (const [key, label, choices, fallback] of [
        ["presentation", "Вид основного показателя", Object.entries(VIEWS), "hud"],
        ["metric", "Основной показатель", Object.entries(METRICS), "auto"],
        ["font", "Шрифт", Object.entries(FONTS).map(([id, [name]]) => [id, name]), "system"],
        ["font_size", "Размер показания", Object.entries(SIZES).map(([id, [name]]) => [id, name]), "normal"],
      ]) {
        appearance.append(selectField(label, sensor[key] || fallback, choices, value => set(key, value)).wrapper);
      }
      appearance.append(selectField("Показания в карточке", sensor.show_all === false ? "main" : "all",
        [["all", "Все доступные"], ["main", "Только основное"]], value => set("show_all", value === "all")).wrapper);
      for (const [key, label] of [["accent_color", "Контур и шкала"], ["panel_color", "Фон показаний"],
        ["value_color", "Цвет значения"], ["label_color", "Цвет подписей"]]) {
        appearance.append(colorField(label, sensor[key], HUD_COLORS[key], value => set(key, value)));
      }
      const iconField = inputField("Иконка MDI", sensor.icon, "mdi:water-outline", value => set("icon", value));
      iconField.input.setAttribute("list", "receiver-icons");
      const iconGroup = element("div", "", "icon-field");
      iconGroup.append(iconField.wrapper, icon(sensor.icon || "mdi:water-outline"));
      details.append(inputField("Название", sensor.name, "Подвал", value => set("name", value)).wrapper, iconGroup, appearance);
      const styles = element("details");
      styles.dataset.id = `metrics-${sensor.id}`;
      styles.open = opened.has(styles.dataset.id);
      styles.append(element("summary", "Оформление отдельного показания"));
      const measured = readSensor(this.config, sensor, this._hass);
      const styleOptions = [...new Set(measured.metrics.map(metric => metric.key).concat(SENSOR_METRICS))];
      const selection = this.metricStyleSelection.get(sensor.id) || measured.metric.key;
      const chosenMetric = styleOptions.includes(selection) ? selection : styleOptions[0];
      styles.append(selectField("Показание", chosenMetric, styleOptions.map(key => [key, METRICS[key]]), value => {
        this.metricStyleSelection.set(sensor.id, value);
        this.render();
      }).wrapper);
      const individualStyle = sensor.metric_styles?.[chosenMetric] || {};
      const setStyle = (key, value) => set("metric_styles", {
        ...sensor.metric_styles,
        [chosenMetric]: { ...individualStyle, [key]: value },
      });
      const fields = element("div", "", "editor-grid");
      fields.append(selectField("Размер шрифта", individualStyle.font_size || "",
        [["", "Как у датчика"], ...Object.entries(SIZES).map(([id, [name]]) => [id, name])],
        value => setStyle("font_size", value)).wrapper);
      for (const [key, label] of [["value_color", "Цвет значения"], ["label_color", "Цвет подписи"], ["accent_color", "Цвет шкалы"]]) {
        fields.append(colorField(label, individualStyle[key], sensor[key] || HUD_COLORS[key], value => setStyle(key, value)));
      }
      styles.append(fields);
      details.append(styles);
      if (sensor.metric === "entity") {
        details.append(inputField("Сущность показателя", sensor.metric_entity, "sensor.water_level", value => set("metric_entity", value)).wrapper);
      }
      if (!measured.metric.binary || !sensor.metric || sensor.metric === "auto") details.append(this.thresholdEditor(sensor, set));
      if (sensor.presentation !== "number") {
        const bounds = element("div", "", "editor-grid");
        const metric = measured.metric;
        if (!metric.binary) {
          for (const [key, label] of [["min", "Минимум"], ["max", "Максимум"]]) {
            const field = inputField(label, sensor[key], String(metric[key]), value => set(key, value === "" ? "" : Number(value)));
            field.input.type = "number";
            field.input.step = "any";
            bounds.append(field.wrapper);
          }
        }
        if (sensor.presentation === "graph") {
          bounds.append(selectField("Период истории", historyHours(sensor), Object.entries(HISTORY_OPTIONS),
            value => set("history_hours", Number(value))).wrapper);
        }
        details.append(bounds);
      }
      for (const [key, label, placeholder] of [
        ["metric_label", "Подпись показателя", "Например, Уровень воды"],
        ["unit", "Единица (из HA по умолчанию)", "%"],
        ["alert_text", "Текст оповещения", DEFAULT_ALERT],
        ["water_entity", "Сущность воды (при необходимости)", ids.water],
        ["connection_entity", "Сущность связи (при необходимости)", ids.connection],
        ["battery_entity", "Сущность заряда (при необходимости)", ids.battery],
        ["temperature_entity", "Сущность температуры (при необходимости)", ids.temperature],
        ["humidity_entity", "Сущность влажности (при необходимости)", ids.humidity],
        ["status_entity", "Сущность статуса (при необходимости)", ids.status],
      ]) {
        const field = inputField(label, sensor[key], placeholder, value => set(key, value));
        details.append(field.wrapper);
      }
      const remove = element("button", "Удалить из карточки");
      remove.onclick = () => this.update({ sensors: sensors.filter((_, i) => i !== index) });
      details.append(remove);
      return details;
    });
    const controls = element("div", "", "controls");
    const idField = inputField("ID датчика", "", "1");
    idField.input.inputMode = "numeric";
    const chosen = new Set(sensors.map(sensor => sensor.id));
    const selectable = discoveredSensors(this._hass, gateway).filter(id => !chosen.has(id));
    const foundField = selectField("Найденный датчик", "", [["", "Выбрать ID"], ...selectable.map(id => [String(id), `№${id}`])],
      value => { if (value) idField.input.value = value; });
    foundField.select.disabled = !selectable.length;
    const add = element("button", "Добавить по ID");
    const discover = element("button", "Добавить найденные");
    add.disabled = sensors.length >= MAX_SENSORS;
    discover.disabled = add.disabled || !gateway;
    add.onclick = () => {
      const id = sensorId(idField.input.value.trim());
      if (id !== undefined && !chosen.has(id)) this.openNext = String(id);
      this.update({ sensors: [...sensors, { id }] });
    };
    discover.onclick = () => {
      const existing = new Set(sensors.map(sensor => sensor.id));
      const found = discoveredSensors(this._hass, gateway).filter(id => !existing.has(id));
      if (!found.length) {
        this.error.textContent = "Новых сущностей шлюза пока нет.";
        return;
      }
      this.update({ sensors: [...sensors, ...found.slice(0, MAX_SENSORS - sensors.length).map(id => ({ id }))] });
    };
    controls.append(foundField.wrapper, idField.wrapper, add, discover);
    this.error = element("p", "", "error");
    this.error.setAttribute("role", "status");
    const icons = element("datalist");
    icons.id = "receiver-icons";
    for (const value of ["mdi:water-outline", "mdi:water-alert", "mdi:waves", "mdi:thermometer", "mdi:water-percent", "mdi:battery", "mdi:gauge", "mdi:home-outline"]) {
      const option = element("option");
      option.value = value;
      icons.append(option);
    }
    this.content.replaceChildren(icons, titleField.wrapper, gatewayField.wrapper, gatewayEntity.wrapper,
      ...entries, controls, element("p", `${sensors.length} из ${MAX_SENSORS}`, "hint"), this.error);
  }
}

customElements.define("esp-receiver-card-editor", EspReceiverCardEditor);
customElements.define(CARD_TYPE, EspReceiverCard);
window.customCards = window.customCards || [];
window.customCards.push({ type: CARD_TYPE, name: "ESP Receiver", description: "Вода, связь и заряд радиодатчиков ESP Receiver" });
