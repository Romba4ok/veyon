"use strict";
// CaspianScreen: управление парком устройств - группы, групповые действия, журнал, расписание, смена ключа,
// источник трансляции, звук/яркость/запуск/обновление/проверка связи устройства, мышь (колесо, правая кнопка).
// Подключается до app.js и пользуется его общими функциями ($, api, esc, icon, modal, toast, send, data, route...).

const selected = new Set(); // выбранные устройства (ip) для групповых действий
let groupFilter = "";       // "" - все, "\u0000" - без группы, иначе имя группы
let lastAlert = null;       // время последнего показанного события журнала; null - ещё не знаем

const fmtTime = t => new Date(t * 1000).toLocaleString("ru-RU", { day: "2-digit", month: "2-digit", hour: "2-digit", minute: "2-digit", second: "2-digit" });
const DURATIONS = [[0, "Пока не уберут"], [5, "5 минут"], [15, "15 минут"], [45, "45 минут"]];

// ---------- новые события: пропавшие устройства - уведомлением в окне ----------

function checkAlerts() {
  const list = data?.alerts || [];
  if (lastAlert === null) { lastAlert = list[0]?.t || Date.now() / 1000; return; } // историю при открытии окна не показываем
  for (const e of [...list].reverse()) {
    if (e.t <= lastAlert) continue;
    if (e.kind === "off") toast(e.text, "bad");
    lastAlert = e.t;
  }
}

// ---------- группы: фильтр и выбор на странице «Устройства» ----------

function inGroupFilter(b) {
  return groupFilter === "" || (groupFilter === "\u0000" ? !b.group : b.group === groupFilter);
}

function groupChipsHtml() {
  const gs = data?.groups || [];
  if (!gs.length) return "";
  const chip = (v, label) => `<button type="button" class="chip ${groupFilter === v ? "on" : ""}" data-act="group-filter" data-v="${esc(v)}">${esc(label)}</button>`;
  return chip("", "Все") + gs.map(g => chip(g, g)).join("") + chip("\u0000", "Без группы");
}

function updateGroupUi() {
  const chips = $("#group-chips");
  if (chips) { const h = groupChipsHtml(); if (chips.dataset.h !== h) { chips.innerHTML = h; chips.dataset.h = h; } }
  const ips = new Set((data?.boards || []).map(b => b.ip));
  for (const ip of [...selected]) if (!ips.has(ip)) selected.delete(ip); // пропавшие из списка - из выбора
  document.querySelectorAll(".device-card").forEach(el => {
    const on = selected.has(el.dataset.ip);
    el.classList.toggle("selected", on);
    const cb = $("input[data-sel]", el);
    if (cb && cb.checked !== on) cb.checked = on;
  });
  const bar = $("#group-bar");
  if (!bar) return;
  bar.hidden = !selected.size;
  $("#group-count").textContent = `Выбрано: ${selected.size}`;
}

function groupBarHtml() {
  const a = (act, ic, label, cls = "") => `<button class="btn ${cls}" data-act="${act}">${icon(ic)}${label}</button>`;
  return `<div class="group-bar" id="group-bar" hidden>
    <span class="group-count" id="group-count"></span>
    ${a("sel-all", "circle-check", "Выбрать все")}${a("sel-none", "x", "Снять выбор")}
    <span class="bar-sep"></span>
    <button class="btn" data-act="group" data-c="wake">${icon("sun")}Разбудить</button>
    <button class="btn" data-act="group" data-c="sleep">${icon("moon")}Погасить</button>
    <button class="btn" data-act="group" data-c="cast">${icon("cast")}Показать мой экран</button>
    <button class="btn" data-act="group" data-c="uncast">${icon("undo-2")}Вернуть ПК</button>
    <button class="btn" data-act="group-msg">${icon("message-square")}Сообщение</button>
    <button class="btn" data-act="group" data-c="update">${icon("download")}Обновить приложение</button>
    <button class="btn btn-primary" data-act="group" data-c="reboot">${icon("rotate-cw")}Перезагрузить</button>
    <button class="btn btn-danger" data-act="group" data-c="poweroff">${icon("power")}Выключить</button>
  </div>`;
}

async function runGroup(body, label) {
  const ips = [...selected];
  try {
    const r = await api("/api/group", { ips, ...body });
    const fails = r.results.filter(x => !x.ok);
    if (!fails.length) toast(`${label}: выполнено на ${r.ok} из ${r.total}`, "ok");
    else modal(`
      <div class="modal-head"><div class="modal-icon bad">${icon("triangle-alert", "i-lg")}</div>
        <div><h2 class="modal-title">${esc(label)}: ${r.ok} из ${r.total}</h2>
          <p class="modal-text">На этих устройствах не получилось:</p></div></div>
      <div class="modal-body"><ul class="fail-list">${fails.map(f => `<li><b>${esc(f.title)}</b> — ${esc(f.error)}</li>`).join("")}</ul></div>
      <div class="modal-foot"><button class="btn btn-primary" data-close>Понятно</button></div>`);
  } catch (e) { toast(e.message, "bad"); }
}

const GROUP_LABELS = { wake: "Разбудить экран", sleep: "Погасить экран", cast: "Показать экран этого ПК", uncast: "Вернуть прежний ПК",
                       update: "Обновить приложение", reboot: "Перезагрузить", poweroff: "Выключить" };

function groupAction(c) {
  if (!selected.size) return;
  const label = GROUP_LABELS[c];
  if (!["reboot", "poweroff", "update"].includes(c)) return runGroup({ c }, label);
  const bad = c === "poweroff";
  modal(`
    <div class="modal-head"><div class="modal-icon ${bad ? "bad" : ""}">${icon(c === "update" ? "download" : bad ? "power" : "rotate-cw", "i-lg")}</div>
      <div><h2 class="modal-title">${label}: ${selected.size} ${plural(selected.size, "устройство", "устройства", "устройств")}?</h2>
        <p class="modal-text">${c === "poweroff" ? "Включить их снова можно только кнопкой на самих устройствах."
          : c === "reboot" ? "Устройства пропадут из сети примерно на минуту и вернутся сами."
          : "Устройства скачают новую версию с этого ПК и установят её. Файлы APK должны лежать рядом с CaspianScreen.exe."}</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button>
      <button class="btn ${bad ? "btn-danger-solid" : "btn-primary"}" id="go">${label}</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", () => { close(); runGroup({ c }, label); }));
}

function plural(n, one, few, many) {
  const a = n % 10, b = n % 100;
  return a === 1 && b !== 11 ? one : a >= 2 && a <= 4 && (b < 10 || b >= 20) ? few : many;
}

// ---------- сообщение на экране устройства ----------

function messageDialog(ips) {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("message-square", "i-lg")}</div>
      <div><h2 class="modal-title">Сообщение на экране</h2>
        <p class="modal-text">Текст крупно на весь экран ${ips.length > 1 ? `${ips.length} ${plural(ips.length, "устройства", "устройств", "устройств")}` : "устройства"}, поверх всего. На устройстве его можно закрыть.</p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body">
      <label class="label" for="msg-text">Текст</label>
      <textarea class="input textarea" id="msg-text" maxlength="300" rows="3" placeholder="Например: Урок окончен" autofocus></textarea>
      <label class="label" for="msg-min" style="margin-top:12px">Показывать</label>
      <select class="input" id="msg-min">${DURATIONS.map(([v, l]) => `<option value="${v}">${l}</option>`).join("")}</select>
      <div id="err"></div>
    </div>
    <div class="modal-foot"><button class="btn" id="clear">${icon("x")}Убрать сообщение</button><span style="flex:1"></span>
      <button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Показать</button></div>`,
    (m, close) => {
      const go = async body => {
        if (ips.length > 1 || route().name !== "device") { close(); return runGroup(body, body.c === "msg" ? "Сообщение" : "Убрать сообщение"); }
        if (await send("/api/cmd", { ip: ips[0], ...body }, body.c === "msg" ? "Сообщение показано" : "Сообщение убрано")) close();
      };
      $("#go", m).addEventListener("click", () => {
        const t = $("#msg-text", m).value.trim();
        if (!t) { $("#err", m).innerHTML = `<div class="banner bad" style="margin:0">${icon("triangle-alert")}<div>Введите текст сообщения.</div></div>`; return; }
        go({ c: "msg", t, min: +$("#msg-min", m).value });
      });
      $("#clear", m).addEventListener("click", () => go({ c: "msgclear" }));
    });
}

// ---------- название и группа ----------

function metaDialog(ip) {
  const b = data?.boards.find(x => x.ip === ip);
  if (!b) return;
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("tag", "i-lg")}</div>
      <div><h2 class="modal-title">Название и группа</h2>
        <p class="modal-text">Хранятся на этом ПК. Имя самого устройства: «${esc(b.name)}».</p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body">
      <label class="label" for="m-alias">Название</label>
      <input class="input" id="m-alias" maxlength="40" value="${esc(b.alias)}" placeholder="${esc(b.title)}" autofocus>
      <label class="label" for="m-group" style="margin-top:12px">Группа</label>
      <input class="input" id="m-group" maxlength="30" value="${esc(b.group)}" list="m-groups" placeholder="Например: 3 этаж">
      <datalist id="m-groups">${(data.groups || []).map(g => `<option value="${esc(g)}">`).join("")}</datalist>
      <p class="hint" style="margin-top:6px">По группам удобно выбирать устройства и задавать расписание.</p>
    </div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Сохранить</button></div>`,
    (m, close) => {
      const save = async () => { if (await send("/api/meta", { ip, alias: $("#m-alias", m).value, group: $("#m-group", m).value }, "Сохранено")) close(); };
      $("#go", m).addEventListener("click", save);
      m.querySelectorAll("input").forEach(i => i.addEventListener("keydown", e => e.key === "Enter" && save()));
    });
}

// ---------- окно устройства: звук, яркость, запуск, обслуживание ----------

// кнопка показывает «выполняется», пока команда в пути; результат - уведомлением (send)
function busy(el, promise) {
  el.classList.add("busy");
  el.disabled = true;
  return promise.finally(() => {
    el.classList.remove("busy");
    el.disabled = el.hasAttribute("data-online") && !!$("#dv")?.classList.contains("offline");
  });
}

// снимок экрана устройства - последний полученный кадр, файлом
function snapshot() {
  const img = $("#frame");
  if (!img?.src || !$("#screen").classList.contains("has-image")) return toast("Экран устройства ещё не получен", "bad");
  const a = document.createElement("a");
  const name = ($("#dv-title")?.textContent || "устройство").replace(/[\\/:*?"<>|]/g, "_"); // недопустимые в имени файла Windows
  a.href = img.src;
  a.download = `${name} ${new Date().toLocaleString("ru-RU").replace(/[:,]/g, "-")}.jpg`;
  a.click();
  toast("Снимок сохранён в «Загрузки»", "ok");
}

// «Об устройстве»: только то, что реально знаем - из списка устройств и ответа /state
const INFO_ROWS = [["model", "Модель"], ["ip", "IP-адрес"], ["android", "Android"], ["status", "Состояние"],
                   ["app", "Приложение"], ["abi", "Архитектура"], ["group", "Группа"]];
function renderInfo(me) {
  const box = $("#dv-info");
  if (!box) return;
  const html = INFO_ROWS.filter(([k]) => me.info[k]).map(([k, l]) => `<dt>${l}</dt><dd>${esc(me.info[k])}</dd>`).join("");
  if (box.innerHTML !== html) box.innerHTML = html;
}

function sliderShow(el, out, v) {
  el.style.setProperty("--p", `${v}%`); // закрашенная часть дорожки
  out.textContent = `${v}%`;
}

async function deviceExtras(me) {
  const vol = $("#dv-vol"), bright = $("#dv-bright");
  let apps = false;
  const loadApps = async () => {
    if (apps) return;
    apps = true;
    try {
      const list = await api(`/api/apps?ip=${encodeURIComponent(me.ip)}`);
      $("#dv-app").innerHTML = `<option value="">Запустить приложение…</option>` + list.map(a => `<option value="${esc(a.pkg)}">${esc(a.label)}</option>`).join("");
    } catch (e) { apps = false; toast(e.message, "bad"); }
  };
  $("#dv-app").addEventListener("focus", loadApps);
  $("#dv-app").addEventListener("pointerdown", loadApps);
  $("#url-form").addEventListener("submit", e => {
    e.preventDefault();
    const u = $("#dv-url").value.trim();
    if (u) send("/api/cmd", { ip: me.ip, c: "open", u }, "Сайт открывается на устройстве").then(ok => ok && ($("#dv-url").value = ""));
  });
  for (const [el, c, out] of [[vol, "vol", $("#dv-vol-v")], [bright, "bright", $("#dv-bright-v")]]) {
    el.addEventListener("input", () => sliderShow(el, out, +el.value));
    el.addEventListener("change", () => send("/api/cmd", { ip: me.ip, c, v: +el.value }));
  }
  try {
    const s = await api(`/api/devstate?ip=${encodeURIComponent(me.ip)}`);
    if (!me.alive) return;
    vol.value = s.vol; vol.disabled = false; sliderShow(vol, $("#dv-vol-v"), s.vol);
    bright.value = Math.max(0, s.bright); bright.disabled = !s.canBright;
    if (s.bright >= 0) sliderShow(bright, $("#dv-bright-v"), Math.max(0, s.bright));
    $("#dv-bright-hint").hidden = !!s.canBright;
    me.info.app = s.app; me.info.abi = s.abi;
    renderInfo(me);
    $("#dv-version").textContent = s.canInstall ? "" : "Обновление с ПК не разрешено на устройстве: «Удалённое управление» → «Обновление с ПК».";
  } catch (e) {
    if (me.alive) $("#dv-version").textContent = /bad key|не настроено/i.test(e.message) ? "" : "Звук, яркость и версия доступны в новой версии приложения на устройстве.";
  }
}

async function netTest(ip) {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("activity", "i-lg")}</div>
      <div><h2 class="modal-title">Проверка связи</h2><p class="modal-text" id="nt-text">Измеряю задержку и скорость между этим ПК и устройством…</p></div></div>
    <div class="modal-body" id="nt-body"><div class="spinner"></div></div>
    <div class="modal-foot"><button class="btn btn-primary" data-close>Закрыть</button></div>`);
  try {
    const r = await api("/api/nettest", { ip });
    const body = $("#nt-body");
    if (!body) return;
    const tone = r.verdict.startsWith("Хорошо") ? "ok" : r.verdict.startsWith("Терпимо") ? "warn" : "bad";
    $("#nt-text").textContent = "Результат для текущего Wi-Fi. Повторите проверку в другое время урока: сеть бывает загружена по-разному.";
    body.innerHTML = `<div class="banner ${tone}" style="margin:0 0 12px">${icon(tone === "ok" ? "circle-check" : "triangle-alert")}<div><b>${esc(r.verdict)}</b></div></div>
      <table class="table compact"><tbody>
        <tr><td>Задержка</td><td>${r.rtt_avg ?? "—"} мс (от ${r.rtt_min ?? "—"} до ${r.rtt_max ?? "—"})</td></tr>
        <tr><td>Потери</td><td>${r.lost} из ${r.sent}</td></tr>
        <tr><td>Скорость к ПК</td><td>${r.mbps ?? "—"} Мбит/с</td></tr></tbody></table>
      <p class="hint" style="margin-top:10px">Для трансляции нужно 3–6 Мбит/с; при задержке больше 60 мс и потерях возможны рывки.</p>`;
  } catch (e) {
    const body = $("#nt-body");
    if (body) body.innerHTML = `<div class="banner bad" style="margin:0">${icon("triangle-alert")}<div>${esc(e.message)}</div></div>`;
  }
}

function confirmUpdate(ip) {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("download", "i-lg")}</div>
      <div><h2 class="modal-title">Обновить приложение на устройстве?</h2>
        <p class="modal-text">Устройство скачает CaspianScreen с этого ПК (APK рядом с CaspianScreen.exe) и установит. Приложение перезапустится, трансляция прервётся на несколько секунд.</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Обновить</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", async () => { if (await send("/api/cmd", { ip, c: "update" }, "Устройство скачивает обновление")) close(); }));
}

// ---------- мышь: колесо - прокрутка, правая кнопка - «Назад» ----------

function mouse(img, me) {
  let wheel = null;
  img.addEventListener("wheel", e => {
    e.preventDefault();
    const r = img.getBoundingClientRect();
    if (!wheel) {
      wheel = { x: e.clientX - r.left, y: e.clientY - r.top, dy: 0 };
      setTimeout(() => { // прокрутка за 120 мс - одним свайпом, иначе свайпов было бы слишком много
        const w = wheel; wheel = null;
        const y1 = Math.max(0, Math.min(r.height, w.y - w.dy * 0.6));
        send("/api/cmd", { ip: me.ip, x0: w.x, y0: w.y, x1: w.x, y1, ms: 180, w: r.width, h: r.height });
      }, 120);
    }
    wheel.dy += e.deltaY;
  }, { passive: false });
  img.addEventListener("contextmenu", e => { e.preventDefault(); send("/api/cmd", { ip: me.ip, c: "back" }); });
}

// ---------- журнал ----------

const JOURNAL_KINDS = { add: ["plus", ""], off: ["wifi-off", "bad"], on: ["wifi", "ok"], warn: ["triangle-alert", "warn"], ok: ["circle-check", "ok"],
                        cmd: ["zap", ""], schedule: ["clock", ""], key: ["shield-check", ""], pair: ["link", "ok"] };
let journalFilter = "all";

function renderJournal(view) {
  view.innerHTML = `<div class="page-head"><div><h1 class="page-title">Журнал</h1>
      <p class="page-sub">Что происходило с устройствами: пропадали из сети, возвращались, команды и расписание</p></div></div>
    <div class="chips">
      <button type="button" class="chip ${journalFilter === "all" ? "on" : ""}" data-act="journal-filter" data-v="all">Все события</button>
      <button type="button" class="chip ${journalFilter === "problems" ? "on" : ""}" data-act="journal-filter" data-v="problems">Проблемы</button>
      <button type="button" class="chip ${journalFilter === "actions" ? "on" : ""}" data-act="journal-filter" data-v="actions">Команды и расписание</button></div>
    <div class="panel" id="journal"></div>`;
  updateJournal();
}

let journalAt = 0;
async function updateJournal(force) {
  const box = $("#journal");
  if (!box || (!force && Date.now() - journalAt < 3000)) return;
  journalAt = Date.now();
  let list;
  try { list = await api("/api/journal"); } catch (e) { box.innerHTML = emptyHtml("wifi-off", "Журнал недоступен", esc(e.message), "", "bad"); return; }
  if (journalFilter === "problems") list = list.filter(e => ["off", "warn"].includes(e.kind));
  if (journalFilter === "actions") list = list.filter(e => ["cmd", "schedule", "key", "pair"].includes(e.kind));
  box.innerHTML = list.length ? `<table class="table"><thead><tr><th style="width:170px">Когда</th><th>Событие</th><th style="width:150px">IP</th></tr></thead>
    <tbody>${list.map(e => { const [ic, tone] = JOURNAL_KINDS[e.kind] || ["info", ""];
      return `<tr><td class="muted">${fmtTime(e.t)}</td><td><span class="j-ic ${tone}">${icon(ic, "i-sm")}</span>${esc(e.text)}</td><td class="muted">${esc(e.ip || "")}</td></tr>`; }).join("")}</tbody></table>`
    : emptyHtml("clock", "Пока пусто", "Здесь появятся события: устройство пропало из сети, вернулось, выполнена команда или задача расписания.", "", "neutral");
}

// ---------- расписание ----------

const DAYS = ["Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"];

function renderSchedule(view) {
  view.innerHTML = `<div class="page-head"><div><h1 class="page-title">Расписание</h1>
      <p class="page-sub">Команды устройствам в заданное время. Работает, пока CaspianScreen запущен на этом ПК</p></div>
      <button class="btn btn-primary btn-lg" data-act="task-add">${icon("plus")}Добавить задачу</button></div>
    <div class="banner info">${icon("info")}<div>Включить выключенные устройства из сети нельзя: после выключения их включают кнопкой. Для утра используйте «Разбудить экран» — он включает погасший экран.</div></div>
    <div class="panel" id="schedule"></div>`;
  updateSchedule();
}

let scheduleData = null;
async function updateSchedule() {
  const box = $("#schedule");
  if (!box) return;
  try { scheduleData = await api("/api/schedule"); } catch (e) { box.innerHTML = emptyHtml("wifi-off", "Расписание недоступно", esc(e.message), "", "bad"); return; }
  const t = scheduleData.tasks;
  box.innerHTML = t.length ? `<table class="table"><thead><tr><th style="width:90px">Вкл.</th><th>Задача</th><th style="width:240px"></th></tr></thead>
    <tbody>${t.map(x => `<tr data-task="${esc(x.id)}"><td><label class="switch"><input type="checkbox" data-act="task-toggle" ${x.on ? "checked" : ""} aria-label="Задача включена"><span></span></label></td>
      <td>${esc(x.text_ru)}${x.action === "msg" ? `<div class="muted">«${esc(x.text)}»</div>` : ""}</td>
      <td class="row-actions"><button class="btn" data-act="task-edit">${icon("pencil")}Изменить</button><button class="btn btn-danger" data-act="task-del">${icon("trash-2")}Удалить</button></td></tr>`).join("")}</tbody></table>`
    : emptyHtml("clock", "Задач нет", "Например: каждый будний день в 19:00 выключать все устройства, а в 8:00 будить экраны.",
        `<button class="btn btn-primary" data-act="task-add">${icon("plus")}Добавить задачу</button>`, "neutral");
}

function taskDialog(task) {
  const t = task || { time: "19:00", days: [0, 1, 2, 3, 4], action: "poweroff", target: "all", text: "", on: true };
  const groups = scheduleData?.groups || data?.groups || [];
  const actions = scheduleData?.actions || {};
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("clock", "i-lg")}</div>
      <div><h2 class="modal-title">${task ? "Изменить задачу" : "Новая задача"}</h2>
        <p class="modal-text">Выполняется на устройствах, которые в это время в сети.</p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body">
      <div class="form-row"><div><label class="label" for="t-time">Время</label><input class="input" type="time" id="t-time" value="${esc(t.time)}"></div>
        <div style="flex:1"><label class="label" for="t-action">Действие</label><select class="input" id="t-action">${Object.entries(actions).map(([k, v]) => `<option value="${k}" ${k === t.action ? "selected" : ""}>${esc(v)}</option>`).join("")}</select></div></div>
      <div class="label" style="margin-top:12px">Дни недели</div>
      <div class="days">${DAYS.map((d, i) => `<label class="day"><input type="checkbox" value="${i}" ${t.days.includes(i) ? "checked" : ""}><span>${d}</span></label>`).join("")}</div>
      <label class="label" for="t-target" style="margin-top:12px">Устройства</label>
      <select class="input" id="t-target"><option value="all">Все устройства</option>${groups.map(g => `<option value="group:${esc(g)}" ${t.target === `group:${g}` ? "selected" : ""}>Группа «${esc(g)}»</option>`).join("")}</select>
      <div id="t-text-box" ${t.action === "msg" ? "" : "hidden"}><label class="label" for="t-text" style="margin-top:12px">Текст сообщения</label>
        <input class="input" id="t-text" maxlength="300" value="${esc(t.text)}" placeholder="Например: Урок окончен"></div>
      <div id="err"></div>
    </div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Сохранить</button></div>`,
    (m, close) => {
      $("#t-action", m).addEventListener("change", e => { $("#t-text-box", m).hidden = e.target.value !== "msg"; });
      $("#go", m).addEventListener("click", async () => {
        const body = { id: task?.id, on: t.on, time: $("#t-time", m).value, action: $("#t-action", m).value, target: $("#t-target", m).value,
                       text: $("#t-text", m).value, days: [...m.querySelectorAll(".day input:checked")].map(x => +x.value) };
        try { await api("/api/schedule", body); close(); toast("Задача сохранена", "ok"); updateSchedule(); }
        catch (e) { $("#err", m).innerHTML = `<div class="banner bad" style="margin:12px 0 0">${icon("triangle-alert")}<div>${esc(e.message)}</div></div>`; }
      });
    });
}

// ---------- настройки: смена ключа ----------

function keyRotationHtml(s) {
  return `<div class="panel"><div class="panel-body">
      <h2 class="panel-title">Смена ключа</h2>
      <p class="panel-text">Если ключ мог попасть к посторонним, замените его. Устройства в сети получат новый ключ сразу,
        выключенные — при первом обращении после включения${s.old_keys ? ` (программа помнит ${s.old_keys} ${plural(s.old_keys, "прежний ключ", "прежних ключа", "прежних ключей")})` : ""}.
        Если ключ скопирован на другой ПК администратора, скопируйте туда файл ключа снова.</p>
      <div class="panel-row"><button class="btn" data-act="rotate-key">${icon("rotate-cw")}Сменить ключ</button></div>
    </div></div>`;
}

function confirmRotate() {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("shield-check", "i-lg")}</div>
      <div><h2 class="modal-title">Сменить ключ администратора?</h2>
        <p class="modal-text">Старый ключ перестанет работать после того, как все устройства получат новый.</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Сменить</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", async () => {
      try {
        const r = await api("/api/rotate-key", {});
        close();
        toast(`Ключ заменён. Получили сразу: ${r.updated}${r.pending ? `, получат позже: ${r.pending}` : ""}`, "ok");
        render();
      } catch (e) { toast(e.message, "bad"); }
    }));
}

// ---------- трансляция: что показывать ----------

function sourceHtml() {
  return `<div class="panel"><div class="panel-body">
      <h2 class="panel-title">Что показывать</h2>
      <p class="panel-text" id="src-now">—</p>
      <div class="segmented src-modes" role="tablist">
        <button type="button" data-src="monitor">${icon("monitor-smartphone", "i-sm")}Весь монитор</button>
        <button type="button" data-src="area">${icon("scan", "i-sm")}Область</button>
        <button type="button" data-src="window">${icon("app-window", "i-sm")}Окно</button></div>
      <div class="form-row" style="margin-top:12px">
        <div id="src-mon-box" style="flex:1"><label class="label" for="src-mon">Монитор</label><select class="input" id="src-mon"></select></div>
        <div id="src-win-box" style="flex:1" hidden><label class="label" for="src-win">Окно</label>
          <div class="input-row"><select class="input" id="src-win"></select><button class="icon-btn" data-act="src-refresh" aria-label="Обновить список окон">${icon("rotate-cw", "i-sm")}</button></div></div></div>
      <div class="form-row" id="src-area" hidden style="margin-top:12px">
        ${["x", "y", "w", "h"].map(k => `<div><label class="label" for="src-${k}">${{ x: "Слева, px", y: "Сверху, px", w: "Ширина", h: "Высота" }[k]}</label><input class="input" type="number" min="0" id="src-${k}"></div>`).join("")}</div>
      <div class="panel-row"><button class="btn btn-primary" data-act="src-apply">Применить</button>
        <span class="hint">Доски переподключатся за пару секунд.</span></div>
    </div></div>`;
}

let srcMode = "monitor";
async function loadSources() {
  if (!$("#src-mon")) return;
  let s;
  try { s = await api("/api/sources"); } catch { return; }
  $("#src-mon").innerHTML = s.monitors.map((m, i) => `<option value="${i}">${esc(m.label)}</option>`).join("");
  $("#src-win").innerHTML = s.windows.map(w => `<option value="${esc(w)}">${esc(w)}</option>`).join("") || `<option value="">Нет открытых окон</option>`;
  const src = s.source;
  srcMode = src.mode;
  $("#src-mon").value = src.monitor;
  if (src.window) { if (![...$("#src-win").options].some(o => o.value === src.window)) $("#src-win").insertAdjacentHTML("afterbegin", `<option value="${esc(src.window)}">${esc(src.window)}</option>`); $("#src-win").value = src.window; }
  for (const k of ["x", "y", "w", "h"]) $(`#src-${k}`).value = src[k];
  setSrcMode(srcMode);
}

function setSrcMode(md) {
  srcMode = md;
  document.querySelectorAll(".src-modes button").forEach(b => b.classList.toggle("on", b.dataset.src === md));
  $("#src-mon-box").hidden = md === "window";
  $("#src-win-box").hidden = md !== "window";
  $("#src-area").hidden = md !== "area";
}

async function applySource() {
  const source = { mode: srcMode, monitor: +$("#src-mon").value, window: $("#src-win").value };
  for (const k of ["x", "y", "w", "h"]) source[k] = +$(`#src-${k}`).value;
  await send("/api/stream", { source }, "Источник трансляции изменён");
}

// ---------- действия из общего обработчика щелчков (app.js) ----------

const ACTS = {
  "sel": el => { const ip = el.closest("[data-ip]").dataset.ip; el.checked ? selected.add(ip) : selected.delete(ip); updateGroupUi(); },
  "sel-all": () => { devices().forEach(b => selected.add(b.ip)); updateGroupUi(); },
  "sel-none": () => { selected.clear(); updateGroupUi(); },
  "group-filter": el => { groupFilter = el.dataset.v; $("#group-chips").dataset.h = ""; updateDevices(); },
  "group": el => groupAction(el.dataset.c),
  "group-msg": () => selected.size && messageDialog([...selected]),
  "dv-msg": (el, ip) => messageDialog([ip]),
  "dv-launch": (el, ip) => { const p = $("#dv-app").value; if (p) send("/api/cmd", { ip, c: "launch", p }, "Приложение запускается"); else $("#dv-app").focus(); },
  "dv-update": (el, ip) => confirmUpdate(ip),
  "meta": (el, ip) => metaDialog(ip),
  "nettest": (el, ip) => netTest(ip),
  "journal-filter": el => { journalFilter = el.dataset.v; render(); },
  "task-add": () => taskDialog(null),
  "task-edit": el => taskDialog(scheduleData.tasks.find(t => t.id === el.closest("[data-task]").dataset.task)),
  "task-del": async el => { await send("/api/schedule/delete", { id: el.closest("[data-task]").dataset.task }, "Задача удалена"); updateSchedule(); },
  "task-toggle": async el => {
    const t = scheduleData.tasks.find(x => x.id === el.closest("[data-task]").dataset.task);
    if (t) await send("/api/schedule", { ...t, on: el.checked }, el.checked ? "Задача включена" : "Задача выключена");
  },
  "rotate-key": () => confirmRotate(),
  "src-apply": () => applySource(),
  "src-refresh": () => loadSources(),
};

document.addEventListener("click", e => { const b = e.target.closest("[data-src]"); if (b) setSrcMode(b.dataset.src); });
