const CARD_TYPE = "esp-receiver-card";
const MAX_SENSORS = 32;
const DEFAULT_ALERT = "Обнаружена вода";
const HA_AUTOMATIONS = "/config/automation/dashboard";
const DEFAULT_TITLE = "Датчики воды";
const WATER_ENTITY = /^binary_sensor\.esp_receiver_([a-f0-9]{1,6})_(\d{1,3})_water$/;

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
    return { ...row, id };
  });
  return { ...config, gateway_id: gatewayId, sensors };
}

function discoveredSensors(hass, gatewayId) {
  return Object.keys(hass?.states ?? {}).map(entity => WATER_ENTITY.exec(entity))
    .filter(match => match && match[1] === gatewayId && sensorId(match[2]) !== undefined)
    .map(match => Number(match[2])).sort((a, b) => a - b);
}

function entityIds(gatewayId, sensor) {
  const base = gatewayId && `esp_receiver_${gatewayId}_${sensor.id}`;
  return {
    water: sensor.water_entity || (base && `binary_sensor.${base}_water`),
    connection: sensor.connection_entity || (base && `binary_sensor.${base}_connection`),
    battery: sensor.battery_entity || (base && `sensor.${base}_battery`),
  };
}

function readSensor(config, sensor, states) {
  const ids = entityIds(config.gateway_id, sensor);
  const water = states[ids.water];
  const connection = states[ids.connection]?.state;
  const battery = states[ids.battery]?.state;
  const percent = battery === undefined || battery === "" ? NaN : Number(battery);
  return {
    ids,
    name: sensor.name || water?.attributes?.friendly_name?.replace(/ Water$/, "") || `Датчик №${sensor.id}`,
    connection: connection === "on" ? "online" :
      ["off", "unavailable"].includes(connection) ? "offline" : "unknown",
    water: ["on", "off"].includes(water?.state) ? water.state : "unknown",
    battery: Number.isFinite(percent) && percent >= 0 && percent <= 100 ? Math.round(percent) : undefined,
  };
}

function batteryIcon(percent) {
  if (percent === undefined) return "mdi:battery-unknown";
  if (percent < 10) return "mdi:battery-alert-variant-outline";
  if (percent === 100) return "mdi:battery";
  return `mdi:battery-${Math.floor(percent / 10) * 10}`;
}

function automationYaml(trigger, data, alertText) {
  const quote = value => JSON.stringify(String(value));
  const details = {
    water: [data.ids.water, "Вода", alertText || DEFAULT_ALERT, "state", 'to: "on"'],
    connection: [data.ids.connection, "Связь потеряна", "Датчик не в сети", "state", 'to: ["off", "unavailable"]'],
    battery: [data.ids.battery, "Низкий заряд", "Заряд батареи ниже 20%", "numeric_state", "below: 20"],
  };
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
ha-card { overflow:hidden; }
header { display:flex; justify-content:space-between; align-items:center; gap:12px; padding:18px 18px 14px; }
h2 { font-size:19px; font-weight:650; margin:0; overflow-wrap:anywhere; }
.badge { display:inline-flex; gap:5px; align-items:center; font-size:12px; color:var(--secondary-text-color); }
.badge ha-icon { --mdc-icon-size:17px; }
.online { color:var(--success-color,#19885d); }
.offline,.critical { color:var(--error-color,#c33545); }
.low { color:var(--warning-color,#a96b00); }
.rows { list-style:none; padding:0 16px; margin:0; }
.row { border-top:1px solid var(--divider-color,#d4d9da); display:grid; grid-template-columns:36px minmax(0,1fr) auto 36px; align-items:center; gap:4px 10px; padding:11px 0; }
.sensor-icon { display:grid; place-items:center; width:36px; height:36px; border-radius:10px; background:var(--secondary-background-color,#f1f4f7); color:var(--primary-color,#2374a4); }
.name { font-weight:600; overflow-wrap:anywhere; }
.water { display:block; font-size:12px; color:var(--secondary-text-color); }
.metrics { display:flex; align-items:center; justify-content:flex-end; gap:9px; }
.battery { min-width:47px; justify-content:flex-end; white-space:nowrap; }
.link-text { white-space:nowrap; }
@media (max-width:450px) { .link-text { display:none; } }
.icon-button { color:var(--primary-text-color); display:grid; place-items:center; width:36px; height:36px; padding:0; background:transparent; border:0; border-radius:8px; cursor:pointer; }
.icon-button:hover,.icon-button:focus-visible { background:var(--secondary-background-color,#f1f4f7); }
.alert { grid-column:2/-1; display:flex; align-items:center; gap:7px; color:var(--error-color,#c33545); font-size:13px; font-weight:650; }
.alert ha-icon { --mdc-icon-size:17px; flex:none; animation:blink 1s alternate infinite; }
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
    root.append(style, this.card, this.dialog);
  }

  static getConfigElement() {
    return element("esp-receiver-card-editor");
  }

  static getStubConfig(hass) {
    const matches = Object.keys(hass?.states ?? {}).map(id => WATER_ENTITY.exec(id)).filter(Boolean);
    const gatewayId = matches[0]?.[1] || "";
    return { gateway_id: gatewayId, sensors: discoveredSensors(hass, gatewayId).slice(0, MAX_SENSORS).map(id => ({ id })) };
  }

  setConfig(config) {
    this.config = normalizeConfig(config);
    this.lastView = undefined;
    this.render();
  }

  set hass(value) {
    this._hass = value;
    this.render();
  }

  getCardSize() {
    return Math.max(2, 1 + (this.config?.sensors.length || 0));
  }

  showAutomation(sensor, data) {
    const body = element("div");
    body.append(element("h2", `Автоматизация · ${data.name}`));
    const select = element("select");
    select.setAttribute("aria-label", "Событие автоматизации");
    for (const [value, label] of [["water", "Обнаружена вода"], ["connection", "Датчик не в сети"], ["battery", "Заряд ниже 20%"]]) {
      if (!data.ids[value]) continue;
      const option = element("option", label);
      option.value = value;
      select.append(option);
    }
    if (!select.options.length) return;
    const output = element("textarea");
    output.readOnly = true;
    output.setAttribute("aria-label", "YAML автоматизации");
    const update = () => { output.value = automationYaml(select.value, data, sensor.alert_text); };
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
    const readings = sensors.map(sensor => readSensor(this.config, sensor, states));
    const signature = JSON.stringify([gatewayState, readings]);
    if (this.lastView === signature) return;
    this.lastView = signature;
    const header = element("header");
    header.append(element("h2", this.config.title || DEFAULT_TITLE));
    if (gatewayEntity) {
      const state = gatewayState === "on" ? "online" : ["off", "unavailable"].includes(gatewayState) ? "offline" : "";
      const badge = element("span", state === "online" ? "Шлюз в сети" : state === "offline" ? "Шлюз не в сети" : "Шлюз · нет данных", `badge ${state}`);
      badge.prepend(icon("mdi:access-point"));
      header.append(badge);
    }
    const rows = element("ul", "", "rows");
    sensors.forEach((sensor, index) => rows.append(this.sensorRow(sensor, readings[index])));
    this.card.replaceChildren(header, sensors.length ? rows : element("p", "Добавьте датчики в настройках карточки.", "empty"));
  }

  sensorRow(sensor, data) {
    const row = element("li", "", "row");
    const mark = element("div", "", "sensor-icon");
    mark.append(icon(sensor.icon || "mdi:water-outline"));
    const title = element("div", data.name, "name");
    const water = data.water === "on" ? "Вода" : data.water === "off" ? "Сухо" : "Нет показаний";
    title.append(element("span", water, "water"));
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
    metrics.append(link, battery);
    const automation = iconButton("mdi:robot-outline", `Автоматизация · ${data.name}`, () => this.showAutomation(sensor, data));
    automation.disabled = !Object.values(data.ids).some(Boolean);
    row.append(mark, title, metrics, automation);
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
input { display:block; box-sizing:border-box; width:100%; margin-top:4px; padding:8px; font:inherit; background:var(--secondary-background-color,#f1f4f7); color:var(--primary-text-color); border:1px solid var(--divider-color,#d4d9da); border-radius:5px; }
details { margin-top:8px; padding:9px; border:1px solid var(--divider-color,#d4d9da); border-radius:7px; }
summary { cursor:pointer; font-weight:600; }
.controls { display:flex; gap:8px; align-items:flex-end; flex-wrap:wrap; margin-top:8px; }
.controls label { margin:0; width:6em; }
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

class EspReceiverCardEditor extends HTMLElement {
  constructor() {
    super();
    const root = this.attachShadow({ mode: "open" });
    this.content = element("div");
    root.append(element("style", EDITOR_STYLE), this.content);
  }

  setConfig(config) {
    this.config = normalizeConfig(config);
    this.render();
  }

  set hass(value) {
    this._hass = value;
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
      for (const [key, label, placeholder] of [
        ["name", "Название", "Подвал"],
        ["icon", "Иконка MDI", "mdi:water-outline"],
        ["alert_text", "Текст оповещения", DEFAULT_ALERT],
        ["water_entity", "Сущность воды (при необходимости)", ids.water],
        ["connection_entity", "Сущность связи (при необходимости)", ids.connection],
        ["battery_entity", "Сущность заряда (при необходимости)", ids.battery],
      ]) {
        const field = inputField(label, sensor[key], placeholder, value => this.update({
          sensors: sensors.map((row, i) => i === index ? { ...row, [key]: value } : row),
        }));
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
    const add = element("button", "Добавить по ID");
    const discover = element("button", "Добавить найденные");
    add.disabled = sensors.length >= MAX_SENSORS;
    discover.disabled = add.disabled || !gateway;
    add.onclick = () => this.update({ sensors: [...sensors, { id: idField.input.value.trim() }] });
    discover.onclick = () => {
      const existing = new Set(sensors.map(sensor => sensor.id));
      const found = discoveredSensors(this._hass, gateway).filter(id => !existing.has(id));
      if (!found.length) {
        this.error.textContent = "Новых сущностей шлюза пока нет.";
        return;
      }
      this.update({ sensors: [...sensors, ...found.slice(0, MAX_SENSORS - sensors.length).map(id => ({ id }))] });
    };
    controls.append(idField.wrapper, add, discover);
    this.error = element("p", "", "error");
    this.error.setAttribute("role", "status");
    this.content.replaceChildren(titleField.wrapper, gatewayField.wrapper, gatewayEntity.wrapper,
      ...entries, controls, element("p", `${sensors.length} из ${MAX_SENSORS}`, "hint"), this.error);
  }
}

customElements.define("esp-receiver-card-editor", EspReceiverCardEditor);
customElements.define(CARD_TYPE, EspReceiverCard);
window.customCards = window.customCards || [];
window.customCards.push({ type: CARD_TYPE, name: "ESP Receiver", description: "Вода, связь и заряд радиодатчиков ESP Receiver" });
